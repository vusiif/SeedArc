// SPDX-License-Identifier: GPL-3.0-or-later
// list_input (moved out of solid_archive.cpp unchanged, review 2026-12-14 batch 4).
#include "solid/input_source.hpp"

#include "seedarc/archive_path.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace seedarc::experimental::solid {
std::expected<Listing, Error> list_input(std::span<const std::filesystem::path> inputs,
                                         const ObjectId *skip, std::uint64_t max_files,
                                         std::stop_token stop) {
    if (inputs.empty()) {
        return std::unexpected(Error{ErrorCode::invalid_argument, "no input given"});
    }
    // Directories included; files are checked by the callers. The bound is shared by all inputs.
    const std::uint64_t max_entries = 2 * max_files;
    if (inputs.size() > max_entries) {
        return std::unexpected(Error{ErrorCode::resource_limit, "too many inputs"});
    }
    Listing out;
    std::vector<std::pair<InputEntry, std::uint32_t>> files;
    try {
        out.trees.reserve(inputs.size());
        for (const auto &input : inputs) {
            auto tree = InputTree::open(input);
            if (!tree) {
                return std::unexpected(tree.error());
            }
            out.trees.push_back(std::move(*tree));
        }
        out.named = out.trees.size() > 1 || !out.trees.front().is_directory();
        // Every input's name before any walk: a nameless one (a drive root) is refused at once,
        // and so are two inputs of the same name or names differing only in case (review
        // 2026-12-14 R16: two directories "dir" were merged when their files did not collide).
        std::vector<std::string> prefixes(out.trees.size());
        std::vector<PathEntry> names;
        for (std::size_t t = 0; out.named && t < out.trees.size(); ++t) {
            auto name = out.trees[t].root_name();
            if (!name) {
                return std::unexpected(name.error());
            }
            names.push_back({*name, out.trees[t].is_directory()});
            if (out.trees[t].is_directory()) {
                out.directories.push_back(*name);
                prefixes[t] = std::move(*name) + "/";
            }
        }
        if (names.size() > 1) {
            PathLimits limits;
            limits.max_entries = names.size();
            limits.max_metadata_bytes = std::numeric_limits<std::size_t>::max();
            if (auto ok = validate_manifest_paths(names, limits); !ok) {
                return std::unexpected(Error{ErrorCode::invalid_argument,
                                             "the inputs' paths clash: " + ok.error().message});
            }
        }
        std::uint64_t listed_entries = 0;
        for (std::uint32_t t = 0; t < out.trees.size(); ++t) {
            const auto &tree = out.trees[t];
            const auto &prefix = prefixes[t];
            internal::InputLimits limits;
            limits.max_index_bytes = std::numeric_limits<std::uint64_t>::max(); // trailer bounds it
            limits.max_entries = max_entries - listed_entries;
            limits.max_total_output = std::numeric_limits<std::uint64_t>::max(); // sums are checked
            auto listed = tree.enumerate(limits, skip, stop);
            if (!listed) {
                return std::unexpected(listed.error());
            }
            listed_entries += listed->size();
            for (auto &entry : *listed) {
                if (entry.components.empty()) {
                    if (entry.directory) {
                        continue; // a directory root itself
                    }
                    // A file root: its path is its own name already.
                } else {
                    entry.path.insert(0, prefix);
                }
                if (entry.directory) {
                    out.directories.push_back(std::move(entry.path));
                    continue;
                }
                files.emplace_back(std::move(entry), t);
            }
        }
        std::ranges::sort(files, {},
                          [](const auto &f) -> const std::string & { return f.first.path; });
        out.files.reserve(files.size());
        out.owner.reserve(files.size());
        for (auto &[entry, t] : files) {
            out.files.push_back(std::move(entry));
            out.owner.push_back(t);
        }
    } catch (const std::bad_alloc &) {
        return std::unexpected(Error{ErrorCode::resource_limit, "out of memory listing the input"});
    }
    std::ranges::sort(out.directories);
    return out;
}
} // namespace seedarc::experimental::solid
