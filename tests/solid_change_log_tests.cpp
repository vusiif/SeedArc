// SPDX-License-Identifier: GPL-3.0-or-later
// ADR-0037: change log for plain format version 2 archives (item type 4 in SARCAUX2).
// Covers ADR-0037 section 9 items 1 to 9: round-trip removals/replacements/dropped generations,
// empty archive retention, fingerprint invariance & strip byte identity, all count/size caps
// (100 names / 16 KiB, 256 entries / 256 KiB, 4 MiB archive-wide, drop-on-overflow), per-field
// malformed/corrupt/history rejections, decompressed aux inspection for leak-free strip/split/
// splice/consolidate, encrypted ciphertext confidentiality, append_in_place + undo_append, and
// recovery/volumes/salvage with damaged change logs.

#include "codec/solid.hpp"
#include "seedarc/crc32c.hpp"
#include "seedarc/solid_archive.hpp"
#include "solid/container.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/remove.hpp"
#include "solid_test_support.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace seedarc::experimental;
using seedarc::ErrorCode;
using solid_test::check;
using solid_test::check_code;
using solid_test::check_same_tree;
using solid_test::read_all;
using solid_test::snapshot;
using solid_test::text;
using solid_test::u8path;
using solid_test::write_all;

using Bytes = std::vector<std::byte>;

constexpr std::string_view fast_recipe = "solid/zstd-1/g1-r0/frame-16MiB/dedup";
constexpr std::int64_t t1 = 1'767'323'045'000'000'000LL;
constexpr std::int64_t t2 = 1'767'323'100'000'000'000LL;
constexpr std::int64_t t3 = 1'767'323'200'000'000'000LL;
constexpr std::int64_t t4 = 1'767'323'300'000'000'000LL;

PackOptions v2_pack(std::optional<bool> front_tables = std::nullopt,
                    std::optional<std::int64_t> added_time = std::nullopt, std::string note = {}) {
    PackOptions o;
    o.recipe = std::string{fast_recipe};
    o.format = 2;
    o.jobs = 1;
    o.front_tables = front_tables;
    o.added_time = added_time;
    o.note = std::move(note);
    return o;
}

Bytes bytes_of(const fs::path &path) {
    const auto chars = read_all(path);
    Bytes out(chars.size());
    std::ranges::transform(chars, out.begin(), [](char c) { return static_cast<std::byte>(c); });
    return out;
}

void write_bytes(const fs::path &path, std::span<const std::byte> data) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()),
              static_cast<std::streamsize>(data.size()));
}

bool contains_ascii(std::span<const std::byte> hay, std::string_view needle) {
    if (needle.empty() || hay.size() < needle.size()) {
        return false;
    }
    const std::string_view sv{reinterpret_cast<const char *>(hay.data()), hay.size()};
    return sv.find(needle) != std::string_view::npos;
}

// Reads and decompresses EVERY SARCAUX2 record of an archive (plain or encrypted) and checks
// whether `needle` appears anywhere inside any decompressed additional record.
bool aux_records_contain(const fs::path &archive, std::string_view needle,
                         const std::optional<std::string> &password = std::nullopt) {
    auto opened = solid::open_with_password(archive, password);
    if (!opened) {
        check(false, "aux_records_contain: failed to open archive: " + opened.error().message);
        return true;
    }
    const auto read = solid::reader_of(opened->file);
    for (const auto &a : opened->file.index.additions) {
        const auto raw_aux = solid::additional_record(read, a);
        if (!raw_aux) {
            check(false, "aux_records_contain: failed to read additional record");
            return true;
        }
        if (contains_ascii(*raw_aux, needle)) {
            return true;
        }
    }
    return false;
}

// Rebuilds a v2 archive image replacing the last addition's item type 4 payload with
// `item4_payload` (re-compressing SARCAUX2 and updating SARCEND2 with valid CRCs so tests hit item
// 4 parsing).
Bytes splice_raw_item4(const Bytes &image, std::span<const std::byte> item4_payload,
                       bool set_history_footer = false) {
    auto opened = solid::open_archive_bytes(image);
    if (!opened) {
        return {};
    }
    const auto &m = opened->index;
    const auto &last = m.additions.back();
    const auto read = solid::reader_of(*opened);
    const auto raw_aux = solid::additional_record(read, last);
    if (!raw_aux) {
        return {};
    }

    // Parse raw_aux up to the item count, keep all items < 4, and append item 4 with raw payload.
    solid::Reader r{*raw_aux, 0};
    (void)r.get(4); // number
    const auto flags = *r.get(4);
    (void)r.get(8); // start
    (void)r.get(4); // index_bytes
    r.at += 32;     // fingerprint
    const auto frames = *r.get(4);
    if (flags != 0) {
        r.at += static_cast<std::size_t>(frames) * 4;
    }
    r.at += (m.additions.size() - 1) * 24;
    const auto items_pos = r.at;
    const auto item_count = *r.get(2);

    Bytes kept_items;
    std::uint16_t kept_count = 0;
    for (std::uint64_t i = 0; i < item_count; ++i) {
        const auto type = *r.get(2);
        const auto len = *r.get(4);
        const auto data = std::span{*raw_aux}.subspan(r.at, static_cast<std::size_t>(len));
        r.at += static_cast<std::size_t>(len);
        if (type < 4) {
            solid::put(kept_items, type, 2);
            solid::put(kept_items, len, 4);
            kept_items.insert(kept_items.end(), data.begin(), data.end());
            ++kept_count;
        }
    }

    Bytes new_raw_aux(raw_aux->begin(), raw_aux->begin() + static_cast<std::ptrdiff_t>(items_pos));
    solid::put(new_raw_aux, static_cast<std::uint64_t>(kept_count) + 1, 2);
    new_raw_aux.insert(new_raw_aux.end(), kept_items.begin(), kept_items.end());
    solid::put(new_raw_aux, 4, 2);
    solid::put(new_raw_aux, item4_payload.size(), 4);
    new_raw_aux.insert(new_raw_aux.end(), item4_payload.begin(), item4_payload.end());

    const auto packed = codec::compress_solid(new_raw_aux, 3);
    if (!packed) {
        return {};
    }
    Bytes aux_rec;
    constexpr std::array<char, 8> aux_tag{'S', 'A', 'R', 'C', 'A', 'U', 'X', '2'};
    const auto tag_bytes = std::as_bytes(std::span{aux_tag});
    aux_rec.insert(aux_rec.end(), tag_bytes.begin(), tag_bytes.end());
    solid::put(aux_rec, last.aux_offset, 8);
    solid::put(aux_rec, new_raw_aux.size(), 4);
    solid::put(aux_rec, packed->size(), 4);
    aux_rec.insert(aux_rec.end(), packed->begin(), packed->end());
    solid::put(aux_rec, crc32c(aux_rec), 4);

    Bytes out(image.begin(), image.begin() + static_cast<std::ptrdiff_t>(last.aux_offset));
    out.insert(out.end(), aux_rec.begin(), aux_rec.end());

    const std::uint64_t footer_at = out.size();
    Bytes footer;
    solid::put(footer, footer_at, 8);
    solid::put(footer, last.aux_offset, 8);
    solid::put(footer, aux_rec.size(), 4);
    solid::put(footer, 1, 4); // flag_experimental
    const std::uint64_t features = (m.history || set_history_footer) ? (std::uint64_t{1} << 1) : 0;
    solid::put(footer, features, 8);
    solid::put(footer, crc32c(footer), 4);
    constexpr std::array<char, 8> end_tag{'S', 'A', 'R', 'C', 'E', 'N', 'D', '2'};
    const auto end_bytes = std::as_bytes(std::span{end_tag});
    footer.insert(footer.end(), end_bytes.begin(), end_bytes.end());
    out.insert(out.end(), footer.begin(), footer.end());
    return out;
}

struct RawTarget {
    std::uint8_t kind = 0;
    std::uint32_t files = 0;
    std::string path;
};

Bytes make_valid_item4(std::uint32_t removed_here = 1, std::uint32_t omitted = 0,
                       std::uint8_t kind = 1, std::uint8_t flags = 1, std::int64_t time = t1,
                       std::uint32_t files = 1, std::uint32_t empty_dirs = 0,
                       std::vector<RawTarget> targets = {{0, 1, "secret.txt"}}) {
    Bytes b;
    solid::put(b, removed_here, 4);
    solid::put(b, omitted, 4);
    solid::put(b, 1, 2);
    solid::put(b, kind, 1);
    solid::put(b, flags, 1);
    solid::put(b, static_cast<std::uint64_t>(time), 8);
    solid::put(b, files, 4);
    solid::put(b, empty_dirs, 4);
    solid::put(b, targets.size(), 2);
    for (const auto &[tk, tf, tp] : targets) {
        solid::put(b, tk, 1);
        solid::put(b, tf, 4);
        solid::put(b, tp.size(), 2);
        const auto sp = std::as_bytes(std::span{tp});
        b.insert(b.end(), sp.begin(), sp.end());
    }
    return b;
}

// ---- Test 1: Basic removals, folders, overlap dedup, replacement, no-log, fingerprints, strip ---
void basic_and_fingerprint_tests(const fs::path &work) {
    const auto src = work / "basic-src";
    write_all(src / "keep.txt", text("keep ", 20));
    write_all(src / "drop.txt", text("drop ", 20));
    write_all(src / "dir" / "one.txt", text("one ", 20));
    write_all(src / "dir" / "sub" / "two.txt", text("two ", 20));
    fs::create_directories(src / "dir" / "empty_in_dir");
    fs::create_directories(src / "hollow");

    const auto a0 = work / "a0.sarc";
    check(pack_tree(src, a0, v2_pack(true, t1, "initial note")).has_value(), "basic: pack");

    // Remove a file + overlapping folder selection ("dir" and "dir/one.txt" and "dir/") + empty
    // dir.
    RemoveOptions log_opts;
    log_opts.change_log = ChangeLogRecord{ChangeLogKind::removed, t2};
    const std::vector<std::string> sel1{"drop.txt", "dir/one.txt", "dir/", "dir", "hollow"};
    const auto a1_logged = work / "a1-logged.sarc";
    const auto r1 = remove_from_archive(a0, sel1, a1_logged, log_opts);
    check(r1.has_value() && !r1->change_log_dropped && r1->change_log_omitted == 0,
          "basic: remove --log succeeds");
    check(verify_archive(a1_logged).has_value(), "basic: verify logged archive");

    // Same removal WITHOUT --log.
    const auto a1_plain = work / "a1-plain.sarc";
    check(remove_from_archive(a0, sel1, a1_plain, RemoveOptions{}).has_value(),
          "basic: remove without --log succeeds");

    const auto d_logged = describe_archive(a1_logged);
    const auto d_plain = describe_archive(a1_plain);
    check(d_logged && d_plain, "basic: describe both");
    if (d_logged && d_plain) {
        // ADR-0037 §9.3: content fingerprint matches the non-logged removal!
        check(d_logged->generations[0].content_fingerprint ==
                  d_plain->generations[0].content_fingerprint,
              "basic: content fingerprint unchanged by change log");
        check(d_plain->generations[0].removed_files_from_here == 0 &&
                  d_plain->generations[0].omitted_change_log_entries == 0 &&
                  d_plain->generations[0].change_log.empty(),
              "basic: non-logged removal writes no change log");

        const auto &g0 = d_logged->generations[0];
        check(g0.removed_files_from_here == 3, "basic: 3 files removed from gen 0");
        check(g0.omitted_change_log_entries == 0 && g0.change_log.size() == 1,
              "basic: 1 change log entry");
        const auto &e = g0.change_log[0];
        check(e.kind == ChangeLogKind::removed && e.time == t2 && e.file_count == 3 &&
                  e.empty_dir_count == 2 && e.targets.size() == 3,
              "basic: entry header and target count");
        // Strictly byte-sorted outermost targets: "dir" (2 files), "drop.txt" (1 file), "hollow" (0
        // files).
        check(e.targets[0] == ChangeLogTarget{ChangeLogTargetKind::directory, 2, "dir"} &&
                  e.targets[1] == ChangeLogTarget{ChangeLogTargetKind::file, 1, "drop.txt"} &&
                  e.targets[2] == ChangeLogTarget{ChangeLogTargetKind::directory, 0, "hollow"},
              "basic: outermost deduplicated targets with directory file counts");
    }

    // ADR-0037 §9.3: strip after logged vs plain removal is byte-for-byte identical!
    const auto s_logged = work / "s-logged.sarc";
    const auto s_plain = work / "s-plain.sarc";
    check(strip_archive(a1_logged, s_logged, StripOptions{}).has_value() &&
              strip_archive(a1_plain, s_plain, StripOptions{}).has_value(),
          "basic: strip both");
    check(bytes_of(s_logged) == bytes_of(s_plain), "basic: strip produces byte-identical archives");

    // Replacement kind (ChangeLogKind::replaced) without time, followed by append.
    RemoveOptions rep_opts;
    rep_opts.change_log = ChangeLogRecord{ChangeLogKind::replaced, std::nullopt};
    const auto a2 = work / "a2-replaced.sarc";
    const std::vector<std::string> sel2{"keep.txt"};
    check(remove_from_archive(a1_logged, sel2, a2, rep_opts).has_value(),
          "basic: replaced removal leaving empty archive");
    const auto d2 = describe_archive(a2);
    check(d2 && d2->files == 0 && d2->empty_directories == 0 && d2->generations.size() == 1,
          "basic: empty archive after removing all files");
    if (d2) {
        const auto &g0 = d2->generations[0];
        check(g0.removed_files_from_here == 4 && g0.change_log.size() == 2,
              "basic: empty archive retains both entries and updated count");
        check(g0.change_log[1].kind == ChangeLogKind::replaced && !g0.change_log[1].time &&
                  g0.change_log[1].file_count == 1 && g0.change_log[1].targets.size() == 1 &&
                  g0.change_log[1].targets[0].path == "keep.txt",
              "basic: replaced entry without time recorded accurately");
    }
    check(verify_archive(a2).has_value(), "basic: verify empty archive with change log");

    // Format version 1 refuses remove --log and strip --only-log.
    PackOptions v1_opts;
    v1_opts.recipe = std::string{fast_recipe};
    v1_opts.format = 1;
    v1_opts.jobs = 1;
    const auto v1_arc = work / "v1.sarc";
    check(pack_tree(src, v1_arc, v1_opts).has_value(), "basic: pack v1");
    check_code(remove_from_archive(v1_arc, std::vector<std::string>{"drop.txt"},
                                   work / "v1-out.sarc", log_opts),
               ErrorCode::unsupported_feature, "basic: v1 refuses remove --log");
    const auto v1_chk =
        check_remove(v1_arc, std::vector<std::string>{"drop.txt"}, work / "v1-out.sarc", log_opts);
    check(!v1_chk.ok() && v1_chk.issues.back().code == ErrorCode::unsupported_feature,
          "basic: check_remove refuses v1 --log");
    StripOptions only_log;
    only_log.only_change_log = true;
    check_code(strip_archive(v1_arc, work / "v1-strip.sarc", only_log),
               ErrorCode::unsupported_feature, "basic: v1 refuses strip --only-log");
    const auto v1_schk = check_strip(v1_arc, work / "v1-strip.sarc", only_log);
    check(!v1_schk.ok() && v1_schk.issues.front().code == ErrorCode::unsupported_feature,
          "basic: check_strip refuses v1 --only-log");
}

// ---- Test 2: Multi-generation drops (first, middle, last), all-dropped empty archive, no-log ----
void multi_generation_drop_tests(const fs::path &work) {
    // Build a 3-generation archive: g0={g0a, g0b}, g1={g1a, g1b}, g2={g2a, g2b}.
    const auto d0 = work / "mg0", d1 = work / "mg1", d2 = work / "mg2";
    write_all(d0 / "g0a.txt", text("0a ", 10));
    write_all(d0 / "g0b.txt", text("0b ", 10));
    write_all(d1 / "g1a.txt", text("1a ", 10));
    write_all(d1 / "g1b.txt", text("1b ", 10));
    write_all(d2 / "g2a.txt", text("2a ", 10));
    write_all(d2 / "g2b.txt", text("2b ", 10));

    const auto a0 = work / "mg-a0.sarc";
    const auto a0_rm = work / "mg-a0-rm.sarc";
    const auto a1 = work / "mg-a1.sarc";
    const auto a1_rm = work / "mg-a1-rm.sarc";
    const auto a2 = work / "mg-a2.sarc";
    const auto a2_rm = work / "mg-a2-rm.sarc";

    check(pack_tree(d0, a0, v2_pack(false, t1, "note0")).has_value(), "mg: pack g0");
    // Remove g0a -> entry E0 sits on gen 0.
    RemoveOptions log1;
    log1.change_log = ChangeLogRecord{ChangeLogKind::removed, t1};
    check(remove_from_archive(a0, std::vector<std::string>{"g0a.txt"}, a0_rm, log1).has_value(),
          "mg: remove g0a");

    // Append g1, then remove g1a -> entry E1 sits on gen 1 (last surviving).
    check(append_tree(a0_rm, d1, a1, v2_pack(false, t2, "note1")).has_value(), "mg: append g1");
    RemoveOptions log2;
    log2.change_log = ChangeLogRecord{ChangeLogKind::removed, t2};
    check(remove_from_archive(a1, std::vector<std::string>{"g1a.txt"}, a1_rm, log2).has_value(),
          "mg: remove g1a");

    // Append g2, then remove g2a -> entry E2 sits on gen 2 (last surviving).
    check(append_tree(a1_rm, d2, a2, v2_pack(false, t3, "note2")).has_value(), "mg: append g2");
    RemoveOptions log3;
    log3.change_log = ChangeLogRecord{ChangeLogKind::removed, t3};
    check(remove_from_archive(a2, std::vector<std::string>{"g2a.txt"}, a2_rm, log3).has_value(),
          "mg: remove g2a");

    // Verify initial state: gen 0 has E0(g0a), gen 1 has E1(g1a), gen 2 has E2(g2a).
    const auto init = describe_archive(a2_rm);
    check(init && init->generations.size() == 3 && init->generations[0].change_log.size() == 1 &&
              init->generations[1].change_log.size() == 1 &&
              init->generations[2].change_log.size() == 1,
          "mg: each generation holds its own log entry");

    // Case A: Drop FIRST generation (remove g0b.txt) -> E0 merges BEFORE E1 in new gen 0 (old g1);
    // new entry E3 sits in new gen 1 (old g2).
    RemoveOptions log4;
    log4.change_log = ChangeLogRecord{ChangeLogKind::removed, t4};
    const auto drop_first = work / "mg-drop-first.sarc";
    check(remove_from_archive(a2_rm, std::vector<std::string>{"g0b.txt"}, drop_first, log4)
              .has_value(),
          "mg: drop first gen");
    if (const auto d = describe_archive(drop_first)) {
        check(d->generations.size() == 2, "mg drop first: 2 gens left");
        check(d->generations[0].removed_files_from_here == 1 &&
                  d->generations[0].change_log.size() == 2 &&
                  d->generations[0].change_log[0].targets[0].path == "g0a.txt" &&
                  d->generations[0].change_log[1].targets[0].path == "g1a.txt",
              "mg drop first: E0 prepended before E1 in chronological order");
        check(d->generations[1].removed_files_from_here == 1 &&
                  d->generations[1].change_log.size() == 2 &&
                  d->generations[1].change_log[0].targets[0].path == "g2a.txt" &&
                  d->generations[1].change_log[1].targets[0].path == "g0b.txt",
              "mg drop first: new entry E3 appended to last surviving gen");
    }

    // Case B: Drop MIDDLE generation (remove g1b.txt) -> E1 merges AFTER E0 in new gen 0 (old g0);
    // new entry E3 sits in new gen 1 (old g2).
    const auto drop_mid = work / "mg-drop-mid.sarc";
    check(
        remove_from_archive(a2_rm, std::vector<std::string>{"g1b.txt"}, drop_mid, log4).has_value(),
        "mg: drop middle gen");
    if (const auto d = describe_archive(drop_mid)) {
        check(d->generations.size() == 2, "mg drop mid: 2 gens left");
        check(d->generations[0].removed_files_from_here == 1 &&
                  d->generations[0].change_log.size() == 2 &&
                  d->generations[0].change_log[0].targets[0].path == "g0a.txt" &&
                  d->generations[0].change_log[1].targets[0].path == "g1a.txt",
              "mg drop mid: E1 appended after E0 in previous surviving gen");
        check(d->generations[1].change_log.size() == 2 &&
                  d->generations[1].change_log[0].targets[0].path == "g2a.txt" &&
                  d->generations[1].change_log[1].targets[0].path == "g1b.txt",
              "mg drop mid: new entry appended to last surviving gen");
    }

    // Case C: Drop LAST generation (remove g2b.txt) -> E2 merges AFTER E1 in new gen 1 (old g1),
    // and new entry E3 appends AFTER E2 in new gen 1!
    const auto drop_last = work / "mg-drop-last.sarc";
    check(remove_from_archive(a2_rm, std::vector<std::string>{"g2b.txt"}, drop_last, log4)
              .has_value(),
          "mg: drop last gen");
    if (const auto d = describe_archive(drop_last)) {
        check(d->generations.size() == 2, "mg drop last: 2 gens left");
        check(d->generations[0].change_log.size() == 1 &&
                  d->generations[0].change_log[0].targets[0].path == "g0a.txt",
              "mg drop last: gen 0 untouched");
        check(d->generations[1].removed_files_from_here == 1 &&
                  d->generations[1].change_log.size() == 3 &&
                  d->generations[1].change_log[0].targets[0].path == "g1a.txt" &&
                  d->generations[1].change_log[1].targets[0].path == "g2a.txt" &&
                  d->generations[1].change_log[2].targets[0].path == "g2b.txt",
              "mg drop last: E1, E2, E3 in exact chronological order");
    }

    // Case D: Remove without --log (dropping middle gen): existing entries E0, E1, E2 all
    // preserved in order, NO new entry added, removed_files_from_here NOT incremented!
    const auto drop_nolog = work / "mg-drop-nolog.sarc";
    check(
        remove_from_archive(a2_rm, std::vector<std::string>{"g1b.txt"}, drop_nolog, RemoveOptions{})
            .has_value(),
        "mg: drop middle gen without --log");
    if (const auto d = describe_archive(drop_nolog)) {
        check(d->generations.size() == 2, "mg nolog: 2 gens left");
        check(d->generations[0].removed_files_from_here == 1 &&
                  d->generations[0].change_log.size() == 2 &&
                  d->generations[0].change_log[0].targets[0].path == "g0a.txt" &&
                  d->generations[0].change_log[1].targets[0].path == "g1a.txt",
              "mg nolog: E1 merged into gen 0 without incrementing count");
        check(d->generations[1].removed_files_from_here == 1 &&
                  d->generations[1].change_log.size() == 1 &&
                  d->generations[1].change_log[0].targets[0].path == "g2a.txt",
              "mg nolog: gen 2 keeps only E2");
    }

    // Case E: Remove a file from gen 0 while gen 2 survives -> gen 0 gets removed_files_from_here
    // incremented, gen 2 gets the new entry!
    const auto cross_gen_src = work / "mg-cross";
    write_all(cross_gen_src / "x1.txt", text("x1 ", 10));
    write_all(cross_gen_src / "x2.txt", text("x2 ", 10));
    const auto cg0 = work / "cg0.sarc", cg1 = work / "cg1.sarc", cg2 = work / "cg2.sarc";
    check(pack_tree(cross_gen_src, cg0, v2_pack(false)).has_value(), "cg: pack");
    check(append_tree(cg0, d2, cg1, v2_pack(false)).has_value(), "cg: append");
    check(remove_from_archive(cg1, std::vector<std::string>{"x1.txt"}, cg2, log4).has_value(),
          "cg: remove from gen 0");
    if (const auto d = describe_archive(cg2)) {
        check(d->generations.size() == 2, "cg: 2 gens");
        check(d->generations[0].removed_files_from_here == 1 &&
                  d->generations[0].omitted_change_log_entries == 0 &&
                  d->generations[0].change_log.empty(),
              "cg: gen 0 has only removed_files_from_here=1 (valid non-empty item 4)");
        check(d->generations[1].removed_files_from_here == 0 &&
                  d->generations[1].change_log.size() == 1 &&
                  d->generations[1].change_log[0].targets[0].path == "x1.txt",
              "cg: gen 1 has the new log entry");
    }
    check(verify_archive(cg2).has_value(), "cg: verify");

    // Case F: Drop ALL files from ALL 3 generations -> empty archive retains E0, E1, E2, E3!
    const auto drop_all = work / "mg-drop-all.sarc";
    check(remove_from_archive(a2_rm, std::vector<std::string>{"g0b.txt", "g1b.txt", "g2b.txt"},
                              drop_all, log4)
              .has_value(),
          "mg: drop all files -> empty archive");
    if (const auto d = describe_archive(drop_all)) {
        check(d->files == 0 && d->generations.size() == 1, "mg drop all: empty 1-gen archive");
        const auto &cl = d->generations[0].change_log;
        check(d->generations[0].removed_files_from_here == 2 && cl.size() == 4 &&
                  cl[0].targets[0].path == "g0a.txt" && cl[1].targets[0].path == "g1a.txt" &&
                  cl[2].targets[0].path == "g2a.txt" && cl[3].file_count == 3,
              "mg drop all: empty archive keeps E0..E3 in order");
    }
    check(verify_archive(drop_all).has_value(), "mg drop all: verify empty archive");
}

// ---- Test 3: Limits (100 targets, 16 KiB target bytes, 256 entries, 256 KiB, 4 MiB, drop) -------
void limit_tests(const fs::path &work) {
    // 3a: 105 files removed at once -> capped at 100 targets in byte order, file_count == 105.
    {
        const auto dir = work / "lim-105";
        write_all(dir / "keep.txt", text("k", 5));
        std::vector<std::string> rm_paths;
        for (int i = 0; i < 105; ++i) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "f%03d.txt", i);
            write_all(dir / buf, text("x", 2));
            rm_paths.emplace_back(buf);
        }
        const auto a0 = work / "lim105-0.sarc", a1 = work / "lim105-1.sarc";
        check(pack_tree(dir, a0, v2_pack(false)).has_value(), "lim105: pack");
        RemoveOptions ro;
        ro.change_log = ChangeLogRecord{ChangeLogKind::removed, t1};
        check(remove_from_archive(a0, rm_paths, a1, ro).has_value(), "lim105: remove");
        const auto d = describe_archive(a1);
        check(d && d->generations[0].removed_files_from_here == 105 &&
                  d->generations[0].change_log.size() == 1 &&
                  d->generations[0].change_log[0].file_count == 105 &&
                  d->generations[0].change_log[0].targets.size() == 100 &&
                  d->generations[0].change_log[0].targets.front().path == "f000.txt" &&
                  d->generations[0].change_log[0].targets.back().path == "f099.txt",
              "lim105: capped at first 100 targets in byte order, total=105");
        check(verify_archive(a1).has_value(), "lim105: verify");
    }

    // 3b: 16 KiB target path bytes cap (5 long paths of ~3600 bytes each -> first 4 = ~14400 B).
    {
        solid::Index idx;
        idx.format = solid::format_version_2;
        idx.additions.emplace_back();
        solid::Generation gen;
        gen.recipe = *solid::parse_recipe(fast_recipe, 2);
        std::vector<std::string> rm_paths;
        // Build valid multi-component paths of ~3600 bytes (18 components x 200 bytes = 3617 B).
        const std::string seg(199, 'a');
        for (int i = 0; i < 5; ++i) {
            std::string p;
            for (int c = 0; c < 18; ++c) {
                if (!p.empty()) {
                    p += '/';
                }
                p += static_cast<char>('a' + i);
                p += seg;
            }
            solid::Entry e;
            e.path = p;
            e.size = 1;
            idx.entries.push_back(e);
            rm_paths.push_back(p);
        }
        solid::Entry keep;
        keep.path = "z_keep.txt";
        keep.size = 1;
        idx.entries.push_back(keep);
        gen.end_file = static_cast<std::uint32_t>(idx.entries.size());
        idx.generations.push_back(gen);

        const auto sel = solid::plan_removal(idx, rm_paths);
        const auto plan = solid::plan_change_logs(idx, sel, rm_paths,
                                                  ChangeLogRecord{ChangeLogKind::removed, t1});
        check(!plan.dropped && plan.logs.size() == 1 && plan.logs[0].entries.size() == 1 &&
                  plan.logs[0].entries[0].file_count == 5 &&
                  plan.logs[0].entries[0].targets.size() == 4,
              "lim16k: stops at 4 paths before exceeding 16 KiB");
    }

    // 3c: 256 entries per addition (exact 256 -> omitted=0; 257th -> omitted=1, earliest evicted).
    {
        solid::Index idx;
        idx.format = solid::format_version_2;
        idx.additions.emplace_back();
        solid::Generation gen;
        gen.recipe = *solid::parse_recipe(fast_recipe, 2);
        solid::Entry e1, e2;
        e1.path = "drop.txt";
        e1.size = 1;
        e2.path = "keep.txt";
        e2.size = 1;
        idx.entries = {e1, e2};
        gen.end_file = 2;
        idx.generations.push_back(gen);

        // Pre-populate 255 entries, then add 256th -> exact cap, 0 omitted.
        for (int i = 0; i < 255; ++i) {
            ChangeLogEntry ce;
            ce.kind = ChangeLogKind::removed;
            ce.time = t1 + i;
            ce.file_count = 1;
            ce.targets.push_back({ChangeLogTargetKind::file, 1, "old" + std::to_string(i)});
            idx.additions[0].change_log.entries.push_back(std::move(ce));
        }
        const std::vector<std::string> rm{"drop.txt"};
        const auto sel = solid::plan_removal(idx, rm);
        const auto at256 =
            solid::plan_change_logs(idx, sel, rm, ChangeLogRecord{ChangeLogKind::removed, t2});
        check(!at256.dropped && at256.omitted == 0 && at256.logs[0].omitted_entries == 0 &&
                  at256.logs[0].entries.size() == 256,
              "lim256: exact 256 entries fit with 0 omitted");

        // Now pre-populate 256 entries -> 257th evicts old0, omitted_entries=1.
        idx.additions[0].change_log = at256.logs[0];
        const auto at257 =
            solid::plan_change_logs(idx, sel, rm, ChangeLogRecord{ChangeLogKind::removed, t3});
        check(!at257.dropped && at257.omitted == 1 && at257.logs[0].omitted_entries == 1 &&
                  at257.logs[0].entries.size() == 256 &&
                  at257.logs[0].entries.front().targets[0].path == "old1" &&
                  at257.logs[0].entries.back().time == t3,
              "lim256: 257th evicts oldest entry and increments omitted");
    }

    // 3d: 256 KiB per addition & 4 MiB archive-wide cap (real archive round-trip + over-4MiB
    // rejection on read + writer eviction + drop-on-overflow).
    {
        // Build a heavy ~15 KiB entry (80 targets x 180 bytes = 14400 path bytes <= 16 KiB).
        ChangeLogEntry heavy;
        heavy.kind = ChangeLogKind::removed;
        heavy.time = t1;
        heavy.file_count = 80;
        const std::string pad(170, 'p');
        for (int j = 0; j < 80; ++j) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "n%02d_", j);
            heavy.targets.push_back({ChangeLogTargetKind::file, 1, std::string{buf} + pad});
        }
        const auto heavy_sz = solid::change_log_entry_bytes(heavy);
        check(heavy_sz > 14000 && heavy_sz < 16000, "lim4m: heavy entry ~15 KiB");

        // 17 heavy entries per addition = ~255 KiB <= 256 KiB.
        const std::size_t per_gen = (solid::max_change_log_addition_bytes - 10) / heavy_sz;
        check(per_gen >= 16, "lim4m: >= 16 heavy entries fit in 256 KiB");

        // Construct a real multi-addition v2 archive right near 4 MiB of change logs (17 gens).
        const auto src = work / "lim4m-src";
        write_all(src / "k0.txt", text("k0", 4));
        const auto big_arc = work / "lim4m.sarc";
        check(pack_tree(src, big_arc, v2_pack(false)).has_value(), "lim4m: pack base");
        const auto base_bytes = bytes_of(big_arc);
        auto opened = solid::open_archive_bytes(base_bytes);
        check(opened.has_value(), "lim4m: open base");
        if (opened) {
            // Craft an archive in memory with 17 additions each holding ~245 KiB (total ~4.16 MiB
            // > 4 MiB) and 16 additions (total ~3.92 MiB <= 4 MiB) to test reader limits!
            const auto build_with_gens = [&](std::size_t ngens) -> Bytes {
                solid::Index idx;
                idx.format = solid::format_version_2;
                const auto head = solid::header_v2();
                Bytes out(head.begin(), head.end());
                for (std::size_t g = 0; g < ngens; ++g) {
                    solid::Generation gen;
                    gen.recipe = opened->index.generations[0].recipe;
                    gen.grouping = solid::grouping_by_bytes(gen.recipe.plan, {});
                    gen.record_offset = out.size();
                    gen.first_file = 0;
                    gen.end_file = 0;
                    gen.first_frame = 0;
                    gen.end_frame = 0;
                    idx.generations.push_back(std::move(gen));
                    solid::Addition a;
                    a.directories = {"d" + std::to_string(g)};
                    for (std::size_t k = 0; k < per_gen; ++k) {
                        auto ce = heavy;
                        ce.time = t1 + static_cast<std::int64_t>(g * 100 + k);
                        a.change_log.entries.push_back(std::move(ce));
                    }
                    idx.additions.push_back(std::move(a));
                    idx.trailer_offset = out.size();
                    const auto tail = solid::addition_tail(idx);
                    if (!tail) {
                        return {};
                    }
                    out.insert(out.end(), tail->begin(), tail->end());
                }
                return out;
            };

            // Find exact gen count that stays <= 4 MiB and gen count + 1 that exceeds 4 MiB.
            const auto one_add_bytes = 10 + per_gen * heavy_sz;
            const auto fits_gens = solid::max_change_log_archive_bytes / one_add_bytes;
            const auto ok_bytes = build_with_gens(fits_gens);
            const auto over_bytes = build_with_gens(fits_gens + 1);
            check(solid::open_archive_bytes(ok_bytes).has_value(),
                  "lim4m: reader accepts archive under 4 MiB change log total");
            check_code(solid::open_archive_bytes(over_bytes), ErrorCode::resource_limit,
                       "lim4m: reader rejects archive over 4 MiB change log total");

            // Writer eviction at 4 MiB: remove one directory with --log on an archive right near
            // 4 MiB -> evicts oldest entry from gen 0 and writes a valid archive!
            const auto near_4m = work / "near-4m.sarc";
            // Fill the last addition up so total + new_entry > 4 MiB.
            {
                auto near_idx = solid::open_archive_bytes(ok_bytes)->index;
                // Add one more generation with enough entries to push total to ~4 MiB - 100 bytes.
                std::uint64_t cur = 0;
                for (const auto &a : near_idx.additions) {
                    cur += solid::change_log_bytes(a.change_log);
                }
                const auto room = solid::max_change_log_archive_bytes - cur;
                const auto extra_entries = room > 10 ? (room - 10) / heavy_sz : 0;
                auto bytes = ok_bytes;
                solid::Generation gen;
                gen.recipe = opened->index.generations[0].recipe;
                gen.grouping = solid::grouping_by_bytes(gen.recipe.plan, {});
                gen.record_offset = bytes.size();
                near_idx.generations.push_back(std::move(gen));
                solid::Addition a;
                a.directories = {"d_last"};
                for (std::size_t k = 0; k < extra_entries; ++k) {
                    a.change_log.entries.push_back(heavy);
                }
                // Top up with small entries so adding one more removal exceeds 4 MiB.
                while (cur + solid::change_log_bytes(a.change_log) + 80 <=
                           solid::max_change_log_archive_bytes &&
                       a.change_log.entries.size() < solid::max_change_log_entries) {
                    ChangeLogEntry small_e;
                    small_e.kind = ChangeLogKind::removed;
                    small_e.file_count = 1;
                    small_e.targets.push_back({ChangeLogTargetKind::file, 1, "x"});
                    a.change_log.entries.push_back(std::move(small_e));
                }
                near_idx.additions.push_back(std::move(a));
                near_idx.trailer_offset = bytes.size();
                const auto tail = solid::addition_tail(near_idx);
                check(tail.has_value(), "lim4m: build near-4MiB archive");
                if (tail) {
                    bytes.insert(bytes.end(), tail->begin(), tail->end());
                    write_bytes(near_4m, bytes);
                    check(verify_archive(near_4m).has_value(), "lim4m: verify near-4MiB archive");
                    RemoveOptions ro;
                    ro.change_log = ChangeLogRecord{ChangeLogKind::removed, t4};
                    const auto evicted_arc = work / "evicted-4m.sarc";
                    const auto res = remove_from_archive(near_4m, std::vector<std::string>{"d0"},
                                                         evicted_arc, ro);
                    check(res.has_value() && !res->change_log_dropped &&
                              res->change_log_omitted > 0,
                          "lim4m: writer evicts oldest entries to stay within 4 MiB");
                    check(verify_archive(evicted_arc).has_value(), "lim4m: verify evicted archive");
                    const auto de = describe_archive(evicted_arc);
                    check(de && de->generations[0].omitted_change_log_entries > 0 &&
                              !de->generations.back().change_log.empty() &&
                              de->generations.back().change_log.back().time == t4,
                          "lim4m: gen 0 omitted count incremented and new entry recorded");
                }
            }

            // Drop-on-overflow: when archive_limit is too small to fit even the new entry alone.
            {
                auto idx = opened->index;
                solid::Entry extra;
                extra.path = "second.txt";
                extra.size = 1;
                idx.entries.push_back(extra);
                idx.generations[0].end_file = static_cast<std::uint32_t>(idx.entries.size());
                const std::vector<std::string> rm{"second.txt"};
                const auto sel = solid::plan_removal(idx, rm);
                const auto tiny_plan = solid::plan_change_logs(
                    idx, sel, rm, ChangeLogRecord{ChangeLogKind::removed, t1},
                    /*archive_limit=*/20);
                check(tiny_plan.dropped && tiny_plan.logs.size() == 1 && tiny_plan.logs[0].empty(),
                      "lim4m: drops new entry cleanly and leaves counts unchanged when budget "
                      "cannot fit");
            }
        }
    }
}

// ---- Test 4: Per-field bad data & history archive rejection (ADR-0037 §9.5) ---------------------
void bad_data_tests(const fs::path &work) {
    const auto src = work / "bad-src";
    write_all(src / "keep.txt", text("keep ", 10));
    write_all(src / "secret.txt", text("secret ", 10));
    const auto a0 = work / "bad-a0.sarc";
    check(pack_tree(src, a0, v2_pack(false)).has_value(), "bad: pack");
    const auto base = bytes_of(a0);

    const auto expect_open_fails = [&](const Bytes &img, const std::string &what,
                                       std::optional<ErrorCode> expected_code = std::nullopt) {
        const auto r = solid::open_archive_bytes(img);
        if (r) {
            check(false, "bad: accepted " + what);
        } else if (expected_code && r.error().code != *expected_code) {
            check(false, "bad: " + what + " gave wrong error: " + r.error().message);
        }
    };

    // Sanity check: our valid crafted item 4 opens cleanly!
    const auto valid_payload = make_valid_item4();
    const auto valid_img = splice_raw_item4(base, valid_payload);
    check(solid::open_archive_bytes(valid_img).has_value(), "bad: valid crafted item 4 opens");

    // 1. Truncated at EVERY possible prefix length 0 .. valid_payload.size() - 1.
    for (std::size_t len = 0; len < valid_payload.size(); ++len) {
        expect_open_fails(splice_raw_item4(base, std::span{valid_payload}.first(len)),
                          "truncated at " + std::to_string(len));
    }
    // 2. Trailing byte.
    {
        auto p = valid_payload;
        p.push_back(std::byte{0});
        expect_open_fails(splice_raw_item4(base, p), "trailing byte", ErrorCode::malformed_archive);
    }
    // 3. Empty item 4 (0, 0, 0) must be omitted.
    {
        Bytes p;
        solid::put(p, 0, 4);
        solid::put(p, 0, 4);
        solid::put(p, 0, 2);
        expect_open_fails(splice_raw_item4(base, p), "all-zero item 4",
                          ErrorCode::malformed_archive);
    }
    // 4. removed_files_from_here > max_archive_files, and gen.files + removed_here > max_archive.
    expect_open_fails(
        splice_raw_item4(base, make_valid_item4(static_cast<std::uint32_t>(max_archive_files) + 1)),
        "removed_here > max_archive_files", ErrorCode::malformed_archive);
    expect_open_fails(
        splice_raw_item4(base, make_valid_item4(static_cast<std::uint32_t>(max_archive_files))),
        "gen.files + removed_here > max_archive_files", ErrorCode::malformed_archive);
    // 5. Entry kind = 0 and unknown kind = 3.
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 0)), "entry kind 0",
                      ErrorCode::malformed_archive);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 3)), "entry kind 3",
                      ErrorCode::unsupported_feature);
    // 6. Unknown flags (bit 1, bit 7) and time != 0 when has_time == 0.
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 2, t1)), "entry flags 0x02",
                      ErrorCode::unsupported_feature);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 0x80, 0)),
                      "entry flags 0x80", ErrorCode::unsupported_feature);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, t1)),
                      "non-zero time without flag", ErrorCode::malformed_archive);
    // 7. Contradictory counts: 0 files & 0 empty dirs; > max_archive_files; 0 targets.
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 0, 0, {{1, 0, "d"}})),
                      "0 files and 0 empty dirs", ErrorCode::malformed_archive);
    expect_open_fails(
        splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0,
                                                static_cast<std::uint32_t>(max_archive_files) + 1)),
        "file_count > max_archive_files", ErrorCode::malformed_archive);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 1, 0, {})),
                      "0 listed targets", ErrorCode::malformed_archive);
    // 8. Target kind unknown (2); file target with files=0 or files=2; dir target with files=0
    // when empty_dir_count=0; sum(target.files) > file_count.
    expect_open_fails(
        splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 1, 0, {{2, 1, "a.txt"}})),
        "target kind 2", ErrorCode::unsupported_feature);
    expect_open_fails(
        splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 1, 0, {{0, 0, "a.txt"}})),
        "file target with files=0", ErrorCode::malformed_archive);
    expect_open_fails(
        splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 2, 0, {{0, 2, "a.txt"}})),
        "file target with files=2", ErrorCode::malformed_archive);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 1, 0, {{1, 0, "d"}})),
                      "0-file dir target when empty_dir_count=0", ErrorCode::malformed_archive);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 1, 0, {{1, 2, "d"}})),
                      "target files > entry file_count", ErrorCode::malformed_archive);
    // 9. Illegal paths & control characters.
    for (const std::string &bad_path :
         {std::string{}, std::string{"../up"}, std::string{"/abs"}, std::string{"a//b"},
          std::string{"a/"}, std::string{"CON"}, std::string{"\xc0\xaf"},
          std::string{"a\x01"
                      "b"},
          std::string{"a\nb"},
          std::string{"a\x1b"
                      "b"},
          std::string{"a\x7f"
                      "b"}}) {
        expect_open_fails(
            splice_raw_item4(base, make_valid_item4(1, 0, 1, 0, 0, 1, 0, {{0, 1, bad_path}})),
            "bad path");
    }
    // 10. Duplicate, out-of-order, and nested target names.
    expect_open_fails(splice_raw_item4(base, make_valid_item4(2, 0, 1, 0, 0, 2, 0,
                                                              {{0, 1, "a.txt"}, {0, 1, "a.txt"}})),
                      "duplicate target names", ErrorCode::malformed_archive);
    expect_open_fails(splice_raw_item4(base, make_valid_item4(2, 0, 1, 0, 0, 2, 0,
                                                              {{0, 1, "b.txt"}, {0, 1, "a.txt"}})),
                      "out-of-order target names", ErrorCode::malformed_archive);
    expect_open_fails(
        splice_raw_item4(
            base, make_valid_item4(2, 0, 1, 0, 0, 2, 0, {{1, 1, "dir"}, {0, 1, "dir/a.txt"}})),
        "nested target names", ErrorCode::malformed_archive);
    // 11. > 100 targets and > 256 entries and > 16 KiB target path bytes.
    {
        std::vector<RawTarget> t101;
        for (int i = 0; i < 101; ++i) {
            char buf[16];
            std::snprintf(buf, sizeof buf, "f%03d", i);
            t101.push_back({0, 1, buf});
        }
        expect_open_fails(splice_raw_item4(base, make_valid_item4(101, 0, 1, 0, 0, 101, 0, t101)),
                          "101 targets", ErrorCode::resource_limit);
    }
    {
        Bytes p;
        solid::put(p, 0, 4);
        solid::put(p, 0, 4);
        solid::put(p, 257, 2);
        for (int i = 0; i < 257; ++i) {
            solid::put(p, 1, 1);
            solid::put(p, 0, 1);
            solid::put(p, 0, 8);
            solid::put(p, 1, 4);
            solid::put(p, 0, 4);
            solid::put(p, 1, 2);
            solid::put(p, 0, 1);
            solid::put(p, 1, 4);
            solid::put(p, 1, 2);
            p.push_back(std::byte{'a'});
        }
        expect_open_fails(splice_raw_item4(base, p), "257 entries", ErrorCode::resource_limit);
    }
    {
        // 5 targets x 3600 bytes > 16 KiB.
        std::vector<RawTarget> big_t;
        const std::string seg(199, 'b');
        for (int i = 0; i < 5; ++i) {
            std::string path;
            for (int c = 0; c < 18; ++c) {
                if (!path.empty()) {
                    path += '/';
                }
                path += static_cast<char>('a' + i);
                path += seg;
            }
            big_t.push_back({0, 1, std::move(path)});
        }
        expect_open_fails(splice_raw_item4(base, make_valid_item4(5, 0, 1, 0, 0, 5, 0, big_t)),
                          "targets > 16 KiB", ErrorCode::resource_limit);
    }
    // 12. History archive carrying item type 4 is rejected!
    {
        const auto h_arc = work / "bad-history.sarc";
        SnapshotOptions so;
        so.pack.recipe = std::string{fast_recipe};
        so.pack.jobs = 1;
        check(snapshot_tree(h_arc, src, so).has_value(), "bad: create history archive");
        const auto h_bytes = bytes_of(h_arc);
        const auto h_with_log = splice_raw_item4(h_bytes, valid_payload, /*set_history=*/true);
        expect_open_fails(h_with_log, "history archive with item 4", ErrorCode::malformed_archive);

        // Also check strip --only-log and remove --log are refused on a history archive.
        StripOptions only_log;
        only_log.only_change_log = true;
        check_code(strip_archive(h_arc, work / "h-strip.sarc", only_log),
                   ErrorCode::unsupported_feature, "bad: history refuses strip --only-log");
        RemoveOptions rm_log;
        rm_log.change_log = ChangeLogRecord{ChangeLogKind::removed, t1};
        check_code(remove_from_archive(h_arc, std::vector<std::string>{"secret.txt"},
                                       work / "h-rm.sarc", rm_log),
                   ErrorCode::unsupported_feature, "bad: history refuses remove --log");
    }
}

// ---- Test 5: Leak-free commands, preservation commands, encryption, undo, recovery, salvage -----
void commands_encryption_salvage_tests(const fs::path &work) {
    const std::string needle = "ultra_secret_deleted_name.txt";
    const auto d0 = work / "cmd-d0", d1 = work / "cmd-d1";
    write_all(d0 / "keep0.txt", text("keep0 ", 15));
    write_all(d0 / needle, text("secret ", 15));
    write_all(d1 / "keep1.txt", text("keep1 ", 15));

    const auto a0 = work / "cmd-a0.sarc";
    const auto a1 = work / "cmd-a1.sarc";
    const auto logged = work / "cmd-logged.sarc";
    auto p0 = v2_pack(true, t1, "keep this note");
    p0.recovery = Recovery{Recovery::Kind::percent, 5};
    check(pack_tree(d0, a0, p0).has_value(),
          "cmd: pack g0 with front tables, note, time, recovery");
    auto p1 = v2_pack(true, t2, "second note");
    p1.recovery = Recovery{Recovery::Kind::percent, 5};
    check(append_tree(a0, d1, a1, p1).has_value(), "cmd: append g1");
    RemoveOptions rm_log;
    rm_log.change_log = ChangeLogRecord{ChangeLogKind::removed, t3};
    check(remove_from_archive(a1, std::vector<std::string>{needle}, logged, rm_log).has_value(),
          "cmd: remove --log");
    check(aux_records_contain(logged, needle), "cmd: needle is in logged archive's aux record");

    // 5a. Commands that MUST drop change log (verify on DECOMPRESSED aux records!).
    // (i) strip --only-log: drops item 4 and added_time, KEEPS note, front_tables, recovery!
    const auto cleared = work / "cmd-only-log.sarc";
    StripOptions only_log;
    only_log.only_change_log = true;
    check(strip_archive(logged, cleared, only_log).has_value(), "cmd: strip --only-log");
    check(!aux_records_contain(cleared, needle),
          "cmd: strip --only-log leaves no deleted name in decompressed aux");
    if (const auto d_before = describe_archive(logged), d_after = describe_archive(cleared);
        d_before && d_after) {
        check(d_after->generations.size() == 2, "only-log: 2 gens");
        for (std::size_t g = 0; g < 2; ++g) {
            check(d_after->generations[g].content_fingerprint ==
                      d_before->generations[g].content_fingerprint,
                  "only-log: fingerprint preserved");
            check(!d_after->generations[g].added_time.has_value(), "only-log: added_time cleared");
            check(d_after->generations[g].note == d_before->generations[g].note,
                  "only-log: note kept");
            check(d_after->generations[g].front_tables == d_before->generations[g].front_tables,
                  "only-log: front tables kept");
            check(d_after->generations[g].recovery == d_before->generations[g].recovery &&
                      d_after->generations[g].recovery_bytes != 0,
                  "only-log: recovery kept");
            check(d_after->generations[g].removed_files_from_here == 0 &&
                      d_after->generations[g].omitted_change_log_entries == 0 &&
                      d_after->generations[g].change_log.empty(),
                  "only-log: change log cleared");
        }
    }
    check(verify_archive(cleared).has_value(), "only-log: verify");

    // (ii) full strip: drops change log + everything else.
    const auto stripped = work / "cmd-strip.sarc";
    check(strip_archive(logged, stripped, StripOptions{}).has_value(), "cmd: full strip");
    check(!aux_records_contain(stripped, needle),
          "cmd: full strip leaves no deleted name in decompressed aux");

    // (iii) split: drops change log!
    const auto sp_all = work / "cmd-split.sarc";
    const std::array<std::uint32_t, 2> both{0, 1};
    check(split_archive(logged, both, sp_all, SplitOptions{}).has_value(), "cmd: split");
    check(!aux_records_contain(sp_all, needle),
          "cmd: split leaves no deleted name in decompressed aux");
    if (const auto d = describe_archive(sp_all)) {
        check(d->generations[0].removed_files_from_here == 0 &&
                  d->generations[1].change_log.empty() &&
                  d->generations[0].note == "keep this note",
              "cmd: split drops change log while keeping notes");
    }

    // (iv) splice: drops change log!
    const auto extra_dir = work / "cmd-extra";
    write_all(extra_dir / "other.txt", text("other ", 10));
    const auto extra_arc = work / "cmd-extra.sarc";
    check(pack_tree(extra_dir, extra_arc, v2_pack(false)).has_value(), "cmd: pack extra");
    const auto spliced = work / "cmd-splice.sarc";
    const std::array<fs::path, 2> splice_in{logged, extra_arc};
    check(splice_archives(splice_in, spliced, SpliceOptions{}).has_value(), "cmd: splice");
    check(!aux_records_contain(spliced, needle),
          "cmd: splice leaves no deleted name in decompressed aux");

    // (v) consolidate: drops change log!
    const auto consol = work / "cmd-consolidate.sarc";
    check(consolidate_archive(logged, consol, PackOptions{}).has_value(), "cmd: consolidate");
    check(!aux_records_contain(consol, needle),
          "cmd: consolidate leaves no deleted name in decompressed aux");

    // 5b. Commands that MUST preserve change log verbatim: protect, slice, join, encrypt, decrypt,
    // repair.
    const auto expected_desc = describe_archive(logged);
    const auto same_logs = [&](const fs::path &arc, const std::string &what,
                               const std::optional<std::string> &pw = std::nullopt) {
        const auto d = describe_archive(arc, pw);
        check(d && expected_desc && d->generations.size() == expected_desc->generations.size(),
              what + ": describe");
        if (d && expected_desc) {
            for (std::size_t g = 0; g < d->generations.size(); ++g) {
                check(d->generations[g].removed_files_from_here ==
                              expected_desc->generations[g].removed_files_from_here &&
                          d->generations[g].omitted_change_log_entries ==
                              expected_desc->generations[g].omitted_change_log_entries &&
                          d->generations[g].change_log == expected_desc->generations[g].change_log,
                      what + ": change log preserved on gen " + std::to_string(g));
            }
        }
    };

    // protect (change recovery to 10% and back to off):
    const auto prot = work / "cmd-protect.sarc";
    GenerationsOptions po;
    po.recovery = Recovery{Recovery::Kind::percent, 10};
    check(protect_archive(logged, prot, po).has_value(), "cmd: protect");
    same_logs(prot, "protect");

    // slice & join (volumes):
    const auto sliced_base = work / "vol" / "cmd-vol.sarc";
    fs::create_directories(sliced_base.parent_path());
    check(slice_archive(logged, sliced_base, min_volume_bytes).has_value(), "cmd: slice");
    same_logs(volume_path(sliced_base, 1), "slice");
    const auto joined = work / "cmd-joined.sarc";
    check(join_archive(volume_path(sliced_base, 1), joined).has_value(), "cmd: join");
    same_logs(joined, "join");

    // repair: corrupt bytes inside the archive and repair back bit-for-bit!
    {
        auto damaged_bytes = bytes_of(logged);
        damaged_bytes[100] ^= std::byte{0xff};
        damaged_bytes[damaged_bytes.size() - 60] ^= std::byte{0x55};
        const auto dmg_path = work / "cmd-damaged.sarc";
        write_bytes(dmg_path, damaged_bytes);
        const auto repaired = work / "cmd-repaired.sarc";
        check(repair_archive(dmg_path, repaired).has_value(), "cmd: repair");
        check(bytes_of(repaired) == bytes_of(logged), "cmd: repaired matches original bytes");
        same_logs(repaired, "repair");
    }

    // 5c. Encrypted archives (ADR-0037 §9.7 + encrypt/decrypt with and without recovery +
    // encrypted strip --only-log / split / splice / consolidate!).
    const std::string pw = "change-log-test-pw";
    const auto enc_with_rec = work / "cmd-enc-rec.sarc";
    check(encrypt_archive(logged, enc_with_rec, pw).has_value(), "enc: encrypt with recovery");
    check(!contains_ascii(bytes_of(enc_with_rec), needle),
          "enc: deleted name absent from ciphertext (with recovery)");
    same_logs(enc_with_rec, "encrypt (with recovery)", pw);

    // Decrypt back (with recovery -> reseal_archive path!):
    const auto dec_with_rec = work / "cmd-dec-rec.sarc";
    check(decrypt_archive(enc_with_rec, dec_with_rec, pw).has_value(),
          "enc: decrypt with recovery");
    same_logs(dec_with_rec, "decrypt (with recovery)");

    // Encrypt WITHOUT recovery (seal_all path), then encrypted remove --log, strip --only-log,
    // split, consolidate!
    const auto no_rec = work / "cmd-norec.sarc";
    GenerationsOptions no_rec_opts;
    no_rec_opts.recovery = Recovery{Recovery::Kind::none, 0};
    check(protect_archive(logged, no_rec, no_rec_opts).has_value(), "enc: strip recovery");
    const auto enc_plain = work / "cmd-enc.sarc";
    check(encrypt_archive(no_rec, enc_plain, pw).has_value(), "enc: encrypt without recovery");
    check(!contains_ascii(bytes_of(enc_plain), needle),
          "enc: deleted name absent from ciphertext (without recovery)");
    same_logs(enc_plain, "encrypt (without recovery)", pw);
    const auto dec_plain = work / "cmd-dec.sarc";
    check(decrypt_archive(enc_plain, dec_plain, pw).has_value(), "enc: decrypt without recovery");
    same_logs(dec_plain, "decrypt (without recovery)");

    const auto enc_cleared = work / "cmd-enc-onlylog.sarc";
    StripOptions enc_only_log;
    enc_only_log.only_change_log = true;
    enc_only_log.password = pw;
    check(strip_archive(enc_with_rec, enc_cleared, enc_only_log).has_value(),
          "enc: strip --only-log");
    check(!aux_records_contain(enc_cleared, needle, pw),
          "enc: strip --only-log leaves no deleted name in decrypted aux");
    if (const auto d = describe_archive(enc_cleared, pw)) {
        check(d->encrypted && d->generations[0].note == "keep this note" &&
                  !d->generations[0].added_time && d->generations[1].change_log.empty(),
              "enc: strip --only-log preserves encryption/note and clears log/time");
    }

    const auto enc_split = work / "cmd-enc-split.sarc";
    SplitOptions enc_sp_opts;
    enc_sp_opts.password = pw;
    check(split_archive(enc_with_rec, both, enc_split, enc_sp_opts).has_value(), "enc: split");
    check(!aux_records_contain(enc_split, needle, pw),
          "enc: split leaves no deleted name in decrypted aux");

    const auto enc_consol = work / "cmd-enc-consol.sarc";
    PackOptions enc_co_opts;
    enc_co_opts.password = pw;
    check(consolidate_archive(enc_with_rec, enc_consol, enc_co_opts).has_value(),
          "enc: consolidate");
    check(!aux_records_contain(enc_consol, needle, pw),
          "enc: consolidate leaves no deleted name in decrypted aux");

    // 5d. Append in place + undo_append (ADR-0037 §9.8): single file & encrypted!
    {
        const auto inplace = work / "cmd-inplace.sarc";
        fs::copy_file(logged, inplace);
        const auto before_bytes = bytes_of(inplace);
        const auto more = work / "cmd-more";
        write_all(more / "extra.txt", text("extra ", 10));
        auto ap = v2_pack(false, t4, "appended");
        const auto app = append_in_place(inplace, std::span{&more, 1}, ap);
        check(app && app->undo, "undo: append_in_place on logged archive");
        if (const auto d = describe_archive(inplace)) {
            check(d->generations.size() == 3 && d->generations[0].removed_files_from_here == 1 &&
                      d->generations[1].change_log.size() == 1 &&
                      d->generations[2].change_log.empty(),
                  "undo: change log stays intact after append_in_place");
        }
        check(undo_append(inplace, *app->undo).has_value(), "undo: undo_append succeeds");
        check(bytes_of(inplace) == before_bytes,
              "undo: archive and change log restored byte-for-byte");
        same_logs(inplace, "undo_append");

        // Encrypted append_in_place + undo_append:
        const auto enc_ip = work / "cmd-enc-inplace.sarc";
        fs::copy_file(enc_with_rec, enc_ip);
        const auto enc_before = bytes_of(enc_ip);
        auto eap = v2_pack(false, t4);
        eap.password = pw;
        const auto eapp = append_in_place(enc_ip, std::span{&more, 1}, eap);
        check(eapp && eapp->undo, "undo: encrypted append_in_place");
        check(undo_append(enc_ip, *eapp->undo).has_value(), "undo: encrypted undo_append");
        check(bytes_of(enc_ip) == enc_before, "undo: encrypted archive restored byte-for-byte");
        same_logs(enc_ip, "encrypted undo_append", pw);
    }

    // 5e. Salvage with damaged change log (ADR-0037 §9.9 & Brief #7):
    // Both broken-CRC SARCAUX2 AND valid-CRC SARCAUX2 with malformed item 4 MUST rescue all files!
    {
        const auto want_dir = work / "salvage-want";
        check(extract_archive(no_rec, want_dir).has_value(), "salvage: extract reference");
        const auto want_tree = snapshot(want_dir);

        // (i) Valid-CRC SARCAUX2 with malformed item 4 (kind=0): normal open refuses, salvage saves
        // all files!
        const auto bad_log_bytes =
            splice_raw_item4(bytes_of(no_rec), make_valid_item4(1, 0, /*bad kind=*/0));
        const auto bad_log_arc = work / "salvage-bad-item4.sarc";
        write_bytes(bad_log_arc, bad_log_bytes);
        check(!describe_archive(bad_log_arc).has_value(),
              "salvage: normal open refuses malformed item 4");
        const auto rescued1 = work / "salvage-out1";
        const auto s1 = salvage_archive(bad_log_arc, rescued1, ExtractOptions{});
        check(s1.has_value() && s1->lost.empty(), "salvage: rescues all files despite bad item 4");
        check_same_tree(snapshot(rescued1), want_tree,
                        "salvage: rescued tree matches (bad item 4)");

        // (ii) Corrupt raw bytes inside SARCAUX2 (breaks CRC32C):
        auto opened = solid::open_archive_bytes(bytes_of(no_rec));
        check(opened.has_value(), "salvage: open no_rec");
        if (opened) {
            auto raw_bytes = bytes_of(no_rec);
            const auto &last = opened->index.additions.back();
            raw_bytes[static_cast<std::size_t>(last.aux_offset + 25)] ^= std::byte{0xff};
            const auto bad_aux_arc = work / "salvage-bad-aux.sarc";
            write_bytes(bad_aux_arc, raw_bytes);
            check(!describe_archive(bad_aux_arc).has_value(),
                  "salvage: normal open refuses damaged SARCAUX2");
            const auto rescued2 = work / "salvage-out2";
            const auto s2 = salvage_archive(bad_aux_arc, rescued2, ExtractOptions{});
            check(s2.has_value() && s2->lost.empty(),
                  "salvage: rescues all files despite damaged SARCAUX2");
            check_same_tree(snapshot(rescued2), want_tree,
                            "salvage: rescued tree matches (damaged SARCAUX2)");
        }
    }
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: seedarc_change_log_tests WORK_DIR\n";
        return 2;
    }
    try {
        const auto work =
            fs::absolute(fs::path{argv[1]}) / ("changelog-" + test_fixture::unique_suffix());
        fs::create_directories(work);
        try {
            basic_and_fingerprint_tests(work);
            multi_generation_drop_tests(work);
            limit_tests(work);
            bad_data_tests(work);
            commands_encryption_salvage_tests(work);
        } catch (const std::exception &e) {
            std::cerr << "FAIL: exception: " << e.what() << '\n';
            ++solid_test::failures;
        }
        if (test_fixture::reparse_free(work)) {
            if (const auto ec = test_fixture::remove_tree(work)) {
                std::cerr << "FAIL: cleanup: " << ec.message() << '\n';
                ++solid_test::failures;
            }
        }
    } catch (const std::exception &e) {
        std::cerr << "FAIL: exception: " << e.what() << '\n';
        return 1;
    }
    if (solid_test::failures != 0) {
        std::cerr << solid_test::failures << " failure(s)\n";
        return 1;
    }
    std::cout << "change log tests passed\n";
    return 0;
}
