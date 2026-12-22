// SPDX-License-Identifier: GPL-3.0-or-later
// Fuzz target: archives of other programs through the 7-Zip subset (ADR-0023) and unrarun for
// RAR 5 (ADR-0024). The input is
// written to a scratch file (the interface reads files), then detected, listed and extracted into
// a scratch directory with small limits and a password at hand. Properties: extraction either
// publishes the target or leaves no target, and never leaves a temporary behind.
#include "seedarc/foreign_archive.hpp"

#include <algorithm>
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
    (void)detect_foreign_archive(input);
    const std::optional<std::string> password{"pw"};
    const auto listing = list_foreign_archive(input, limits, password);

    const auto target = dir / "out";
    std::error_code ec;
    fs::remove_all(target, ec);
    ForeignExtractOptions options;
    options.limits = limits;
    options.password = "pw";
    const auto r = extract_foreign_archive(input, target, options);
    require(r ? fs::is_directory(target) : !fs::exists(target));
    require(no_temporaries(dir));
    fs::remove_all(target, ec);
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
            fs::remove_all(target, ec);
        }
    }
    return 0;
}
