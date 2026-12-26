// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6.4 tests for ADR-0035 §7 & §9 item 7:
// - Corrupt gen 0 frame impact on verify/extract & H3 refs;
// - History-aware extract --salvage:
//   (1) missing gen scan-order shift -> authoritative gen IDs from SARCAUX2 / SARCFTB2 / before[];
//   (2) orphaned SARCIDX2 with undeterminable gen ID -> excluded & reported in
//   undetermined_records; (3) missing target SARCIDX2 -> H3 ref reported unrecoverable (never
//   guessed); (4) damaged latest vs intact older -> NO silent downgrade; reported in lost with
//   --salvage --at; (5) middle-gen missing SARCIDX2 with intact SARCFTB2 -> SARCFTB2 replays stored
//   files, and
//       pre-gap untouched files are individually listed in possibly_stale (complete() == false);
//   (6) truncated tail -> reports actual snapshot_generation and tail_uncertain == true;
// - Recovery x History (unencrypted features = 0x03, repair byte-exact);
// - Volumes x History (old volumes untouched on snapshot, 1v missing-volume repair, no-recovery
//   missing-volume salvage without silent downgrade);
// - Encrypted x History (inner footer 0x02 only, passwordless outer repair, password salvage);
// - Interrupted snapshot + recover_append;
// - In-memory fuzz mutation sweep over plain & encrypted history archives (0 crashes).

#include "seedarc/solid_archive.hpp"
#include "solid/append_marker.hpp"
#include "solid/container_v2.hpp"
#include "solid/decode.hpp"
#include "solid/encryption.hpp"
#include "solid/repair.hpp"
#include "solid/salvage.hpp"
#include "solid/snapshot_internal.hpp"
#include "solid/volumes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using seedarc::ErrorCode;
using namespace seedarc::experimental;
namespace solid = seedarc::experimental::solid;

int failures = 0;

void check(bool cond, const std::string &msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << '\n';
        ++failures;
    }
}

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void write_str(const fs::path &p, std::string_view s) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
}

void zero_range(std::string &buf, std::uint64_t off, std::uint64_t len) {
    const auto start = std::min<std::size_t>(static_cast<std::size_t>(off), buf.size());
    const auto end = std::min<std::size_t>(static_cast<std::size_t>(off + len), buf.size());
    std::fill(buf.begin() + static_cast<std::ptrdiff_t>(start),
              buf.begin() + static_cast<std::ptrdiff_t>(end), '\0');
}

SnapshotOptions base_snap(bool front_tables) {
    SnapshotOptions o;
    o.pack.recipe = "solid/zstd-3/g1-r0/frame-16MiB/dedup";
    o.pack.jobs = 1;
    o.pack.front_tables = front_tables;
    o.check_content = true;
    return o;
}

void test_corrupt_gen0_and_salvage_matrix(const fs::path &work) {
    // Build a 3-gen history archive WITH front tables for tests (1), (3), (4), (5), (6).
    const fs::path dir = work / "s_dir";
    const fs::path arc = work / "s_ftb.sarc";
    auto opts = base_snap(true);
    solid::SnapshotHooks h;
    constexpr std::int64_t t0 = 1'700'000'000'000'000'000LL;

    // Gen 0: untouched.txt (u0), doc.txt (v0), ref_src.txt (R0), mid_edit.txt (m0), g2_edit.txt
    // (e0)
    write_str(dir / "untouched.txt", "untouched_from_gen0_content");
    write_str(dir / "doc.txt", "doc_version_0_intact");
    write_str(dir / "ref_src.txt", "referenced_payload_from_gen0");
    write_str(dir / "mid_edit.txt", "mid_edit_v0");
    write_str(dir / "g2_edit.txt", "g2_edit_v0");
    h.now_ns = t0;
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "salvage matrix gen 0");

    // Gen 1: edit mid_edit.txt (m1) and edit doc.txt (v1).
    write_str(dir / "mid_edit.txt", "mid_edit_v1_in_gen1");
    write_str(dir / "doc.txt", "doc_version_1_in_gen1");
    h.now_ns = t0 + 10'000'000'000LL;
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "salvage matrix gen 1");

    // Gen 2: edit g2_edit.txt (e2), rename ref_src.txt -> ref_moved.txt (H3 ref -> gen 0!).
    write_str(dir / "g2_edit.txt", "g2_edit_v2_in_gen2");
    fs::rename(dir / "ref_src.txt", dir / "ref_moved.txt");
    h.now_ns = t0 + 20'000'000'000LL;
    check(solid::snapshot_tree_with(arc, dir, opts, h).has_value(), "salvage matrix gen 2");

    // Inspect exact layout of intact archive for surgical corruption.
    const auto opened = solid::open_archive(arc);
    check(opened.has_value(), "open intact salvage test archive");
    if (!opened) {
        return;
    }
    const auto &idx = opened->index;
    const auto orig = read_str(arc);

    // 0. Sanity: intact history archive salvages cleanly with complete() == true.
    {
        const auto s = salvage_archive(arc, work / "s_intact_out", ExtractOptions{});
        check(s.has_value() && s->complete() && s->history && s->snapshot_generation == 2,
              "intact history archive salvages completely at snapshot 2");
        if (s) {
            check(read_str(work / "s_intact_out/doc.txt") == "doc_version_1_in_gen1" &&
                      read_str(work / "s_intact_out/ref_moved.txt") ==
                          "referenced_payload_from_gen0",
                  "intact salvage content matches latest snapshot");
        }
    }

    // 1. Corrupt gen 0 frame: verify & extract MUST fail on gen 0 and on H3 ref in gen 2.
    {
        std::string dmg = orig;
        const auto f0 = idx.frames[idx.generations[0].first_frame];
        dmg[static_cast<std::size_t>(f0.offset + f0.stored / 2)] ^= 0x55;
        const fs::path p = work / "s_dmg_g0_frame.sarc";
        write_str(p, dmg);
        check(!verify_archive(p).has_value(), "verify catches damaged gen 0 frame");
        check(!extract_archive(p, work / "s_dmg_g0_ex").has_value(),
              "extract catches damaged gen 0 frame referenced by H3 ref in gen 2");
    }

    // 2. Test (iv): Damaged latest version vs intact older version -> NO silent downgrade!
    // Corrupt gen 1's frame (holding doc.txt v1 & mid_edit.txt v1), keeping gen 1's SARCIDX2 +
    // SARCAUX2 intact!
    {
        std::string dmg = orig;
        const auto f1 = idx.frames[idx.generations[1].first_frame];
        dmg[static_cast<std::size_t>(f1.offset + f1.stored / 2)] ^= 0x33;
        const fs::path p = work / "s_dmg_g1_frame.sarc";
        write_str(p, dmg);

        const auto out_dir = work / "s_no_downgrade";
        const auto s = salvage_archive(p, out_dir, ExtractOptions{});
        check(s.has_value(), "salvage succeeds for intact files when gen 1 frame damaged");
        if (s) {
            check(!s->complete() && s->history && s->snapshot_generation == 2,
                  "salvage reports snapshot 2 incomplete");
            check(!fs::exists(out_dir / "doc.txt"),
                  "damaged latest doc.txt MUST NOT be silently replaced with gen 0 v0");
            check(read_str(out_dir / "g2_edit.txt") == "g2_edit_v2_in_gen2" &&
                      read_str(out_dir / "ref_moved.txt") == "referenced_payload_from_gen0",
                  "intact files from gen 0 and gen 2 are salvaged");
            bool found_doc_hint = false;
            for (const auto &l : s->lost) {
                if (l.path == "doc.txt" && l.reason.find("--salvage --at 0") != std::string::npos) {
                    found_doc_hint = true;
                }
            }
            check(
                found_doc_hint,
                "lost doc.txt explicitly points user to --salvage --at 0 for intact older version");
        }

        // Now explicitly recover gen 0 via --salvage --at 0!
        ExtractOptions eo0;
        eo0.at_generation = 0;
        const auto s0 = salvage_archive(p, work / "s_recover_at0", eo0);
        check(s0.has_value() && s0->snapshot_generation == 0, "--salvage --at 0 succeeds");
        check(read_str(work / "s_recover_at0/doc.txt") == "doc_version_0_intact",
              "--salvage --at 0 recovers intact gen 0 doc.txt");
    }

    // 3. Test (v) & (i): Destroy gen 1's SARCIDX2 + SARCAUX2 (leaving gen 1's SARCFTB2 + frame
    // intact!). Verifies:
    //   - gen 0 and gen 2 STILL get authoritative IDs 0 and 2 (no scan-order shift);
    //   - gen 1's SARCFTB2-only stored files (`mid_edit.txt` v1, `doc.txt` v1) STILL replay!;
    //   - `untouched.txt` (source gen 0 < gap gen 1, untouched in gen 2) IS individually listed in
    //     `possibly_stale`, making complete() == false;
    //   - `g2_edit.txt` & `ref_moved.txt` (updated in gen 2 > gap gen 1) are NOT in possibly_stale!
    {
        std::string dmg = orig;
        const auto &a1 = idx.additions[1];
        zero_range(dmg, a1.index_offset, a1.index_bytes + a1.aux_bytes + solid::footer_v2_bytes);
        const fs::path p = work / "s_mid_gap_ftb.sarc";
        write_str(p, dmg);

        const auto out_dir = work / "s_mid_gap_out";
        const auto s = salvage_archive(p, out_dir, ExtractOptions{});
        check(s.has_value(), "salvage with middle-gen missing index + intact SARCFTB2 succeeds");
        if (s) {
            check(!s->complete() && s->snapshot_generation == 2,
                  "middle gap salvage reports snapshot 2 and complete() == false");
            check(read_str(out_dir / "mid_edit.txt") == "mid_edit_v1_in_gen1" &&
                      read_str(out_dir / "doc.txt") == "doc_version_1_in_gen1",
                  "SARCFTB2-only gen 1 replays its intact stored files");
            check(read_str(out_dir / "g2_edit.txt") == "g2_edit_v2_in_gen2" &&
                      read_str(out_dir / "ref_moved.txt") == "referenced_payload_from_gen0" &&
                      read_str(out_dir / "untouched.txt") == "untouched_from_gen0_content",
                  "gen 0 and gen 2 files recovered");
            bool untouched_stale = false;
            bool g2_stale = false;
            bool ref_stale = false;
            bool mid_stale = false;
            for (const auto &st : s->possibly_stale) {
                if (st.path == "untouched.txt") {
                    untouched_stale = true;
                } else if (st.path == "g2_edit.txt") {
                    g2_stale = true;
                } else if (st.path == "ref_moved.txt") {
                    ref_stale = true;
                } else if (st.path == "mid_edit.txt") {
                    mid_stale = true;
                }
            }
            check(untouched_stale,
                  "pre-gap untouched.txt is individually marked in possibly_stale");
            check(!g2_stale && !ref_stale && !mid_stale,
                  "files written in/after gap gen 1 are NOT marked possibly_stale");
        }
    }

    // 4. Test (iii): Missing target SARCIDX2 (gen 0's SARCIDX2 + SARCAUX2 destroyed, even with
    // gen 0's SARCFTB2 intact!) -> H3 ref `ref_moved.txt` targeting (0, *) MUST be reported lost!
    {
        std::string dmg = orig;
        const auto &a0 = idx.additions[0];
        zero_range(dmg, a0.index_offset, a0.index_bytes + a0.aux_bytes + solid::footer_v2_bytes);
        const fs::path p = work / "s_missing_target_idx.sarc";
        write_str(p, dmg);

        const auto out_dir = work / "s_missing_target_out";
        const auto s = salvage_archive(p, out_dir, ExtractOptions{});
        check(s.has_value(), "salvage with missing gen 0 SARCIDX2 succeeds for remaining files");
        if (s) {
            check(!s->complete(), "missing target index -> incomplete");
            check(!fs::exists(out_dir / "ref_moved.txt"),
                  "H3 ref with missing target SARCIDX2 is NOT guessed or written");
            bool ref_lost = false;
            for (const auto &l : s->lost) {
                if (l.path == "ref_moved.txt" && l.reason.find("missing") != std::string::npos) {
                    ref_lost = true;
                }
            }
            check(ref_lost, "H3 ref with missing target SARCIDX2 reported in lost");
        }
    }

    // 5. Test (ii): Orphaned SARCIDX2 with undeterminable gen ID (no front tables, destroy gen 2's
    // SARCAUX2 + footer so gen 2's SARCIDX2 has NO SARCAUX2, NO SARCFTB2, and NO later before[]!).
    {
        const fs::path noftb_arc = work / "s_noftb.sarc";
        const fs::path d2 = work / "s_noftb_dir";
        auto nopts = base_snap(false);
        write_str(d2 / "base.txt", "base content");
        h.now_ns = t0;
        check(solid::snapshot_tree_with(noftb_arc, d2, nopts, h).has_value(), "noftb gen 0");
        write_str(d2 / "orphan_only.txt", "from gen 1 whose aux will be destroyed");
        h.now_ns = t0 + 10'000'000'000LL;
        check(solid::snapshot_tree_with(noftb_arc, d2, nopts, h).has_value(), "noftb gen 1");

        const auto o2 = solid::open_archive(noftb_arc);
        check(o2.has_value(), "open noftb archive");
        if (o2) {
            std::string dmg = read_str(noftb_arc);
            const auto &a1 = o2->index.additions[1];
            // Destroy ONLY gen 1's SARCAUX2 and footer; leave gen 1's SARCIDX2 intact!
            zero_range(dmg, a1.aux_offset, a1.aux_bytes + solid::footer_v2_bytes);
            const fs::path p = work / "s_orphan_idx.sarc";
            write_str(p, dmg);

            const auto out_dir = work / "s_orphan_out";
            const auto s = salvage_archive(p, out_dir, ExtractOptions{});
            check(s.has_value(), "salvage succeeds for gen 0 while skipping orphaned gen 1 index");
            if (s) {
                check(!s->complete() && s->snapshot_generation == 0 && s->tail_uncertain,
                      "orphaned SARCIDX2: salvaged gen 0, tail_uncertain == true, incomplete");
                check(!s->undetermined_records.empty(),
                      "orphaned SARCIDX2 reported in undetermined_records");
                check(read_str(out_dir / "base.txt") == "base content" &&
                          !fs::exists(out_dir / "orphan_only.txt"),
                      "orphaned SARCIDX2 did NOT participate in history replay");
            }
        }
    }

    // 6. Test (vi): Truncated tail (cut off gen 2 completely mid-addition).
    {
        const auto cut = static_cast<std::size_t>(idx.generations[2].record_offset + 12);
        std::string trunc = orig.substr(0, cut);
        const fs::path p = work / "s_truncated_tail.sarc";
        write_str(p, trunc);
        const auto s = salvage_archive(p, work / "s_trunc_out", ExtractOptions{});
        check(s.has_value(), "salvage of truncated tail archive succeeds");
        if (s) {
            check(s->history && s->snapshot_generation == 1 && s->tail_uncertain && !s->complete(),
                  "truncated tail reports recovered snapshot 1 and tail_uncertain == true");
        }
    }
}

void test_recovery_volumes_encryption_and_interruption(const fs::path &work) {
    // 1. Recovery x History (unencrypted features = 0x03) + byte-exact repair!
    {
        const fs::path dir = work / "rec_dir";
        const fs::path arc = work / "rec_hist.sarc";
        auto opts = base_snap(true);
        opts.pack.recovery = Recovery{Recovery::Kind::percent, 10};
        write_str(dir / "a.txt", std::string(4096, 'A'));
        check(snapshot_tree(arc, dir, opts).has_value(), "rec hist gen 0");
        fs::rename(dir / "a.txt", dir / "a_moved.txt");
        write_str(dir / "b.txt", std::string(4096, 'B'));
        check(snapshot_tree(arc, dir, opts).has_value(), "rec hist gen 1");

        const auto orig = read_str(arc);
        // Corrupt bytes in both gen 0 and gen 1!
        std::string dmg = orig;
        dmg[100] ^= 0x7f;
        dmg[orig.size() / 2] ^= 0x7f;
        const fs::path dmg_path = work / "rec_hist_dmg.sarc";
        const fs::path rep_path = work / "rec_hist_repaired.sarc";
        write_str(dmg_path, dmg);

        const auto rep = repair_archive(dmg_path, rep_path);
        check(rep.has_value() && rep->damaged_bytes > 0, "repair unencrypted history archive");
        check(read_str(rep_path) == orig, "repaired history archive is byte-exact to original");
        check(verify_archive(rep_path).has_value(), "repaired history archive verifies");
    }

    // 2. Volumes x History: old volumes untouched on snapshot, missing-volume repair (1v), and
    //    missing-volume salvage without recovery (no silent downgrade).
    {
        const fs::path dir = work / "vol_dir";
        const fs::path arc = work / "vol_hist.sarc";
        auto opts = base_snap(true);
        opts.pack.volume_size = 65536;
        opts.pack.recovery = Recovery{Recovery::Kind::volumes, 1};

        // Write incompressible-ish payload (~90 KiB) so gen 0 spans 2+ volumes!
        std::string noise0(90'000, '\0');
        std::uint64_t rng = 12345;
        for (auto &c : noise0) {
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            c = static_cast<char>(rng >> 56);
        }
        write_str(dir / "big.bin", noise0);
        const auto s0 = snapshot_tree(arc, dir, opts);
        check(s0.has_value() && s0->added.volumes >= 2, "vol hist gen 0 spans >= 2 volumes");
        const auto v1_before = read_str(volume_path(arc, 1));
        const auto v2_before = read_str(volume_path(arc, 2));

        write_str(dir / "small.txt", "added in gen 1");
        const auto s1 = snapshot_tree(arc, dir, opts);
        check(s1.has_value(), "vol hist gen 1 appends new volume(s)");
        check(read_str(volume_path(arc, 1)) == v1_before &&
                  read_str(volume_path(arc, 2)) == v2_before,
              "volume history snapshot leaves old volumes byte-for-byte unchanged");

        // Delete volume 1 and repair into a new folder!
        const fs::path lost_vol1 = volume_path(arc, 1);
        fs::remove(lost_vol1);
        const fs::path rep_dir = work / "vol_repaired";
        const auto rep = repair_archive(volume_path(arc, 2), rep_dir);
        check(rep.has_value() && !rep->volumes.empty(), "missing volume 1 repaired");
        check(read_str(rep_dir / lost_vol1.filename()) == v1_before,
              "repaired volume 1 is byte-exact to deleted original");

        // Missing-volume salvage without recovery:
        // (a) Make gen 1 span >= 2 volumes (write 90 KiB) and delete its last volume ->
        //     end_missing == true, tail_uncertain == true, complete() == false;
        // (b) Also delete volume 1 (holding gen 0 data referenced by an H3 ref in gen 1) ->
        //     missing_volumes == {1}, H3 ref reported lost without silent downgrade!
        const fs::path vno = work / "vol_norec.sarc";
        auto opts_nr = base_snap(true);
        opts_nr.pack.volume_size = 65536;
        check(snapshot_tree(vno, dir, opts_nr).has_value(), "vol no-rec gen 0");
        std::string noise1(90'000, '\0');
        for (auto &c : noise1) {
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            c = static_cast<char>(rng >> 56);
        }
        write_str(dir / "gen1_big.bin", noise1);
        fs::rename(dir / "big.bin", dir / "big_moved.bin"); // H3 ref -> gen 0 (vol 1-2)!
        check(snapshot_tree(vno, dir, opts_nr).has_value(), "vol no-rec gen 1");
        const auto vd = describe_archive(volume_path(vno, 1));
        check(vd.has_value() && vd->volumes >= 4, "vol no-rec has >= 4 volumes");
        if (vd && vd->volumes >= 4) {
            const auto last_v = volume_path(vno, vd->volumes);
            const auto last_saved = read_str(last_v);
            fs::remove(last_v); // cuts gen 1 mid-addition!
            const auto salv =
                salvage_archive(volume_path(vno, 1), work / "vol_salv_end", ExtractOptions{});
            check(salv.has_value() && !salv->complete() && salv->tail_uncertain &&
                      salv->end_missing,
                  "missing last volume mid-addition reports end_missing & tail_uncertain");
            // Restore last volume and delete volume 1 (contains gen 0 big.bin referenced by gen
            // 1!).
            write_str(last_v, last_saved);
            fs::remove(volume_path(vno, 1));
            const auto salv2 =
                salvage_archive(volume_path(vno, 2), work / "vol_salv_v1", ExtractOptions{});
            check(salv2.has_value() && !salv2->complete() &&
                      salv2->missing_volumes == std::vector<std::uint32_t>{1},
                  "missing volume 1 reported in missing_volumes");
            if (salv2) {
                check(!fs::exists(work / "vol_salv_v1/big_moved.bin"),
                      "H3 ref targeting missing volume 1 is not written");
                bool lost_ref = false;
                for (const auto &l : salv2->lost) {
                    if (l.path == "big_moved.bin") {
                        lost_ref = true;
                    }
                }
                check(lost_ref, "H3 ref targeting missing volume 1 is reported in lost");
            }
        }
    }

    // 3. Encrypted x History: passwordless repair + password salvage (no silent downgrade!).
    {
        const fs::path dir = work / "enc_dir";
        const fs::path arc = work / "enc_hist_rec.sarc";
        auto opts = base_snap(true);
        opts.pack.password = "pw-hist-combo";
        opts.pack.recovery = Recovery{Recovery::Kind::percent, 10};

        write_str(dir / "k.txt", std::string(4096, 'K'));
        check(snapshot_tree(arc, dir, opts).has_value(), "enc+rec hist gen 0");
        write_str(dir / "k.txt", std::string(4096, 'M'));
        write_str(dir / "keep.txt", "survives");
        check(snapshot_tree(arc, dir, opts).has_value(), "enc+rec hist gen 1");

        const auto orig = read_str(arc);
        // Passwordless repair of damaged outer ciphertext!
        std::string dmg = orig;
        dmg[256] ^= 0xaa;
        const fs::path dmg_p = work / "enc_dmg.sarc";
        const fs::path rep_p = work / "enc_rep.sarc";
        write_str(dmg_p, dmg);
        const auto rep = repair_archive(dmg_p, rep_p); // NO password!
        check(rep.has_value() && rep->encrypted && !rep->contents_checked,
              "passwordless repair of encrypted history archive succeeds");
        check(read_str(rep_p) == orig, "repaired encrypted history archive byte-exact");

        // Password salvage of encrypted history archive with corrupted gen 1 segment!
        const fs::path enc_nr = work / "enc_norec.sarc";
        auto onr = base_snap(true);
        onr.pack.password = "pw-hist-combo";
        write_str(dir / "k.txt", "gen0_k_val");
        fs::remove(dir / "keep.txt");
        check(snapshot_tree(enc_nr, dir, onr).has_value(), "enc no-rec gen 0");
        write_str(dir / "k.txt", "gen1_k_val");
        write_str(dir / "keep.txt", "gen1_keep_val");
        check(snapshot_tree(enc_nr, dir, onr).has_value(), "enc no-rec gen 1");

        auto enc_bytes = read_str(enc_nr);
        // (a) Truncate last 32 bytes (outer end mark damaged, gen 1 encrypted block still intact):
        {
            auto enc_32 = enc_bytes.substr(0, enc_bytes.size() - 32);
            const fs::path enc_trunc = work / "enc_trunc_32.sarc";
            write_str(enc_trunc, enc_32);
            ExtractOptions eo;
            eo.password = "pw-hist-combo";
            const auto es = salvage_archive(enc_trunc, work / "enc_salv_32", eo);
            check(es.has_value() && es->encrypted && es->history && !es->complete() &&
                      es->snapshot_generation == 1,
                  "encrypted salvage with damaged outer end mark recovers snapshot 1 & marks "
                  "incomplete");
            if (es) {
                check(read_str(work / "enc_salv_32/k.txt") == "gen1_k_val",
                      "encrypted salvage snapshot 1 recovers gen1_k_val");
            }
        }
        // (b) Truncate last 260 bytes (destroys gen 1 encrypted block & tail completely):
        {
            auto enc_260 = enc_bytes.substr(0, enc_bytes.size() - 260);
            const fs::path enc_trunc = work / "enc_trunc_260.sarc";
            write_str(enc_trunc, enc_260);
            ExtractOptions eo;
            eo.password = "pw-hist-combo";
            const auto es = salvage_archive(enc_trunc, work / "enc_salv_260", eo);
            check(es.has_value() && es->encrypted && es->history && !es->complete() &&
                      es->snapshot_generation == 0 && es->tail_uncertain,
                  "encrypted salvage with destroyed gen 1 block recovers snapshot 0 & marks "
                  "tail_uncertain");
            if (es) {
                check(read_str(work / "enc_salv_260/k.txt") == "gen0_k_val",
                      "encrypted salvage snapshot 0 recovers gen0_k_val");
            }
        }
    }

    // 4. Interrupted snapshot + recover_append returns archive to exact previous snapshot.
    {
        const fs::path dir = work / "int_dir";
        const fs::path arc = work / "int_hist.sarc";
        auto opts = base_snap(false);
        write_str(dir / "f.txt", "snap0");
        check(snapshot_tree(arc, dir, opts).has_value(), "interrupt gen 0");
        write_str(dir / "f.txt", "snap1");
        const auto s1 = snapshot_tree(arc, dir, opts);
        check(s1.has_value() && s1->undo.has_value(), "interrupt gen 1");
        const auto exact_g1 = read_str(arc);

        // Simulate crash mid-snapshot: write valid marker for gen 1 + append partial garbage bytes.
        const solid::AppendMarker mk{s1->undo->archive, s1->undo->new_bytes,
                                     s1->undo->new_fingerprint, 0};
        check(solid::write_marker(solid::marker_path(arc), mk).has_value(),
              "write simulated crash marker");
        {
            std::ofstream out(arc, std::ios::binary | std::ios::app);
            out.write("PARTIAL_CRASH_BYTES_1234567890", 30);
        }
        // Reader still sees gen 1 intact (with unfinished_bytes == 30).
        const auto d = describe_archive(arc);
        check(d.has_value() && d->history && d->generations.size() == 2 &&
                  d->unfinished_bytes == 30,
              "interrupted history archive still reads as gen 1");
        // recover_append cuts back cleanly to exact gen 1 bytes.
        const auto rec = recover_append(arc);
        check(rec.has_value() && rec->action == RecoverSummary::Action::cut_back &&
                  rec->removed_bytes == 30,
              "recover_append cuts back interrupted snapshot");
        check(read_str(arc) == exact_g1, "recovered history archive byte-exact to gen 1");
        check(verify_archive(arc).has_value(), "recovered history archive verifies");
    }

    // 5. In-memory fuzz mutation sweep over a multi-gen history archive (0 crashes/aborts).
    {
        const fs::path dir = work / "fuzz_dir";
        const fs::path arc = work / "fuzz_seed.sarc";
        auto opts = base_snap(true);
        write_str(dir / "a.txt", "fuzz seed a");
        check(snapshot_tree(arc, dir, opts).has_value(), "fuzz seed gen 0");
        fs::rename(dir / "a.txt", dir / "b.txt");
        write_str(dir / "c.txt", "fuzz seed c");
        check(snapshot_tree(arc, dir, opts).has_value(), "fuzz seed gen 1");

        const auto raw_str = read_str(arc);
        std::vector<std::byte> seed(raw_str.size());
        std::transform(raw_str.begin(), raw_str.end(), seed.begin(),
                       [](char c) { return static_cast<std::byte>(c); });
        std::uint64_t rng = 0xfeedfacecafebeefULL;
        for (int iter = 0; iter < 500; ++iter) {
            auto mut = seed;
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            const std::size_t pos = static_cast<std::size_t>(rng % mut.size());
            if ((iter % 5) == 0) {
                mut.resize(pos);
            } else {
                mut[pos] ^= static_cast<std::byte>((rng >> 48) | 1U);
            }
            if (auto opened = solid::open_archive_bytes(mut)) {
                (void)solid::visit_archive(
                    *opened,
                    [](const solid::Entry &, std::span<const std::byte>,
                       solid::Piece) -> std::expected<void, seedarc::Error> { return {}; },
                    {});
            }
            auto raw_file = solid::bytes_without_index(mut);
            (void)solid::plan_salvage(raw_file, {}, std::uint64_t{1} << 20);
        }
        check(true, "500 random history archive mutations survived with 0 crashes");
    }
}
} // namespace

int main(int argc, char *argv[]) {
    try {
        const fs::path work = argc > 1 ? fs::path{argv[1]}
                                       : fs::temp_directory_path() / "seedarc-history-salvage-test";
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::create_directories(work);

        test_corrupt_gen0_and_salvage_matrix(work);
        test_recovery_volumes_encryption_and_interruption(work);

        fs::remove_all(work, ec);
        if (failures == 0) {
            std::cout << "solid_history_salvage_tests: all passed\n";
            return 0;
        }
        std::cerr << "solid_history_salvage_tests: " << failures << " failure(s)\n";
        return 1;
    } catch (const std::exception &e) {
        std::cerr << "solid_history_salvage_tests: exception: " << e.what() << '\n';
        return 1;
    }
}
