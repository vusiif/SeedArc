// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0022 (seed mapping revision 6): KindProbe seedarc-r2 store routing and store_group = 0xff.
// Verifies routing of compressed vs non-compressed files, dedup aliases in store_group, split
// large stored files, exclusion from k>1 grouping_by_bytes, all-store archives, no x86 BCJ on
// store frames, append/splice/split/consolidate across revisions 4/5/6, InputFile::read_at
// boundaries, determinism across thread counts, and malformed rev-6 archive refusals.
#include "filesystem/input_tree.hpp"
#include "seedarc/kind_probe.hpp"
#include "solid/input_source.hpp"
#include "solid_test_support.hpp"

namespace solid_test {
namespace {
#if defined(_WIN32) || defined(__linux__)

std::vector<char> make_png(std::size_t payload_bytes, std::uint64_t seed) {
    // Valid PNG signature + IHDR chunk (KindProbe seedarc-r2 classifies as format=png,
    // payload=compressed, limited=false) followed by incompressible bytes.
    static constexpr unsigned char header[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, // PNG signature
        0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, // IHDR len=13
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, // 1x1
        0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde,
    };
    std::vector<char> out;
    out.reserve(sizeof(header) + payload_bytes);
    for (unsigned char b : header) {
        out.push_back(static_cast<char>(b));
    }
    const auto body = noise(payload_bytes, seed);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<char> make_zstd_like(std::size_t payload_bytes, std::uint64_t seed) {
    // Zstandard frame magic (0x28 0xb5 0x2f 0xfd) + deterministic noise; KindProbe seedarc-r2
    // matches zstd -> payload=compressed, limited=false.
    std::vector<char> out = noise(std::max<std::size_t>(payload_bytes, 16), seed);
    out[0] = static_cast<char>(0x28);
    out[1] = static_cast<char>(0xb5);
    out[2] = static_cast<char>(0x2f);
    out[3] = static_cast<char>(0xfd);
    return out;
}

std::vector<std::byte> to_bytes(const std::vector<char> &v) {
    const auto *p = reinterpret_cast<const std::byte *>(v.data());
    return {p, p + v.size()};
}

std::vector<char> to_chars(const std::vector<std::byte> &v) {
    const auto *p = reinterpret_cast<const char *>(v.data());
    return {p, p + v.size()};
}

std::vector<char> rewrite_index(const std::vector<char> &archive,
                                const std::function<void(solid::Index &)> &change) {
    const auto image = to_bytes(archive);
    auto opened = solid::open_archive_bytes(image);
    if (!opened) {
        return {};
    }
    auto index = opened->index;
    change(index);
    const auto tail = solid::tail(index);
    if (!tail) {
        return {};
    }
    std::vector<std::byte> out(image.begin(),
                               image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
    out.insert(out.end(), tail->begin(), tail->end());
    return to_chars(out);
}

std::vector<char> rewrite_gen(const std::vector<char> &archive,
                              const std::function<void(std::vector<std::byte> &)> &change) {
    const auto image = to_bytes(archive);
    auto opened = solid::open_archive_bytes(image);
    if (!opened || opened->index.generations.size() != 1) {
        return {};
    }
    auto index = opened->index;
    change(index.generations[0].body);
    const auto record = solid::gen_record(index.generations[0].body);
    const auto tail = solid::tail(index);
    if (!tail) {
        return {};
    }
    std::vector<std::byte> out(image.begin(),
                               image.begin() + static_cast<std::ptrdiff_t>(index.trailer_offset));
    std::ranges::copy(record, out.begin() + static_cast<std::ptrdiff_t>(solid::header_bytes));
    out.insert(out.end(), tail->begin(), tail->end());
    return to_chars(out);
}

std::uint8_t gen_revision(const fs::path &archive, std::size_t g = 0) {
    const auto opened = solid::open_archive(archive);
    return opened && g < opened->index.generations.size() &&
                   opened->index.generations[g].body.size() > 16
               ? std::to_integer<std::uint8_t>(opened->index.generations[g].body[16])
               : 0;
}

void read_at_tests(const fs::path &work) {
    const auto dir = work / "read-at";
    const auto data = noise(200'000, 901);
    write_all(dir / "blob.bin", data);
    auto tree = internal::InputTree::open(dir);
    check(tree.has_value(), "read_at: open tree");
    if (!tree) {
        return;
    }
    internal::InputLimits lim;
    auto listed = tree->enumerate(lim, nullptr, {});
    check(listed && listed->size() == 1, "read_at: enumerate 1 file");
    if (!listed || listed->empty()) {
        return;
    }
    auto file = tree->open_file(listed->front(), nullptr);
    check(file.has_value(), "read_at: open file");
    if (!file) {
        return;
    }
    std::vector<std::byte> head(4096);
    const auto h = file->read(head);
    check(h && *h == head.size(), "read_at: sequential head read");
    std::vector<std::byte> tail(4096);
    check(file->read_at(data.size() - 4096, tail).has_value(), "read_at: tail after head read");
    check(std::memcmp(tail.data(), data.data() + data.size() - 4096, 4096) == 0,
          "read_at: tail bytes match");
    std::vector<std::byte> mid(1234);
    check(file->read_at(77'777, mid).has_value(), "read_at: mid read");
    check(std::memcmp(mid.data(), data.data() + 77'777, 1234) == 0, "read_at: mid bytes match");
    check(file->read_at(data.size(), {}).has_value(), "read_at: empty read at EOF ok");
    check_code(file->read_at(data.size() - 10, mid), ErrorCode::invalid_argument,
               "read_at: past EOF refused");
    check_code(file->read_at(data.size() + 1, {}), ErrorCode::invalid_argument,
               "read_at: offset past size refused");
    check(file->confirm_same_metadata().has_value(), "read_at: metadata unchanged");
}

// TreeFiles::append compares what it reads with the CRCs probe_store took (ADR-0022): the probed
// head of a large file, and the whole of a small one. A file rewritten in place after the probe,
// with the same size and modification time (all the open and confirm checks look at), must be
// refused rather than packed under a routing decision made on other bytes. Before SLIM-007 no
// test covered the head check: turning it off left every test passing.
void changed_after_probe_tests(const fs::path &work) {
    const auto dir = work / "changed-after-probe";
    constexpr std::size_t big_size = 300'000;  // more than head + tail: only the head CRC is kept
    constexpr std::size_t small_size = 50'000; // read whole by the probe: its CRC is kept
    write_all(dir / "big.bin", noise(big_size, 911));
    write_all(dir / "small.bin", noise(small_size, 912));
    auto tree = internal::InputTree::open(dir);
    check(tree.has_value(), "changed after probe: open tree");
    if (!tree) {
        return;
    }
    internal::InputLimits lim;
    auto listed = tree->enumerate(lim, nullptr, {});
    check(listed && listed->size() == 2, "changed after probe: enumerate 2 files");
    const auto &rules = kind::builtin_ruleset();
    check(rules.has_value(), "changed after probe: built-in ruleset");
    if (!listed || listed->size() != 2 || !rules) {
        return;
    }
    const std::vector<std::uint32_t> owner(listed->size(), 0);
    solid::TreeFiles source{std::span{&*tree, 1}, *listed, owner};
    // A cache budget of 0 keeps the small file's bytes out of memory, so append reopens it.
    check(source.probe_store(*rules, 1, 0, {}).has_value(), "changed after probe: probe");

    for (std::size_t i = 0; i < listed->size(); ++i) {
        const auto size = (*listed)[i].size;
        const bool big = size == big_size;
        const std::string name = big ? "big (head CRC)" : "small (whole CRC)";
        const auto path = dir / (big ? "big.bin" : "small.bin");
        check(size == big_size || size == small_size, "changed after probe: listed size");

        std::vector<std::byte> joined;
        check(source.append(i, 0, size, std::nullopt, joined).has_value(),
              "changed after probe: " + name + " unchanged reads");

        std::error_code ec;
        const auto when = fs::last_write_time(path, ec);
        check(!ec, "changed after probe: " + name + " read time");
        {
            std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
            f.seekg(100);
            char c = 0;
            f.get(c);
            f.seekp(100);
            f.put(static_cast<char>(c ^ 0x5a));
            check(static_cast<bool>(f), "changed after probe: " + name + " rewrite one byte");
        }
        fs::last_write_time(path, when, ec);
        check(!ec && fs::file_size(path) == size,
              "changed after probe: " + name + " same metadata");

        joined.clear();
        const auto got = source.append(i, 0, size, std::nullopt, joined);
        check_code(got, ErrorCode::io_error, "changed after probe: " + name + " refused");
        check(!got && got.error().message.starts_with("input changed while packing"),
              "changed after probe: " + name + " says the input changed");
    }
}

void routing_and_format_tests(const fs::path &work) {
    const std::string rev5 = "solid/zstd-3/g1-r0/frame-16MiB/dedup/x86";
    const std::string rev6 = rev5 + "/store";
    const std::string rev6_k3 = "solid/zstd-3/g3-r2/frame-16MiB/dedup/x86/store";

    // 1. Mixed tree: compressed (PNG small + PNG large > 128 KiB + duplicate PNG + Zstd),
    //    compressible (text + x86 PE + empty file + empty dir).
    const auto tree = work / "mix";
    const auto png_small = make_png(12'000, 101);
    const auto png_large = make_png(180'000, 102); // > 128 KiB: exercises tail read_at path
    const auto zst_blob = make_zstd_like(40'000, 103);
    write_all(tree / "a_photo.png", png_small);
    write_all(tree / "a_photo_dup.png", png_small); // alias inside store_group
    write_all(tree / "big.png", png_large);
    write_all(tree / "blob.zst", zst_blob);
    write_all(tree / "doc.txt", text("compressible text line ", 400));
    write_all(tree / "app.exe", x86_image(Head::pe_x64, 48'000, 104));
    write_all(tree / "empty.txt", {});
    fs::create_directories(tree / "empty_dir");

    const auto a5 = work / "mix-r5.sarc";
    const auto a6 = work / "mix-r6.sarc";
    const auto a6_j4 = work / "mix-r6-j4.sarc";
    check(pack_tree(tree, a5, pack_options(rev5, 1u)).has_value(), "store: rev 5 pack");
    check(pack_tree(tree, a6, pack_options(rev6, 1u)).has_value(), "store: rev 6 pack");
    check(pack_tree(tree, a6_j4, pack_options(rev6, 4u)).has_value(), "store: rev 6 j4 pack");
    check(read_all(a6) == read_all(a6_j4), "store: rev 6 bytes independent of jobs");
    check(gen_revision(a5) == 5 && gen_revision(a6) == 6,
          "store: GEN revision 5 without /store, 6 with /store");

    const auto opened6 = solid::open_archive(a6);
    check(opened6.has_value(), "store: open rev 6 archive");
    if (opened6) {
        const auto &idx = opened6->index;
        check(solid::recipe_text(idx.generations[0].recipe) == rev6, "store: recipe text");
        // Expect 2 frames: frame 0 compressed (group 0), frame 1 store (group 0xff) after it.
        check(idx.frames.size() == 2 && idx.frames[0].group == 0 &&
                  idx.frames[1].group == solid::store_group &&
                  idx.frames[1].stored == idx.frames[1].raw,
              "store: compressed frame first, uncompressed store_group frame second (stored==raw)");
        // Verify exact routing per file and dedup alias inside store_group.
        std::map<std::string, const solid::Entry *> by_path;
        for (const auto &e : idx.entries) {
            by_path[e.path] = &e;
        }
        check(by_path["a_photo.png"]->group == solid::store_group &&
                  by_path["a_photo_dup.png"]->group == solid::store_group &&
                  by_path["a_photo_dup.png"]->frame == by_path["a_photo.png"]->frame &&
                  by_path["a_photo_dup.png"]->frame_offset == by_path["a_photo.png"]->frame_offset,
              "store: duplicate PNG becomes alias inside store_group");
        check(by_path["big.png"]->group == solid::store_group &&
                  by_path["blob.zst"]->group == solid::store_group,
              "store: large PNG (>128 KiB) and zstd route to store_group");
        check(by_path["doc.txt"]->group == 0 && by_path["app.exe"]->group == 0 &&
                  by_path["empty.txt"]->group == 0,
              "store: text, PE x86, and 0-byte file stay in compressed group 0");
    }
    // Verify smallest (rev 5) puts nothing in store_group.
    const auto opened5 = solid::open_archive(a5);
    check(opened5 && opened5->index.frames.size() == 1 && opened5->index.frames[0].group == 0,
          "store: rev 5 puts all files in compressed group 0");

    // Verify & extract round-trip (single and multi-threaded).
    check(verify_archive(a6).has_value(), "store: verify rev 6");
    VerifyOptions vo;
    vo.jobs = 4;
    check(verify_archive(a6, vo).has_value(), "store: verify rev 6 j4");
    const auto out6 = work / "mix-out";
    check(extract_archive(a6, out6).has_value(), "store: extract rev 6");
    check_same_tree(snapshot(out6), snapshot(tree), "store: rev 6 round-trip exact");

    // 2. k > 1 grouping: stored files must not steal compressed group slots (ADR-0022 D4).
    const auto a6_k3 = work / "mix-k3.sarc";
    check(pack_tree(tree, a6_k3, pack_options(rev6_k3, 2u)).has_value(), "store: k=3 pack");
    const auto opened_k3 = solid::open_archive(a6_k3);
    check(opened_k3.has_value(), "store: open k=3");
    if (opened_k3) {
        const auto &keys = opened_k3->index.generations[0].grouping.keys;
        check(!keys.contains("png") && !keys.contains("zst"),
              "store: k>1 grouping_by_bytes excludes stored extensions");
        check(opened_k3->index.frames.back().group == solid::store_group,
              "store: k>1 store_group sits last");
    }
    const auto out_k3 = work / "mix-k3-out";
    check(extract_archive(a6_k3, out_k3).has_value(), "store: extract k=3");
    check_same_tree(snapshot(out_k3), snapshot(tree), "store: k=3 round-trip");

    // 3. 100%-stored archive (0 compressed frames, only store_group frames).
    const auto only_store = work / "only-store";
    write_all(only_store / "p1.png", png_small);
    write_all(only_store / "p2.zst", zst_blob);
    const auto a_only = work / "only-store.sarc";
    check(pack_tree(only_store, a_only, pack_options(rev6, std::nullopt)).has_value(),
          "store: all-store archive packs with auto jobs");
    const auto opened_only = solid::open_archive(a_only);
    check(opened_only && opened_only->index.frames.size() == 1 &&
              opened_only->index.frames[0].group == solid::store_group &&
              opened_only->index.frames[0].stored == opened_only->index.frames[0].raw,
          "store: all-store archive has 0 compressed frames and 1 store frame");
    const auto out_only = work / "only-store-out";
    check(verify_archive(a_only).has_value() && extract_archive(a_only, out_only).has_value(),
          "store: all-store verify & extract");
    check_same_tree(snapshot(out_only), snapshot(only_store), "store: all-store round-trip");

    // 4. Split large stored file (> 16 MiB frame limit) + its dedup alias.
    constexpr std::size_t split_size = (16u << 20) + 12'345;
    const auto big_store_dir = work / "big-store";
    const auto big_png = make_png(split_size - 33, 201);
    write_all(big_store_dir / "huge.png", big_png);
    write_all(big_store_dir / "huge_copy.png", big_png);
    write_all(big_store_dir / "note.txt", text("small note ", 20));
    const auto a_split = work / "big-store.sarc";
    const auto p_split = pack_tree(big_store_dir, a_split, pack_options(rev6, 2u));
    check(p_split && p_split->split_files == 2, "store: split large stored file + alias");
    const auto opened_split = solid::open_archive(a_split);
    check(opened_split && opened_split->index.frames.size() == 3 &&
              opened_split->index.frames[0].group == 0 &&
              opened_split->index.frames[1].group == solid::store_group &&
              opened_split->index.frames[1].stored == (16u << 20) &&
              opened_split->index.frames[2].group == solid::store_group &&
              opened_split->index.frames[2].stored == 12'345,
          "store: split stored file uses frame_limit stride with stored==raw");
    const auto out_split = work / "big-store-out";
    check(verify_archive(a_split).has_value() && extract_archive(a_split, out_split).has_value(),
          "store: split stored verify & extract");
    check_same_tree(snapshot(out_split), snapshot(big_store_dir), "store: split stored round-trip");

    // 5. Append (rev 6 inherits from_last), splice (rev 4 + rev 5 + rev 6), split, consolidate.
    const auto g0_dir = work / "g0";
    write_all(g0_dir / "g0/plain.txt", text("gen0 ", 100));
    const auto g1_dir = work / "g1";
    write_all(g1_dir / "g1/pic.png", png_small);
    write_all(g1_dir / "g1/readme.txt", text("gen1 ", 100));
    const auto g2_dir = work / "g2";
    write_all(g2_dir / "g2/more.zst", zst_blob);

    const auto a_g0 = work / "gen0.sarc";
    const auto a_g01 = work / "gen01.sarc";
    const auto a_g012 = work / "gen012.sarc";
    check(pack_tree(g0_dir, a_g0, pack_options("solid/zstd-3/g1-r0/frame-16MiB/dedup", 1u))
              .has_value(),
          "store: gen0 rev 4");
    check(append_tree(a_g0, g1_dir, a_g01, pack_options(rev6, 1u)).has_value(),
          "store: append gen1 rev 6");
    check(append_tree(a_g01, g2_dir, a_g012, pack_options("", 1u)).has_value(),
          "store: append gen2 inherits rev 6 from_last");
    check(gen_revision(a_g012, 0) == 4 && gen_revision(a_g012, 1) == 6 &&
              gen_revision(a_g012, 2) == 6,
          "store: multi-gen revisions 4, 6, 6");
    const auto out_g = work / "gen012-out";
    check(verify_archive(a_g012).has_value() && extract_archive(a_g012, out_g).has_value(),
          "store: multi-gen verify & extract");

    // Splice rev 5 archive + rev 6 archive, then split out rev 6 gen.
    const auto sp_src = work / "sp-src";
    write_all(sp_src / "sp/bin.exe", x86_image(Head::pe_x64, 16'000, 301));
    const auto a_sp5 = work / "sp5.sarc";
    const auto a_spliced = work / "spliced-r5-r6.sarc";
    const auto a_splitout = work / "splitout-r6.sarc";
    check(pack_tree(sp_src, a_sp5, pack_options(rev5, 1u)).has_value(), "store: pack rev 5");
    const std::array<fs::path, 2> to_splice{a_sp5, a_g012};
    check(splice_archives(to_splice, a_spliced, SpliceOptions{}).has_value(),
          "store: splice rev 5 + (4,6,6)");
    const std::array<std::uint32_t, 1> pick_gen{2};
    check(split_archive(a_spliced, pick_gen, a_splitout, SplitOptions{}).has_value(),
          "store: split out rev 6 generation");
    check(gen_revision(a_splitout, 0) == 6 && verify_archive(a_splitout).has_value(),
          "store: split-out rev 6 verifies");
    const auto a_cons = work / "consolidated-r6.sarc";
    check(consolidate_archive(a_spliced, a_cons, pack_options(rev6, 2u)).has_value() &&
              verify_archive(a_cons).has_value(),
          "store: consolidate mixed revisions into rev 6");

    // 6. Malformed & refusal checks on rev 6 archives.
    const auto raw6 = read_all(a6);
    // 6a. store frame with stored != raw
    {
        const auto bad = rewrite_index(raw6, [](solid::Index &m) { m.frames[1].raw -= 1; });
        check_code(solid::open_archive_bytes(to_bytes(bad)), ErrorCode::malformed_archive,
                   "store: store_group frame with stored != raw refused");
    }
    // 6b. 0-byte file claiming store_group
    {
        const auto bad = rewrite_index(raw6, [](solid::Index &m) {
            for (auto &e : m.entries) {
                if (e.path == "empty.txt") {
                    e.frame = 1;
                    e.frame_offset = 0;
                    break;
                }
            }
        });
        check_code(solid::open_archive_bytes(to_bytes(bad)), ErrorCode::malformed_archive,
                   "store: 0-byte entry in store_group refused");
    }
    // 6c. rev 5 archive claiming store_group = 0xff on a frame
    {
        const auto raw5 = read_all(a5);
        const auto bad = rewrite_index(raw5, [](solid::Index &m) {
            m.frames[0].group = solid::store_group;
            m.frames[0].stored = m.frames[0].raw;
        });
        check_code(solid::open_archive_bytes(to_bytes(bad)), ErrorCode::malformed_archive,
                   "store: store_group in rev 5 archive refused");
    }
    // 6d. rev 6 GEN record with non-store seed (< recipe_count_r5)
    {
        const auto bad = rewrite_gen(raw6, [](std::vector<std::byte> &b) {
            std::uint32_t v = 0;
            for (std::size_t i = 0; i < 4; ++i) {
                v |= std::to_integer<std::uint32_t>(b[20 + i]) << (8 * i);
            }
            v -= solid::recipe_count_r5;
            for (std::size_t i = 0; i < 4; ++i) {
                b[20 + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
            }
        });
        check_code(solid::open_archive_bytes(to_bytes(bad)), ErrorCode::malformed_archive,
                   "store: rev 6 GEN record with rev 5 seed refused");
    }
    // 6e. rev 6 GEN record with seed >= recipe_count
    {
        const auto bad = rewrite_gen(raw6, [](std::vector<std::byte> &b) {
            std::uint32_t v = solid::recipe_count;
            for (std::size_t i = 0; i < 4; ++i) {
                b[20 + i] = static_cast<std::byte>((v >> (8 * i)) & 0xff);
            }
        });
        check_code(solid::open_archive_bytes(to_bytes(bad)), ErrorCode::malformed_archive,
                   "store: rev 6 GEN record past recipe_count refused");
    }
    // 6f. rev 7 unsupported
    {
        const auto bad = rewrite_gen(raw6, [](std::vector<std::byte> &b) { b[16] = std::byte{7}; });
        check_code(solid::open_archive_bytes(to_bytes(bad)), ErrorCode::unsupported_feature,
                   "store: rev 7 refused as unsupported_feature");
    }
    // 6g. Corrupted byte inside store frame -> integrity_error on verify
    {
        auto bad = raw6;
        const auto foff = opened6->index.frames[1].offset;
        bad[static_cast<std::size_t>(foff + 20)] ^= 0x55;
        const auto bad_p = work / "corrupt-store.sarc";
        write_all(bad_p, bad);
        check_code(verify_archive(bad_p), ErrorCode::integrity_error,
                   "store: corrupted store frame byte fails verify with integrity_error");
    }
    // 6h. Crafted rev 6 archive placing x86 PE bytes into a store frame: decode must NOT run
    //     x86_filter_decode on store frames (ADR-0022 D4).
    {
        const auto pe_dir = work / "pe-only";
        const auto pe_bytes = x86_image(Head::pe_x64, 16'384, 401);
        write_all(pe_dir / "x.exe", pe_bytes);
        const auto p_tmp = work / "pe-tmp.sarc";
        check(pack_tree(pe_dir, p_tmp, pack_options(rev6, 1u)).has_value(), "store: pack pe tmp");
        const auto open_pe = solid::open_archive(p_tmp);
        check(open_pe && open_pe->index.frames.size() == 1, "store: pe tmp 1 frame");
        if (open_pe) {
            // Rebuild archive bytes manually placing raw pe_bytes into a store_group frame.
            auto idx = open_pe->index;
            idx.frames[0].group = solid::store_group;
            idx.frames[0].stored = pe_bytes.size();
            idx.frames[0].raw = pe_bytes.size();
            idx.entries[0].group = solid::store_group;
            idx.trailer_offset = idx.frames[0].offset + pe_bytes.size();
            const auto tail = solid::tail(idx);
            check(tail.has_value(), "store: craft x86-in-store tail");
            if (tail) {
                std::vector<std::byte> crafted;
                const auto hdr = solid::header(idx.trailer_level);
                crafted.insert(crafted.end(), hdr.begin(), hdr.end());
                const auto grecord = solid::gen_record(idx.generations[0].body);
                crafted.insert(crafted.end(), grecord.begin(), grecord.end());
                const auto raw_pe = to_bytes(pe_bytes);
                crafted.insert(crafted.end(), raw_pe.begin(), raw_pe.end());
                crafted.insert(crafted.end(), tail->begin(), tail->end());
                const auto crafted_p = work / "crafted-x86-in-store.sarc";
                write_all(crafted_p, to_chars(crafted));
                const auto crafted_out = work / "crafted-x86-out";
                check(verify_archive(crafted_p).has_value() &&
                          extract_archive(crafted_p, crafted_out).has_value(),
                      "store: x86 bytes in store_group decode verbatim without x86_filter_decode");
                check_same_tree(snapshot(crafted_out), snapshot(pe_dir),
                                "store: x86-in-store exact bytes");
            }
        }
    }
}

void all_alias_store_frame_tests(const fs::path &work) {
    // REV-1227 H1: two identical stored files where the alias opens a new store_group frame
    // containing zero non-alias members (raw == 0). The frame must emit 1 zero byte (stored ==
    // raw == 1) rather than 0 bytes across pack, append, consolidate, and remove.
    const std::string rev6 = "solid/zstd-3/g1-r0/frame-16MiB/dedup/x86/store";
    const auto dup_blob = make_zstd_like(9U << 20, 701); // 9 MiB * 2 > 16 MiB frame limit

    const auto src = work / "alias-store-src";
    write_all(src / "a.zst", dup_blob);
    write_all(src / "b.zst", dup_blob);
    write_all(src / "drop.txt", text("extra compressible file ", 100));

    // 1. compress (pack_tree)
    const auto packed = work / "alias-store-pack.sarc";
    check(pack_tree(src, packed, pack_options(rev6, 2u)).has_value(),
          "alias-store: pack_tree succeeds");
    const auto packed_out = work / "alias-store-pack-out";
    check(verify_archive(packed).has_value() && extract_archive(packed, packed_out).has_value(),
          "alias-store: pack_tree verify + extract");
    check_same_tree(snapshot(packed_out), snapshot(src), "alias-store: pack_tree exact bytes");

    // 2. remove (rebuilds gen 0 leaving only the two identical 9 MiB stored files)
    const auto removed = work / "alias-store-removed.sarc";
    const std::vector<std::string> drop_paths{"drop.txt"};
    check(remove_from_archive(packed, drop_paths, removed).has_value(),
          "alias-store: remove_from_archive succeeds");
    const auto removed_out = work / "alias-store-removed-out";
    check(verify_archive(removed).has_value() && extract_archive(removed, removed_out).has_value(),
          "alias-store: remove verify + extract");
    const auto expected_two = [&] {
        auto snap = snapshot(src);
        snap.erase("drop.txt");
        return snap;
    }();
    check_same_tree(snapshot(removed_out), expected_two, "alias-store: remove exact bytes");

    // 3. append (appends a directory with two identical 9 MiB stored files onto an existing
    // archive)
    const auto base_dir = work / "alias-store-base";
    write_all(base_dir / "seed.txt", text("base ", 20));
    const auto base_arc = work / "alias-store-base.sarc";
    check(pack_tree(base_dir, base_arc, pack_options(rev6, 1u)).has_value(),
          "alias-store: base pack");
    const auto add_dir = work / "alias-store-add";
    write_all(add_dir / "x.zst", dup_blob);
    write_all(add_dir / "y.zst", dup_blob);
    const auto appended = work / "alias-store-appended.sarc";
    check(append_tree(base_arc, add_dir, appended, pack_options(rev6, 2u)).has_value(),
          "alias-store: append_tree succeeds");
    const auto appended_out = work / "alias-store-appended-out";
    check(verify_archive(appended).has_value() &&
              extract_archive(appended, appended_out).has_value(),
          "alias-store: append verify + extract");

    // 4. consolidate (repacks all generations into one rev6 generation with the same layout)
    const auto consolidated = work / "alias-store-consolidated.sarc";
    check(consolidate_archive(appended, consolidated, pack_options(rev6, 2u)).has_value(),
          "alias-store: consolidate_archive succeeds");
    const auto consolidated_out = work / "alias-store-consolidated-out";
    check(verify_archive(consolidated).has_value() &&
              extract_archive(consolidated, consolidated_out).has_value(),
          "alias-store: consolidate verify + extract");
    check_same_tree(snapshot(consolidated_out), snapshot(appended_out),
                    "alias-store: consolidate exact bytes");

    // 5. Default medium tier (32 MiB frame) with two identical 18 MiB stored files.
    const auto medium = find_tier("medium");
    check(medium.has_value(), "alias-store: medium tier exists");
    if (medium) {
        const auto med_src = work / "alias-store-medium-src";
        const auto med_blob = make_zstd_like(18U << 20, 702);
        write_all(med_src / "first.zst", med_blob);
        write_all(med_src / "second.zst", med_blob);
        const auto med_arc = work / "alias-store-medium.sarc";
        check(
            pack_tree(med_src, med_arc, pack_options(std::string{medium->recipe}, 2u)).has_value(),
            "alias-store: default medium tier succeeds");
        const auto med_out = work / "alias-store-medium-out";
        check(verify_archive(med_arc).has_value() && extract_archive(med_arc, med_out).has_value(),
              "alias-store: medium verify + extract");
        check_same_tree(snapshot(med_out), snapshot(med_src), "alias-store: medium exact bytes");
    }
}

void directory_cache_owner_tests(const fs::path &work) {
    // REV-1227 H2 defense-in-depth: reusing one DirectoryCache across two different InputTrees
    // with matching relative subdirectory names must reset the cache instead of opening from the
    // wrong tree.
    const auto dir_a = work / "cache-owner-a";
    const auto dir_b = work / "cache-owner-b";
    write_all(dir_a / "sub" / "a.txt", text("tree A ", 4));
    write_all(dir_b / "sub" / "b.txt", text("tree B ", 4));
    auto tree_a = internal::InputTree::open(dir_a);
    auto tree_b = internal::InputTree::open(dir_b);
    check(tree_a.has_value() && tree_b.has_value(), "cache-owner: open both trees");
    if (!tree_a || !tree_b) {
        return;
    }
    internal::InputLimits lim;
    auto list_a = tree_a->enumerate(lim, nullptr, {});
    auto list_b = tree_b->enumerate(lim, nullptr, {});
    const auto first_file =
        [](const std::vector<internal::InputEntry> &entries) -> const internal::InputEntry * {
        for (const auto &e : entries) {
            if (!e.directory) {
                return &e;
            }
        }
        return nullptr;
    };
    const auto *ea = list_a ? first_file(*list_a) : nullptr;
    const auto *eb = list_b ? first_file(*list_b) : nullptr;
    check(ea != nullptr && eb != nullptr, "cache-owner: enumerate both trees");
    if (ea == nullptr || eb == nullptr) {
        return;
    }
    internal::DirectoryCache shared_cache;
    auto fa = tree_a->open_file(*ea, &shared_cache);
    auto fb = tree_b->open_file(*eb, &shared_cache);
    check(fa.has_value(), "cache-owner: open from tree A");
    check(fb.has_value(), "cache-owner: open from tree B with reused cache");
}
#endif
} // namespace

void store_tests([[maybe_unused]] const fs::path &work) {
#if defined(_WIN32) || defined(__linux__)
    read_at_tests(work);
    changed_after_probe_tests(work);
    routing_and_format_tests(work);
    all_alias_store_frame_tests(work);
    directory_cache_owner_tests(work);
#endif
}
} // namespace solid_test
