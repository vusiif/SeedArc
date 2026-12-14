// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0019 (seed mapping revision 5): the per-file x86 filter. The rule and the liblzma calls
// (codec/x86_filter.hpp), then archives of recipes with and without it.
#include "codec/x86_filter.hpp"
#include "solid_test_support.hpp"

#include <cstring>

namespace solid_test {
namespace {
namespace xc = seedarc::experimental::codec;

void put_le(std::vector<char> &b, std::size_t at, std::uint32_t v, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        b[at + i] = static_cast<char>((v >> (8 * i)) & 0xff);
    }
}

enum class Head {
    pe_x64,
    pe_i386,
    pe_arm64,
    elf_exec_x64,
    elf_dyn_i386,
    elf_rel_x64,
    elf_aarch64,
    macho_x64,
    macho_arm64,
    none
};

// `size` bytes: noise with many E8 (call rel32) instructions to a few fixed targets, so the x86
// filter turns them into repeated absolute values; then the head of the given kind.
std::vector<char> image(Head head, std::size_t size, std::uint64_t seed) {
    auto out = noise(size, seed);
    for (std::size_t at = 64; at + 5 <= size; at += 23) {
        const std::uint32_t target = 0x1000U * static_cast<std::uint32_t>(1 + (at / 23) % 5);
        out[at] = static_cast<char>(0xe8);
        put_le(out, at + 1, target - static_cast<std::uint32_t>(at + 5), 4);
    }
    const auto pe = [&](std::uint32_t machine) {
        out[0] = 'M';
        out[1] = 'Z';
        put_le(out, 0x3c, 0x80, 4);
        std::memcpy(out.data() + 0x80, "PE\0\0", 4);
        put_le(out, 0x84, machine, 2);
    };
    const auto elf = [&](std::uint32_t type, std::uint32_t machine) {
        std::memcpy(out.data(),
                    "\x7f"
                    "ELF",
                    4);
        put_le(out, 16, type, 2);
        put_le(out, 18, machine, 2);
    };
    const auto macho = [&](std::uint32_t cpu) {
        std::memcpy(out.data(), "\xcf\xfa\xed\xfe", 4);
        put_le(out, 4, cpu, 4);
    };
    switch (head) {
    case Head::pe_x64:
        pe(0x8664);
        break;
    case Head::pe_i386:
        pe(0x014c);
        break;
    case Head::pe_arm64:
        pe(0xaa64);
        break;
    case Head::elf_exec_x64:
        elf(2, 62);
        break;
    case Head::elf_dyn_i386:
        elf(3, 3);
        break;
    case Head::elf_rel_x64:
        elf(1, 62);
        break;
    case Head::elf_aarch64:
        elf(3, 183);
        break;
    case Head::macho_x64:
        macho(0x01000007);
        break;
    case Head::macho_arm64:
        macho(0x0100000c);
        break;
    case Head::none:
        out[0] = 'X';
        break;
    }
    return out;
}

std::span<const std::byte> bytes_of(const std::vector<char> &v) {
    return std::as_bytes(std::span{v});
}
std::span<std::byte> bytes_of(std::vector<char> &v) { return std::as_writable_bytes(std::span{v}); }

void rule_tests() {
    for (const auto head :
         {Head::pe_x64, Head::pe_i386, Head::elf_exec_x64, Head::elf_dyn_i386, Head::macho_x64}) {
        check(xc::x86_filter_applies(bytes_of(image(head, 8192, 1))),
              "x86 rule accepts head kind " + std::to_string(static_cast<int>(head)));
    }
    for (const auto head :
         {Head::pe_arm64, Head::elf_rel_x64, Head::elf_aarch64, Head::macho_arm64, Head::none}) {
        check(!xc::x86_filter_applies(bytes_of(image(head, 8192, 1))),
              "x86 rule refuses head kind " + std::to_string(static_cast<int>(head)));
    }
    check(!xc::x86_filter_applies(bytes_of(image(Head::pe_x64, xc::x86_head_bytes, 2))),
          "x86 rule: a file of exactly the head is not filtered");
    check(xc::x86_filter_applies(bytes_of(image(Head::pe_x64, xc::x86_head_bytes + 1, 2))),
          "x86 rule: one byte past the head is");
    check(!xc::x86_filter_applies({}), "x86 rule: an empty file");
    // The PE header pointer: its 6 bytes (signature and machine) must lie inside the head.
    auto pe = image(Head::pe_x64, 8192, 3);
    std::memcpy(pe.data() + 4090, "PE\0\0", 4);
    put_le(pe, 4094, 0x8664, 2);
    put_le(pe, 0x3c, 4090, 4);
    check(xc::x86_filter_applies(bytes_of(pe)), "x86 rule: a PE header ending at the head's end");
    std::memcpy(pe.data() + 4091, "PE\0\0", 4);
    put_le(pe, 4095, 0x8664, 2); // runs one byte past the head
    put_le(pe, 0x3c, 4091, 4);
    check(!xc::x86_filter_applies(bytes_of(pe)), "x86 rule: a PE header past the head");
    put_le(pe, 0x3c, 0xffffffffU, 4);
    check(!xc::x86_filter_applies(bytes_of(pe)), "x86 rule: a PE pointer far outside");

    // In place, head untouched, the inverse restores every size near the end (liblzma leaves at
    // most 4 bytes at the end as they are).
    for (const std::size_t size : {std::size_t{4097}, std::size_t{4100}, std::size_t{4101},
                                   std::size_t{4102}, std::size_t{70'000}}) {
        const auto original = image(Head::pe_x64, size, 4);
        auto work = original;
        xc::x86_filter_encode(bytes_of(work));
        const bool head_same = std::equal(work.begin(), work.begin() + 4096, original.begin());
        xc::x86_filter_decode(bytes_of(work));
        check(head_same && work == original,
              "x86 filter round trip at size " + std::to_string(size));
        if (size == 70'000) {
            auto filtered = original;
            xc::x86_filter_encode(bytes_of(filtered));
            check(filtered != original, "x86 filter changes call instructions");
        }
    }
    // A fixed vector (revision 5 semantics): E8 00000000 at file offset 4096 is a call to 4101,
    // stored as that absolute address.
    std::vector<char> v(4096 + 16, 0);
    auto head = image(Head::pe_x64, 4096, 5);
    std::copy(head.begin(), head.end(), v.begin());
    v[4096] = static_cast<char>(0xe8);
    xc::x86_filter_encode(bytes_of(v));
    const std::vector<char> want{static_cast<char>(0xe8), 0x05, 0x10, 0x00, 0x00};
    check(std::equal(want.begin(), want.end(), v.begin() + 4096), "x86 filter fixed vector");
}

#if defined(_WIN32) || defined(__linux__)
// The frame bytes of an archive, in frame order.
std::vector<std::vector<char>> frames_of(const fs::path &archive) {
    const auto bytes = read_all(archive);
    const auto opened = solid::open_archive(archive);
    std::vector<std::vector<char>> out;
    for (const auto &f : opened ? opened->index.frames : std::vector<solid::Frame>{}) {
        const auto at = bytes.begin() + static_cast<std::ptrdiff_t>(f.offset);
        out.emplace_back(at, at + static_cast<std::ptrdiff_t>(f.stored));
    }
    return out;
}

std::uint8_t revision_byte(const fs::path &archive) {
    const auto opened = solid::open_archive(archive);
    return opened && !opened->index.generations.empty() &&
                   opened->index.generations[0].body.size() > 16
               ? std::to_integer<std::uint8_t>(opened->index.generations[0].body[16])
               : 0;
}

void archive_filter_tests(const fs::path &work) {
    constexpr std::uint64_t limit = std::uint64_t{16} << 20;
    const std::string plain = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
    const std::string x86 = plain + "/x86";

    // 1. Files the rule filters (and an alias of one), next to ones it leaves alone.
    const auto tree = work / "x86-tree";
    const auto app = image(Head::pe_x64, 256 * 1024, 11);
    write_all(tree / "app.exe", app);
    write_all(tree / "app-copy.exe", app);
    write_all(tree / "lib" / "libx.so", image(Head::elf_dyn_i386, 64 * 1024, 12));
    write_all(tree / "tool", image(Head::macho_x64, 20 * 1024, 13));
    write_all(tree / "edge-4097.exe", image(Head::pe_x64, 4097, 14));
    write_all(tree / "edge-4100.exe", image(Head::pe_i386, 4100, 15));
    write_all(tree / "edge-4096.exe", image(Head::pe_x64, 4096, 16));
    write_all(tree / "arm.exe", image(Head::pe_arm64, 64 * 1024, 17));
    write_all(tree / "notes.txt", text("not an image ", 200));
    write_all(tree / "empty", {});
    const auto a_plain = work / "x86-plain.sarc";
    const auto a_x86 = work / "x86-on.sarc";
    const auto p_plain = pack_tree(tree, a_plain, pack_options(plain, 1u));
    const auto p_x86 = pack_tree(tree, a_x86, pack_options(x86, 1u));
    check(p_plain && p_x86,
          "x86: both packs" + (p_x86 ? std::string{} : ": " + p_x86.error().message));
    check(revision_byte(a_plain) == 4 && revision_byte(a_x86) == 5,
          "x86: the GEN record is revision 4 without the filter, 5 with it");
    const auto opened = solid::open_archive(a_x86);
    check(opened && !opened->index.generations.empty() &&
              solid::recipe_text(opened->index.generations[0].recipe) == x86,
          "x86: the archive reads back the filtered recipe");
    check(fs::file_size(a_x86) < fs::file_size(a_plain),
          "x86: the filter makes call-heavy images smaller");
    check(verify_archive(a_x86).has_value(), "x86: verify");
    const auto out = work / "x86-out";
    const auto got = extract_archive(a_x86, out);
    check(got.has_value(), "x86: extract" + (got ? std::string{} : ": " + got.error().message));
    check_same_tree(snapshot(out), snapshot(tree), "x86: round trip");
    check(pack_tree(tree, work / "x86-j4.sarc", pack_options(x86, 4u)).has_value() &&
              read_all(a_x86) == read_all(work / "x86-j4.sarc"),
          "x86: bytes do not depend on the thread count");

    // 2. Nothing the rule filters: a split image (above the frame limit), a non-x86 image, a head
    // of exactly 4096 bytes, text. The frames are those of the recipe without the filter.
    const auto none = work / "x86-none";
    write_all(none / "big.exe", image(Head::pe_x64, static_cast<std::size_t>(2 * limit + 777), 21));
    write_all(none / "arm.exe", image(Head::pe_arm64, 64 * 1024, 22));
    write_all(none / "edge-4096.exe", image(Head::pe_x64, 4096, 23));
    write_all(none / "notes.txt", text("plain ", 100));
    const auto n_plain = work / "x86-none-plain.sarc";
    const auto n_x86 = work / "x86-none-on.sarc";
    const auto q_plain = pack_tree(none, n_plain, pack_options(plain, 2u));
    const auto q_x86 = pack_tree(none, n_x86, pack_options(x86, 2u));
    check(q_plain && q_x86 && q_x86->split_files == 1, "x86: packs with a split image");
    const auto fp = frames_of(n_plain);
    check(!fp.empty() && fp == frames_of(n_x86),
          "x86: split, non-x86, 4096-byte and text files are not filtered");
    const auto out2 = work / "x86-none-out";
    check(extract_archive(n_x86, out2).has_value(), "x86: extract the unfiltered tree");
    check_same_tree(snapshot(out2), snapshot(none), "x86: round trip of the unfiltered tree");

    // 3. The same tree under the filtered recipe changes the frames that hold images.
    check(frames_of(a_plain) != frames_of(a_x86), "x86: the filtered frames differ");

    // 4. A tier: every tier carries the filter (ADR-0019, all five tiers).
    const auto fastest = find_tier("fastest");
    const auto t = work / "x86-tier.sarc";
    const auto pt = fastest ? pack_tree(tree, t, pack_options(std::string{fastest->recipe}, 1u))
                            : std::unexpected(fastest.error());
    check(pt && revision_byte(t) == 5, "x86: the fastest tier writes revision 5");
    const auto out3 = work / "x86-tier-out";
    check(extract_archive(t, out3).has_value(), "x86: extract the tier archive");
    check_same_tree(snapshot(out3), snapshot(tree), "x86: tier round trip");
}
#endif
} // namespace

void filter_tests([[maybe_unused]] const fs::path *work) {
    rule_tests();
#if defined(_WIN32) || defined(__linux__)
    if (work) {
        archive_filter_tests(*work);
    }
#endif
}
} // namespace solid_test
