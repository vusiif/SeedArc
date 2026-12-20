// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The staging tree of a foreign extraction (ADR-0023). Unlike the solid archive's Staging, the
// tree is not known in advance (a .tar.gz is read once, front to back), so directories are made
// when the first entry below them arrives. Everything lives below one staging directory; the
// directory handles of the current chain stay open and others are reopened by recorded identity.
// publish() checks the whole tree again, then renames it; rollback() removes what this run
// created, children first, each by identity.
#include "seedarc/error.hpp"
#include "seedarc/safe_output.hpp"
#include "solid/progress.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace seedarc::experimental::foreign {
class OutputTree {
  public:
    OutputTree(SafeOutputDirectory staging, std::stop_token stop)
        : staging_(std::move(staging)), stop_(std::move(stop)) {}

    // Makes the directories of `components` (all of them); an existing directory is fine, a file
    // of that name is an error. Returns how many directories it created.
    std::expected<std::uint64_t, Error> make_directory(std::span<const std::string> components);

    // Makes the parent directories, then a new file session for the last component. The path
    // must be new: a second entry with the same path is an error. `file` is the node to pass to
    // committed().
    struct NewFile {
        SafeOutputFile session;
        std::size_t file = 0;
        std::uint64_t directories_made = 0;
    };
    std::expected<NewFile, Error> begin_file(std::span<const std::string> components);

    // After the session's successful commit.
    void committed(std::size_t file, const ObjectId &id, std::uint64_t size, std::uint32_t crc32c);

    // Every directory holds exactly its recorded names; every file keeps its identity, one link,
    // its size and (with `contents`) its CRC32C, each file's bytes added to `progress` (if any)
    // as it is re-read. Then the rename to the final name.
    std::expected<void, Error> publish(bool contents, solid::ProgressReporter *progress = nullptr);

    // A description of anything left behind; empty when everything was removed.
    std::string rollback();

  private:
    static constexpr auto root = static_cast<std::size_t>(-1);

    struct Node {
        std::string name;
        std::size_t parent = root;
        bool directory = false;
        bool made = false; // created by this run, so removed on failure
        ObjectId id;
        std::uint64_t size = 0;
        std::uint32_t crc32c = 0;
    };

    // The node of directory `components`, made where missing.
    std::expected<std::size_t, Error> directory(std::span<const std::string> components,
                                                std::uint64_t &made);
    std::expected<std::reference_wrapper<const SafeOutputDirectory>, Error> open(std::size_t k);
    std::vector<std::size_t> preorder() const;
    std::vector<std::string> names(const std::vector<std::size_t> &kids) const;

    SafeOutputDirectory staging_;
    std::stop_token stop_;
    std::vector<Node> nodes_;
    std::vector<std::vector<std::size_t>> children_;
    std::vector<std::size_t> top_;
    // Child lookup: (parent, name) -> node.
    std::map<std::pair<std::size_t, std::string>, std::size_t, std::less<>> index_;
    // Open handles from the top down to the directory used last.
    std::vector<std::pair<std::size_t, SafeOutputDirectory>> chain_;
};
} // namespace seedarc::experimental::foreign
