// SPDX-License-Identifier: GPL-3.0-or-later
#include "foreign/output_tree.hpp"

#include "filesystem/unicode_profile.hpp"

#include <algorithm>
#include <new>

namespace seedarc::experimental::foreign {
namespace {
Error cancelled() { return {ErrorCode::cancelled, "extraction cancelled"}; }

std::string joined(std::span<const std::string> components);

// The lookup key of a name: its simple case folding (ADR-0005), so that names differing only in
// case meet on every platform, as validate_manifest_paths makes them.
std::string folded(const std::string &name) {
    auto text = internal::unicode::decode_utf8(name).value_or(std::u32string{});
    for (auto &c : text) {
        c = internal::unicode::simple_fold(c);
    }
    return internal::unicode::encode_utf8(text);
}

Error clash(std::span<const std::string> components) {
    return {ErrorCode::unsafe_path,
            "duplicate or case-colliding archive path: " + joined(components)};
}

std::string joined(std::span<const std::string> components) {
    std::string out;
    for (const auto &c : components) {
        if (!out.empty()) {
            out += '/';
        }
        out += c;
    }
    return out;
}

// Makes the next push_back unable to fail. Grows by doubling: reserve(size() + 1) would move the
// whole vector for every directory.
template <class T> void room_for_one(std::vector<T> &v) {
    if (v.size() == v.capacity()) {
        v.reserve(std::max<std::size_t>(4, v.size() * 2));
    }
}
} // namespace

std::expected<std::size_t, Error> OutputTree::directory(std::span<const std::string> components,
                                                        std::uint64_t &made) {
    std::size_t parent = root;
    for (std::size_t i = 0; i < components.size(); ++i) {
        const auto key = std::pair{parent, folded(components[i])};
        if (const auto it = index_.find(key); it != index_.end()) {
            if (nodes_[it->second].directory && nodes_[it->second].name != components[i]) {
                return std::unexpected(clash(components.first(i + 1)));
            }
            if (!nodes_[it->second].directory) {
                return std::unexpected(Error{ErrorCode::malformed_archive,
                                             "archive path is both a file and a directory: " +
                                                 joined(components.first(i + 1))});
            }
            parent = it->second;
            continue;
        }
        if (stop_.stop_requested()) {
            return std::unexpected(cancelled());
        }
        auto above = open(parent);
        if (!above) {
            return std::unexpected(above.error());
        }
        auto child = above->get().create_child(components[i]);
        if (!child) {
            return std::unexpected(child.error());
        }
        struct UndoChild {
            SafeOutputDirectory &dir;
            bool linked = false;
            ~UndoChild() {
                if (!linked) {
                    (void)dir.discard_empty();
                }
            }
        } undo{*child};
        const auto id = child->identity();
        if (!id) {
            return std::unexpected(id.error());
        }
        room_for_one(nodes_);
        room_for_one(children_);
        auto &siblings = parent == root ? top_ : children_[parent];
        room_for_one(siblings);
        Node n;
        n.name = components[i];
        n.parent = parent;
        n.directory = true;
        n.made = true;
        n.id = *id;
        nodes_.push_back(std::move(n));
        children_.emplace_back();
        const auto k = nodes_.size() - 1;
        siblings.push_back(k);
        undo.linked = true;
        index_.emplace(key, k);
        ++made;
        chain_.emplace_back(k, std::move(*child)); // the next component goes below it
        parent = k;
    }
    return parent;
}

std::expected<std::uint64_t, Error>
OutputTree::make_directory(std::span<const std::string> components,
                           std::optional<std::int64_t> modified) {
    try {
        std::uint64_t made = 0;
        auto k = directory(components, made);
        if (!k) {
            return std::unexpected(k.error());
        }
        if (modified && *k != root) {
            nodes_[*k].modified = modified;
        }
        return made;
    } catch (const std::bad_alloc &) {
        return std::unexpected(
            Error{ErrorCode::resource_limit, "out of memory making a directory"});
    }
}

std::expected<OutputTree::NewFile, Error>
OutputTree::begin_file(std::span<const std::string> components) {
    try {
        if (components.empty()) {
            return std::unexpected(Error{ErrorCode::invalid_argument, "empty file path"});
        }
        std::uint64_t made = 0;
        auto parent = directory(components.first(components.size() - 1), made);
        if (!parent) {
            return std::unexpected(parent.error());
        }
        const auto key = std::pair{*parent, folded(components.back())};
        if (index_.contains(key)) {
            return std::unexpected(clash(components));
        }
        auto above = open(*parent);
        if (!above) {
            return std::unexpected(above.error());
        }
        auto session = above->get().begin_file(components.back());
        if (!session) {
            return std::unexpected(session.error());
        }
        Node n;
        n.name = components.back();
        n.parent = *parent;
        nodes_.push_back(std::move(n));
        children_.emplace_back();
        const auto k = nodes_.size() - 1;
        (*parent == root ? top_ : children_[*parent]).push_back(k);
        index_.emplace(key, k);
        return NewFile{std::move(*session), k, made};
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory starting a file"});
    }
}

void OutputTree::committed(std::size_t file, const ObjectId &id, std::uint64_t size,
                           std::uint32_t crc32c, bool executable) {
    auto &n = nodes_[file];
    n.id = id;
    n.size = size;
    n.crc32c = crc32c;
    n.executable = executable;
    n.made = true;
}

// Deepest first: a directory's time is set after everything below it, so that nothing changes it
// again. Setting a child's time does not change its parent's.
std::expected<void, Error> OutputTree::set_directory_times() {
    const auto order = preorder();
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const auto &n = nodes_[*it];
        if (!n.directory || !n.modified) {
            continue;
        }
        if (stop_.stop_requested()) {
            return std::unexpected(cancelled());
        }
        auto opened = open(*it);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        auto handle = opened->get(); // shares the open handle
        if (auto r = handle.set_modified_time(*n.modified); !r) {
            return r;
        }
    }
    return {};
}

std::vector<std::size_t> OutputTree::preorder() const {
    std::vector<std::size_t> order;
    order.reserve(nodes_.size());
    std::vector<std::size_t> todo(top_.rbegin(), top_.rend());
    while (!todo.empty()) {
        const auto k = todo.back();
        todo.pop_back();
        order.push_back(k);
        todo.insert(todo.end(), children_[k].rbegin(), children_[k].rend());
    }
    return order;
}

std::vector<std::string> OutputTree::names(const std::vector<std::size_t> &kids) const {
    std::vector<std::string> out;
    out.reserve(kids.size());
    for (const auto k : kids) {
        out.push_back(nodes_[k].name);
    }
    return out;
}

std::expected<void, Error> OutputTree::publish(bool contents, solid::ProgressReporter *progress) {
    if (!contents) {
        progress = nullptr;
    }
    if (progress != nullptr) {
        std::uint64_t total = 0;
        std::uint64_t files = 0;
        for (const auto &n : nodes_) {
            total += n.directory ? 0 : n.size;
            files += n.directory ? 0U : 1U;
        }
        progress->begin(ProgressPhase::checking, total, files);
    }
    try {
        if (auto r = set_directory_times(); !r) {
            return r;
        }
        // The chain may hold creating handles (with DELETE access); the checks open their own.
        chain_.clear();
        if (auto r = staging_.require_exact_children(names(top_)); !r) {
            return r;
        }
        for (const auto k : preorder()) {
            if (stop_.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto &n = nodes_[k];
            if (!n.made) {
                return std::unexpected(
                    Error{ErrorCode::integrity_error, "a file was not finished: " + n.name});
            }
            auto parent = open(n.parent);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            if (!n.directory) {
                if (progress != nullptr) {
                    progress->working(this, n.name, 0, n.size);
                }
                if (auto r = parent->get().verify_owned_file(
                        n.name, n.id, n.size, contents ? std::optional{n.crc32c} : std::nullopt,
                        stop_, OwnedFileExtras{n.executable, zone_});
                    !r) {
                    return r;
                }
                if (progress != nullptr) {
                    progress->add(n.size, 1);
                }
                continue;
            }
            auto child = parent->get().open_owned_child(n.name, n.id);
            if (!child) {
                return std::unexpected(child.error());
            }
            if (auto r = child->require_exact_children(names(children_[k])); !r) {
                return r;
            }
            chain_.emplace_back(k, std::move(*child));
        }
        chain_.clear();
        if (progress != nullptr) {
            progress->end();
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory checking the tree"});
    }
    return staging_.commit_staged();
}

std::string OutputTree::rollback() {
    chain_.clear();
    std::size_t failures = 0;
    std::string first;
    const auto note = [&](const Error &e) {
        if (failures++ == 0) {
            first = e.message;
        }
    };
    try {
        const auto order = preorder();
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            const auto &n = nodes_[*it];
            if (!n.made) {
                continue; // a session that never committed removed its own temporary
            }
            auto parent = open(n.parent);
            if (!parent) {
                note(parent.error());
                continue;
            }
            if (auto r = parent->get().remove_owned_child(n.name, n.id, n.directory); !r) {
                note(r.error());
            }
        }
    } catch (const std::bad_alloc &) {
        note(Error{ErrorCode::resource_limit, "out of memory during cleanup"});
    }
    chain_.clear();
    if (auto r = staging_.discard_empty(); !r) {
        note(r.error());
    }
    if (failures == 0) {
        return {};
    }
    return "cleanup incomplete (" + std::to_string(failures) + " objects, first: " + first +
           "); a .seedarc-*.tmp directory may remain next to the target";
}

std::expected<std::reference_wrapper<const SafeOutputDirectory>, Error>
OutputTree::open(std::size_t k) {
    if (k == root) {
        chain_.clear();
        return std::cref(staging_);
    }
    std::vector<std::size_t> path;
    for (auto p = k; p != root; p = nodes_[p].parent) {
        path.push_back(p);
    }
    std::ranges::reverse(path);
    std::size_t keep = 0;
    while (keep < chain_.size() && keep < path.size() && chain_[keep].first == path[keep]) {
        ++keep;
    }
    chain_.erase(chain_.begin() + static_cast<std::ptrdiff_t>(keep), chain_.end());
    for (auto i = keep; i < path.size(); ++i) {
        const auto &above = i == 0 ? staging_ : chain_.back().second;
        auto child = above.open_owned_child(nodes_[path[i]].name, nodes_[path[i]].id);
        if (!child) {
            return std::unexpected(child.error());
        }
        chain_.emplace_back(path[i], std::move(*child));
    }
    return std::cref(chain_.back().second);
}
} // namespace seedarc::experimental::foreign
