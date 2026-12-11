// SPDX-License-Identifier: GPL-3.0-or-later
// extract_archive (port plan P3; selections and consolidate_archive P7): a solid archive, or part
// of it, into a new directory through safe output.
//
// Frames hold files grouped by recipe, not in path order, so the tree is planned from the index
// first: every directory is created up front, then each file is written below its directory as
// its frame is decoded (the handles of the current directory chain stay open and are reopened by
// recorded identity when the chain changes). Before publication the staged tree is checked again
// as a whole; on failure everything this run created is removed by identity, newest first.
#include "seedarc/safe_output.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/decode.hpp"
#include "solid/pack.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seedarc::experimental {
namespace {
constexpr auto root = static_cast<std::size_t>(-1);

Error cancelled() { return {ErrorCode::cancelled, "extraction cancelled"}; }

struct Node {
    std::string name;
    std::size_t parent = root;
    bool directory = false;
    bool made = false; // created by this run (and so to be removed on failure)
    ObjectId id;
    std::uint64_t size = 0; // files
    std::uint32_t crc = 0;  // files
};

class Staging {
  public:
    // `nested`: the tree goes below one directory `nested_name` inside the staging directory
    // (consolidate packs it from there, while this object still holds the staging directory).
    Staging(SafeOutputDirectory staging, std::stop_token stop, bool nested = false)
        : staging_(std::move(staging)), stop_(std::move(stop)), nested_(nested) {}

    static constexpr std::string_view nested_name = "tree";

    // Nodes for every picked file, every picked recorded empty directory and every directory above
    // one; children in first-seen order. `files` and `directories` have one flag per entry and per
    // recorded empty directory.
    std::expected<void, Error> plan(const solid::Index &index, std::span<const char> files,
                                    std::span<const char> directories) {
        try {
            if (nested_) {
                Node n;
                n.name = nested_name;
                n.directory = true;
                nodes_.push_back(std::move(n));
                children_.emplace_back();
                top_.push_back(0);
                base_ = 0;
            }
            std::map<std::string, std::size_t, std::less<>> seen; // path -> node
            // Adds the nodes of `path`; its last component is a file unless `directory`.
            const auto add = [&](const std::string &path, bool directory,
                                 const solid::Entry *file) -> std::expected<std::size_t, Error> {
                std::size_t parent = base_;
                std::size_t start = 0;
                for (;;) {
                    const auto slash = path.find('/', start);
                    const auto last = slash == std::string::npos;
                    const auto prefix = std::string_view{path}.substr(0, last ? path.size() : slash);
                    const auto it = seen.find(prefix);
                    if (it != seen.end()) {
                        // parse_index's manifest check already refuses these; never rely on it.
                        if (last || !nodes_[it->second].directory) {
                            return std::unexpected(solid::malformed(
                                "archive path is both a file and a directory, or repeated: " +
                                path));
                        }
                        parent = it->second;
                    } else {
                        Node n;
                        n.name = path.substr(start, prefix.size() - start);
                        n.parent = parent;
                        n.directory = !last || directory;
                        if (last && file != nullptr) {
                            n.size = file->size;
                            n.crc = file->crc;
                        }
                        nodes_.push_back(std::move(n));
                        children_.emplace_back();
                        const auto k = nodes_.size() - 1;
                        (parent == root ? top_ : children_[parent]).push_back(k);
                        seen.emplace(std::string{prefix}, k);
                        parent = k;
                    }
                    if (last) {
                        return parent;
                    }
                    start = slash + 1;
                }
            };
            file_node_.reserve(index.entries.size());
            for (std::size_t i = 0; i < index.entries.size(); ++i) {
                if (files[i] == 0) {
                    file_node_.push_back(root);
                    continue;
                }
                auto k = add(index.entries[i].path, false, &index.entries[i]);
                if (!k) {
                    return std::unexpected(k.error());
                }
                file_node_.push_back(*k);
                ++picked_;
            }
            for (std::size_t i = 0; i < index.directories.size(); ++i) {
                if (directories[i] == 0) {
                    continue;
                }
                if (auto k = add(index.directories[i], true, nullptr); !k) {
                    return std::unexpected(k.error());
                }
            }
        } catch (const std::bad_alloc &) {
            return std::unexpected(Error{ErrorCode::resource_limit, "out of memory planning the tree"});
        }
        return {};
    }

    // Depth-first pre-order: parents before children, each subtree contiguous.
    std::vector<std::size_t> preorder() const {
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

    std::expected<std::uint64_t, Error> make_directories() {
        std::uint64_t made = 0;
        for (const auto k : preorder()) {
            if (stop_.stop_requested()) {
                return std::unexpected(cancelled());
            }
            if (!nodes_[k].directory) {
                continue;
            }
            auto parent = open(nodes_[k].parent);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            auto child = parent->get().create_child(nodes_[k].name);
            if (!child) {
                return std::unexpected(child.error());
            }
            const auto id = child->identity();
            if (!id) {
                (void)child->discard_empty(); // not recorded yet, so remove it here
                return std::unexpected(id.error());
            }
            nodes_[k].id = *id;
            nodes_[k].made = true;
            ++made;
            chain_.emplace_back(k, std::move(*child)); // its children come next in pre-order
        }
        return made;
    }

    // One piece of file `entry`; a split file's session stays open from its first piece to its
    // last (decode checks the file's CRC32C before handing over the last piece). The commit sets
    // the recorded modification time after the last write.
    std::expected<void, Error> write(const solid::Entry &e, std::size_t entry,
                                     std::span<const std::byte> bytes, solid::Piece piece) {
        if (file_node_[entry] == root) {
            return std::unexpected(Error{ErrorCode::integrity_error, "unpicked file written"});
        }
        auto &n = nodes_[file_node_[entry]];
        auto open_file = writing_.find(entry);
        if (piece.offset == 0) {
            if (open_file != writing_.end()) {
                return std::unexpected(Error{ErrorCode::integrity_error, "file written twice"});
            }
            auto parent = open(n.parent);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            auto file = parent->get().begin_file(n.name);
            if (!file) {
                return std::unexpected(file.error());
            }
            open_file = writing_.emplace(entry, std::move(*file)).first;
        } else if (open_file == writing_.end() || open_file->second.bytes_written() != piece.offset) {
            return std::unexpected(Error{ErrorCode::integrity_error, "file pieces out of order"});
        }
        auto &file = open_file->second;
        if (auto r = file.append(bytes); !r) {
            writing_.erase(open_file); // the session removes its own temporary
            return r;
        }
        if (!piece.last) {
            return {};
        }
        const auto id = file.identity();
        auto r = file.set_modified_time(e.modified);
        if (r) {
            r = file.commit(e.size, stop_);
        }
        writing_.erase(open_file);
        if (!r) {
            return r; // the session removed its own temporary
        }
        n.id = id;
        n.made = true;
        return {};
    }

    // Every staged directory holds exactly the planned names; every file keeps its identity, one
    // link, its size and its CRC32C.
    std::expected<void, Error> check() {
        chain_.clear();
        if (!writing_.empty()) {
            return std::unexpected(Error{ErrorCode::integrity_error,
                                         "solid archive: a split file ended early"});
        }
        const auto names = [this](const std::vector<std::size_t> &kids) {
            std::vector<std::string> out;
            out.reserve(kids.size());
            for (const auto k : kids) {
                out.push_back(nodes_[k].name);
            }
            return out;
        };
        if (auto r = staging_.require_exact_children(names(top_)); !r) {
            return r;
        }
        for (const auto k : preorder()) {
            if (stop_.stop_requested()) {
                return std::unexpected(cancelled());
            }
            const auto &n = nodes_[k];
            auto parent = open(n.parent);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            if (!n.directory) {
                if (auto r = parent->get().verify_owned_file(n.name, n.id, n.size, n.crc, stop_); !r) {
                    return r;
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
        if (stop_.stop_requested()) {
            return std::unexpected(cancelled());
        }
        return {};
    }

    // check(), then the rename to the final name.
    std::expected<void, Error> publish() {
        if (auto r = check(); !r) {
            return r;
        }
        return staging_.commit_staged();
    }

    // The staging directory's own name while it is not published.
    std::optional<std::string> staging_name() const { return staging_.staging_name(); }

    bool picked(std::size_t entry) const noexcept { return file_node_[entry] != root; }

    // Removes what this run created, children before parents, each only by its recorded
    // identity; then the staging directory. Returns a description of anything left behind.
    std::string rollback() {
        writing_.clear(); // unfinished sessions remove their own temporaries
        chain_.clear();
        std::size_t failures = 0;
        std::string first;
        const auto note = [&](const Error &e) {
            if (failures++ == 0) {
                first = e.message;
            }
        };
        const auto order = preorder();
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            const auto &n = nodes_[*it];
            if (!n.made) {
                continue;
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

    std::size_t entries() const noexcept { return picked_; }

  private:
    // The open handle of directory `k` (root: the staging directory). Keeps the chain of open
    // handles from the top down to it, reusing the common part of the previous chain.
    std::expected<std::reference_wrapper<const SafeOutputDirectory>, Error> open(std::size_t k) {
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

    SafeOutputDirectory staging_;
    std::stop_token stop_;
    std::vector<Node> nodes_;
    std::vector<std::vector<std::size_t>> children_;
    std::vector<std::size_t> top_;       // children of the staging directory
    std::vector<std::size_t> file_node_; // entry index -> node (root: not picked)
    std::size_t picked_ = 0;
    bool nested_ = false;
    std::size_t base_ = root; // the node the archive's top level goes below
    std::vector<std::pair<std::size_t, SafeOutputDirectory>> chain_;
    std::map<std::size_t, SafeOutputFile> writing_; // entry -> split file between pieces
};

std::string utf8(const std::filesystem::path &p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char *>(u.data()), u.size()};
}

// What a selection picks: one flag per entry, per recorded empty directory and per frame.
struct Pick {
    std::vector<char> files;
    std::vector<char> directories;
    std::vector<char> frames;
};

std::expected<Pick, Error> pick(const solid::Index &index, std::span<const std::string> paths) {
    Pick p;
    try {
        const bool all = paths.empty();
        p.files.assign(index.entries.size(), all ? 1 : 0);
        p.directories.assign(index.directories.size(), all ? 1 : 0);
        p.frames.assign(index.frames.size(), 0);
        for (const auto &given : paths) {
            std::string_view want = given;
            while (want.ends_with('/')) {
                want.remove_suffix(1);
            }
            if (want.empty()) {
                return std::unexpected(Error{ErrorCode::invalid_argument,
                                             "an empty path selects nothing: '" + given + "'"});
            }
            // `want` itself, or anything below it as a directory.
            const auto covers = [want](std::string_view path) {
                return path.starts_with(want) &&
                       (path.size() == want.size() || path[want.size()] == '/');
            };
            bool found = false;
            for (std::size_t i = 0; i < index.entries.size(); ++i) {
                if (covers(index.entries[i].path)) {
                    p.files[i] = 1;
                    found = true;
                }
            }
            for (std::size_t i = 0; i < index.directories.size(); ++i) {
                if (covers(index.directories[i])) {
                    p.directories[i] = 1;
                    found = true;
                }
            }
            if (!found) {
                return std::unexpected(
                    Error{ErrorCode::invalid_argument, "not in the archive: " + given});
            }
        }
        for (std::size_t i = 0; i < index.entries.size(); ++i) {
            if (p.files[i] != 0) {
                const auto &e = index.entries[i];
                std::fill_n(p.frames.begin() + e.frame, e.frames, char{1}); // ranges checked
            }
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory selecting files"});
    }
    return p;
}

// The staging directory for `target`, next to it.
std::expected<SafeOutputDirectory, Error> staging_for(const std::filesystem::path &target) {
    const auto parent = SafeOutputDirectory::open_existing(target.parent_path());
    if (!parent) {
        return std::unexpected(parent.error());
    }
    return parent->create_staging_child(utf8(target.filename()));
}

// Plans, creates and writes the picked part of `a` below the staging directory and checks the
// staged tree; publishes nothing.
std::expected<void, Error> stage(Staging &staging, solid::ArchiveFile &a, const Pick &p,
                                 ExtractSummary &s, std::stop_token stop) {
    if (auto r = staging.plan(a.index, p.files, p.directories); !r) {
        return r;
    }
    auto made = staging.make_directories();
    if (!made) {
        return std::unexpected(made.error());
    }
    s.directories = *made;
    s.frames = static_cast<std::uint64_t>(std::ranges::count(p.frames, char{1}));
    const auto *first = a.index.entries.data();
    if (auto r = solid::visit_files(
            a,
            [&](const solid::Entry &e, std::span<const std::byte> bytes,
                solid::Piece piece) -> std::expected<void, Error> {
                if (stop.stop_requested()) {
                    return std::unexpected(cancelled());
                }
                const auto entry = static_cast<std::size_t>(&e - first);
                if (!staging.picked(entry)) {
                    return {}; // shares a frame with a picked file
                }
                if (auto w = staging.write(e, entry, bytes, piece); !w) {
                    return w;
                }
                s.bytes += bytes.size();
                s.files += piece.last ? 1 : 0;
                return {};
            },
            stop, {}, p.frames);
        !r) {
        return r;
    }
    if (s.files != staging.entries()) {
        return std::unexpected(Error{ErrorCode::integrity_error,
                                     "solid archive: not every file was in a frame"});
    }
    return staging.check();
}

std::expected<void, Error> with_cleanup(std::expected<void, Error> r, Staging &staging) {
    if (r) {
        return r;
    }
    auto error = r.error();
    if (const auto leftover = staging.rollback(); !leftover.empty()) {
        error.message += "; " + leftover;
    }
    return std::unexpected(std::move(error));
}
} // namespace

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::stop_token stop) {
    return extract_archive(archive, new_directory, {}, std::move(stop));
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::span<const std::string> paths,
                                                     std::stop_token stop) {
    return extract_archive(archive, new_directory, paths, ExtractOptions{}, std::move(stop));
}

std::expected<ExtractSummary, Error> extract_archive(const std::filesystem::path &archive,
                                                     const std::filesystem::path &new_directory,
                                                     std::span<const std::string> paths,
                                                     const ExtractOptions &options,
                                                     std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(new_directory, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output directory"});
    }
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    const auto picked = pick(a->index, paths); // before anything is created
    if (!picked) {
        return std::unexpected(picked.error());
    }
    // What the selection will write, from the index (saturating: aliases of a split file can
    // declare more than 2^64 bytes); expansion-limits.md D3.
    std::uint64_t output = 0;
    for (std::size_t i = 0; i < a->index.entries.size(); ++i) {
        if (picked->files[i] != 0) {
            const auto size = a->index.entries[i].size;
            output = size > std::numeric_limits<std::uint64_t>::max() - output
                         ? std::numeric_limits<std::uint64_t>::max()
                         : output + size;
        }
    }
    if (options.on_plan) {
        options.on_plan(output, a->size);
    }
    if (options.max_output_bytes && output > *options.max_output_bytes) {
        return std::unexpected(Error{ErrorCode::resource_limit,
                                     "extraction would write " + std::to_string(output) +
                                         " bytes, more than the limit of " +
                                         std::to_string(*options.max_output_bytes)});
    }
    auto staging_dir = staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    Staging staging{std::move(*staging_dir), stop};
    ExtractSummary s;
    auto r = stage(staging, *a, *picked, s, stop);
    if (r) {
        r = staging.publish();
    }
    if (auto done = with_cleanup(std::move(r), staging); !done) {
        return std::unexpected(done.error());
    }
    return s;
}

std::expected<ConsolidateSummary, Error> consolidate_archive(const std::filesystem::path &archive,
                                                             const std::filesystem::path &output,
                                                             const PackOptions &options,
                                                             std::stop_token stop) {
    std::error_code ec;
    const auto target = std::filesystem::absolute(output, ec);
    if (ec || !target.has_filename() || !target.has_parent_path()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "invalid output path"});
    }
    auto a = solid::open_archive(archive);
    if (!a) {
        return std::unexpected(a.error());
    }
    const auto &before = a->index;
    ConsolidateSummary s;
    s.generations_before = static_cast<std::uint32_t>(before.generations.size());
    s.archive_bytes_before = a->size;
    s.recipe_from_last = options.recipe.empty();
    PackOptions pack = options;
    // The times come from the index (hooks.adjust below), not from the extracted files.
    pack.time_resolution_ns = exact_time_resolution_ns;
    if (s.recipe_from_last) {
        pack.recipe = solid::recipe_text(before.generations.back().recipe);
    } else if (!solid::parse_recipe(options.recipe)) { // before the extraction, not after it
        return std::unexpected(Error{ErrorCode::invalid_argument,
                                     "not a solid recipe (canonical text or 0x Seed value)"});
    }
    std::map<std::string_view, const solid::Entry *, std::less<>> old;
    try {
        for (const auto &e : before.entries) {
            old.emplace(e.path, &e);
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory reading the index"});
    }
    const auto differs = [](std::string_view what) {
        return std::unexpected(Error{ErrorCode::integrity_error,
                                     "consolidate: the rebuilt archive differs from the old one: " +
                                         std::string{what}});
    };
    solid::PackHooks hooks;
    // The extracted files carry the recorded times only as precisely as this file system keeps
    // them: the index's own values go into the new archive.
    hooks.adjust = [&](solid::Index &index) -> std::expected<void, Error> {
        if (index.entries.size() != before.entries.size()) {
            return differs("file count");
        }
        for (auto &e : index.entries) {
            const auto it = old.find(e.path);
            if (it == old.end() || it->second->size != e.size) {
                return differs(e.path);
            }
            e.modified = it->second->modified;
        }
        return {};
    };
    hooks.before_commit = [&](const solid::Index &index) -> std::expected<void, Error> {
        if (index.entries.size() != before.entries.size() ||
            index.directories != before.directories) {
            return differs("file count or empty directories");
        }
        for (const auto &e : index.entries) {
            const auto it = old.find(e.path);
            if (it == old.end() || it->second->size != e.size || it->second->crc != e.crc ||
                it->second->modified != e.modified) {
                return differs(e.path);
            }
        }
        return {};
    };

    auto staging_dir = staging_for(target);
    if (!staging_dir) {
        return std::unexpected(staging_dir.error());
    }
    Staging staging{std::move(*staging_dir), stop, true};
    ExtractSummary extracted;
    std::expected<PackSummary, Error> packed =
        std::unexpected(Error{ErrorCode::integrity_error, "not packed"});
    const auto everything = pick(before, {});
    auto r = everything ? stage(staging, *a, *everything, extracted, stop)
                        : std::expected<void, Error>{std::unexpected(everything.error())};
    if (r) {
        const auto name = staging.staging_name();
        if (!name) {
            r = std::unexpected(Error{ErrorCode::integrity_error, "staging directory has no name"});
        } else {
            const auto tree = target.parent_path() /
                              std::filesystem::path{std::u8string{name->begin(), name->end()}} /
                              std::filesystem::path{Staging::nested_name};
            packed = solid::pack_tree_with(tree, target, pack, hooks, stop);
            if (!packed) {
                r = std::unexpected(packed.error());
            }
        }
    }
    // The staging tree is never published: removed by identity whether packing worked or not.
    const auto leftover = staging.rollback();
    if (!r) {
        auto error = r.error();
        if (!leftover.empty()) {
            error.message += "; " + leftover;
        }
        return std::unexpected(std::move(error));
    }
    s.packed = std::move(*packed);
    s.leftover = leftover;
    return s;
}
} // namespace seedarc::experimental