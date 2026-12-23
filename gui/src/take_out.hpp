// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Files out of an archive into a temporary directory, for those who look at them, open them or
// drag them away. Runs on the caller's thread.

#include "seedarc/foreign_archive.hpp"
#include "settings_store.hpp"

#include <QString>
#include <QStringList>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>

namespace seedarc::gui {

struct TakeRequest {
    QString archive;
    QStringList paths; // files, or folders with everything below them
    RuntimeConfig runtime;
    // An archive of another program, with what reading it takes (ExtractRequest).
    bool foreign = false;
    std::optional<QString> password;
    seedarc::experimental::ForeignNameEncoding nameEncoding =
        seedarc::experimental::ForeignNameEncoding::automatic;
};

struct Taken {
    std::uint64_t bytes = 0;
    // Empty when it worked. foreign_password_needed or foreign_wrong_password, as they are, when
    // the archive needs a password or another one.
    QString problem;
    QString details; // the core's own words, when `problem` puts them plainly
};

// Extracts into `directory`, which must not exist while its parent does. Refuses what expands
// suspiciously and what leaves the disk too little room. Nothing is left when it fails.
[[nodiscard]] Taken takeOut(const TakeRequest &request, const QString &directory,
                            std::stop_source &stop,
                            const std::function<void(std::uint64_t, std::uint64_t)> &progress);

// Removes the tree below `path`, never what a link in it points to. False: something is in use.
bool removeTree(const QString &path);

// Gives `file` the archive's mark of the web, if it has one; an unreadable one becomes the plain
// internet mark. False: the file could not be marked.
[[nodiscard]] bool passOnMark(const std::filesystem::path &archive,
                              const std::filesystem::path &file);
// The security zone (URLZONE) of that mark; empty: not marked.
[[nodiscard]] std::optional<std::uint32_t> markedZone(const QString &archive);

void wipePassword(std::optional<QString> &password);

} // namespace seedarc::gui
