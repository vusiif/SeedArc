// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What Explorer's right-click commands ask for (SHELL-001): `seedarc_gui --shell <action>
// --list <file>`. The list file holds the selected paths; this file reads it and names the output.
// It uses Qt Core only.

#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace seedarc::gui {

enum class ShellAction : std::uint8_t {
    CompressQuick,  // the defaults from the settings, no questions
    CompressDialog, // the same, shown first so that they can be changed
    ExtractQuick,   // each archive into a folder of its name next to it
    ExtractDialog,  // the same, asking first where to
};

// "compress-quick", "compress-dialog", "extract-quick", "extract-dialog"; nullopt for anything
// else.
[[nodiscard]] std::optional<ShellAction> parseShellAction(const QString &name);

// %TEMP%\SeedArc: the only place a list file is read from.
[[nodiscard]] QString shellListDirectory();

struct ShellList {
    QStringList paths; // absolute, '/' separators, without duplicates; empty when `error` is set
    QString error;
};

// Reads and then deletes a list file: UTF-8, one absolute path per line, empty lines ignored. The
// file is untrusted: it must be an ordinary file directly in `directory`, of a bounded size and
// number of lines, and one bad line refuses the whole list. A file elsewhere is not touched.
[[nodiscard]] ShellList readShellList(const QString &listFile,
                                      const QString &directory = shellListDirectory());

struct OutputPlace {
    QString directory;
    QString stem; // without extension
};

// Where 直接压缩 puts its archive: next to a single item under its full name (a.txt gives
// a.txt.sarc), or for several items in their folder under the folder's name. nullopt when one of
// them is a drive or share root, which has neither a name nor a place next to it.
[[nodiscard]] std::optional<OutputPlace> compressOutputPlace(const QStringList &paths);

// Next to the archive, under its name without the archive extension (a.tar.gz gives a,
// b.part1.rar gives b).
[[nodiscard]] OutputPlace extractOutputPlace(const QString &archivePath);

// `stem` + `extension` in `directory`, or the first of "stem (2)", "stem (3)" ... that does not
// exist, with native separators; empty when too many are taken. The core still refuses to replace
// anything, should the name be taken in the meantime.
[[nodiscard]] QString freeOutputPath(const OutputPlace &place, const QString &extension);

// Without b.part2.rar and later when b.part1.rar is selected too: extracting the first volume
// reads the others.
[[nodiscard]] QStringList withoutFollowingVolumes(const QStringList &archives);

} // namespace seedarc::gui
