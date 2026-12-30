// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: archives of other programs through the 7-Zip subset (ADR-0023) and unrarun for
// RAR (ADR-0024). The input is
// written to a scratch file (the interface reads files), then detected, listed and extracted into
// a scratch directory with small limits, input-derived password mode and legacy name encoding.
// Properties: detect/list agree when listing succeeds, extraction either publishes the target or
// leaves no target, and never leaves a temporary behind.
#include "seedarc/foreign_archive.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#define seedarc_getpid _getpid
#else
#include <unistd.h>
#define seedarc_getpid getpid
#endif

using namespace seedarc::experimental;
namespace fs = std::filesystem;

namespace {
void require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

const fs::path &scratch() {
    static const fs::path dir = [] {
        auto d = fs::temp_directory_path() /
                 ("seedarc-fuzz-foreign-" + std::to_string(seedarc_getpid()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

bool no_temporaries(const fs::path &dir) {
    for (const auto &e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().starts_with(".seedarc-")) {
            return false;
        }
    }
    return true;
}

void remove_clean(const fs::path &target) {
    std::error_code ec;
    fs::remove_all(target, ec);
    require(!ec);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const auto &dir = scratch();
    const auto input = dir / "input";
    {
        std::ofstream out(input, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
        require(static_cast<bool>(out));
    }
    ForeignLimits limits;
    limits.max_entries = 4096;
    limits.max_output_bytes = std::uint64_t{64} << 20;
    limits.max_dictionary_bytes = std::uint64_t{64} << 20; // RAR windows are allocated whole

    constexpr std::array<ForeignNameEncoding, 7> encodings{
        ForeignNameEncoding::automatic, ForeignNameEncoding::utf8,      ForeignNameEncoding::gbk,
        ForeignNameEncoding::big5,      ForeignNameEncoding::shift_jis, ForeignNameEncoding::euc_kr,
        ForeignNameEncoding::cp437};
    const auto encoding =
        size >= 2 ? encodings[data[size - 1] % encodings.size()] : ForeignNameEncoding::automatic;

    std::optional<std::string> password;
    if (size >= 1) {
        switch (data[0] & 3U) {
        case 0:
            password = std::nullopt;
            break;
        case 1:
            password = "pw";
            break;
        case 2:
            password = "password";
            break;
        default:
            password = "known-pass";
            break;
        }
    }

    const auto detected = detect_foreign_archive(input);
    ForeignListOptions list_options;
    list_options.limits = limits;
    list_options.password = password;
    list_options.name_encoding = encoding;
    auto listing = list_foreign_archive(input, list_options);
    // Also exercise decryption of the known fixture passwords when the input-derived mode lacked
    // one or missed, so corpus replay always reaches the encrypted RAR / 7z / zip decoders.
    if (!listing && (listing.error().message == foreign_password_needed ||
                     listing.error().message == foreign_wrong_password)) {
        for (const char *candidate : {"pw", "password", "known-pass"}) {
            if (password && *password == candidate) {
                continue;
            }
            list_options.password = candidate;
            listing = list_foreign_archive(input, list_options);
            if (listing) {
                password = candidate;
                break;
            }
        }
    }
    if (listing) {
        require(detected.has_value() && detected->has_value() && **detected == listing->layers);
    }

    const auto target = dir / "out";
    remove_clean(target);
    ForeignExtractOptions options;
    options.limits = limits;
    options.password = password;
    options.name_encoding = encoding;
    const auto r = extract_foreign_archive(input, target, options);
    require(r ? fs::is_directory(target) : !fs::exists(target));
    require(no_temporaries(dir));
    remove_clean(target);
    // One listed file by itself: whatever comes out of the whole archive comes out alone too.
    if (listing) {
        const auto &entries = listing->entries;
        const auto file = std::find_if(entries.rbegin(), entries.rend(), [](const auto &e) {
            return e.kind == ForeignEntryKind::file && !e.path.empty();
        });
        if (file != entries.rend()) {
            options.paths = {file->path};
            const auto one = extract_foreign_archive(input, target, options);
            require(one || !r);
            require(!one || (one->files == 1 && fs::is_directory(target)));
            require(one || !fs::exists(target));
            require(no_temporaries(dir));
            remove_clean(target);
        }
    }
    return 0;
}
