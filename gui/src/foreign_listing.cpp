// SPDX-License-Identifier: GPL-3.0-or-later
#include "foreign_listing.hpp"

#include "archive_browser_model.hpp"

#include <QString>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace seedarc::gui {

namespace {

// A foreign entry's name as the file table shows it: separators kept, empty and "." components
// dropped (as extraction drops them). Other checks, ".." included, come only at extraction.
std::string tablePath(std::string_view path) {
    std::string out;
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
        if (part.empty() || part == ".") {
            continue;
        }
        if (!out.empty()) {
            out += '/';
        }
        out += part;
    }
    return out;
}

} // namespace

ForeignView foreignView(const seedarc::experimental::ForeignListing &listing) {
    using Kind = seedarc::experimental::ForeignEntryKind;
    ForeignView view;
    for (const auto &e : listing.entries) {
        view.encrypted += e.encrypted ? 1 : 0;
        // Shown as extraction will write it: NFC, so a decomposed "é" reads as one letter.
        auto path = QString::fromStdString(tablePath(e.path))
                        .normalized(QString::NormalizationForm_C)
                        .toStdString();
        if (e.kind == Kind::directory) {
            ++view.directories;
            if (!path.empty()) {
                view.listing.empty_directories.push_back(std::move(path));
            }
        } else if (e.kind == Kind::file) {
            ++view.files;
            if (e.size) {
                view.bytes += std::min(*e.size, UINT64_MAX - view.bytes);
            } else {
                view.allSizesKnown = false;
            }
            seedarc::experimental::ListedFile file;
            file.path = path.empty() ? std::string{"(no name)"} : std::move(path);
            file.size = e.size.value_or(0);
            file.decode_bytes = e.decode_bytes;
            file.modified = e.modified.value_or(ArchiveBrowserModel::kNoTime);
            view.listing.files.push_back(std::move(file));
        } else {
            ++view.skipped;
        }
    }
    return view;
}

} // namespace seedarc::gui
