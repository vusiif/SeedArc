// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What is left of a damaged encrypted archive, read as the plain archive it held (ADR-0034
// section 7), for plan_salvage. Internal to libseedarc and its tests.

#include "seedarc/error.hpp"
#include "solid/decode.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>

namespace seedarc::experimental::solid {
// Whether the archive (opened without its index) was encrypted: as its header says, or when that is
// damaged, as any intact piece of an encrypted archive says that lies where it claims to. Only
// copies, which lie elsewhere: perhaps, or it is a plain one with an encrypted one packed in it.
enum class Encrypted : std::uint8_t { no, perhaps, yes };
[[nodiscard]] std::expected<Encrypted, Error> was_encrypted(ArchiveFile &archive,
                                                            const std::stop_token &stop);

struct Remains {
    std::shared_ptr<ArchiveFile> outer; // the encrypted archive
    // Its plain archive, without an index. Blocks that are missing or whose authentication code
    // does not fit read as zeros.
    ArchiveFile plain;
    // Of `outer`: what nothing in `plain` stands for, and what is missing at its end.
    std::uint64_t lost_bytes = 0;
};
// Fails with password_needed, wrong_password, or malformed_archive when every copy of the key
// parameters or of all heads is damaged: nobody can read it then.
[[nodiscard]] std::expected<Remains, Error> open_remains(ArchiveFile archive,
                                                         const std::optional<std::string> &password,
                                                         const std::stop_token &stop);
} // namespace seedarc::experimental::solid