// SPDX-License-Identifier: GPL-3.0-or-later
// Recovery data (ADR-0033): within what it promises every damage is repaired to the same bytes,
// wherever it falls; beyond that a repair refuses and writes nothing; whatever else is done with an
// archive leaves the recovery data valid.
#include "filesystem/safe_output_internal.hpp"
#include "solid/pack.hpp"
#include "solid/recovery.hpp"
#include "solid/repair.hpp"
#include "solid/volumes.hpp"
#include "solid_test_support.hpp"

#include <chrono>
#include <thread>

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using seedarc::experimental::internal::ScopedWriteFaults;
using seedarc::experimental::internal::WriteFaults;
using Files = std::map<std::string, std::vector<char>>;
using Kind = Recovery::Kind;
constexpr const char *recipe = "solid/zstd-1/g1-r0/frame-16MiB";
constexpr std::uint64_t least = min_volume_bytes;

PackOptions with(std::optional<Recovery> recovery,
                 std::optional<std::uint64_t> volume_size = std::nullopt) {
    auto o = pack_options(recipe, 1);
    o.format = 2;
    o.front_tables = true;
    o.recovery = recovery;
    o.volume_size = volume_size;
    return o;
}
constexpr Recovery percent(std::uint16_t n) { return {Kind::percent, n}; }
constexpr Recovery volumes(std::uint16_t n) { return {Kind::volumes, n}; }

template <class T> std::string message(const std::expected<T, seedarc::Error> &r) {
    return r ? "success" : r.error().message;
}
template <class T>
bool ok(const std::expected<T, seedarc::Error> &r, const std::string &description) {
    check(r.has_value(), description + " (got " + message(r) + ")");
    return r.has_value();
}

// Waits up to five seconds for another program (a virus scanner) that still has a file open. A file
// this test itself left open stays, and the last try throws.
void remove_tree(const fs::path &dir) {
    std::error_code ec;
    for (int n = 0; n < 50; ++n) {
        fs::remove_all(dir, ec);
        if (!ec) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    fs::remove_all(dir);
}

Files contents(const fs::path &dir) {
    Files out;
    for (const auto &e : fs::directory_iterator{dir}) {
        const auto name = e.path().filename().string();
        const bool scanner = name.ends_with(".tmp") && !name.starts_with(".seedarc-");
        if (e.is_regular_file() && !scanner) {
            out[name] = read_all(e.path());
        }
    }
    return out;
}

std::span<const std::byte> bytes_of(const std::vector<char> &v) {
    return std::as_bytes(std::span{v});
}
// The whole archive as a repair in memory gives it back.
std::expected<std::vector<char>, seedarc::Error> mend(const std::vector<char> &damaged) {
    auto in = solid::bytes_without_index(bytes_of(damaged));
    auto m = solid::Mended::make(in, {}, {});
    if (!m) {
        return std::unexpected(m.error());
    }
    const auto all = m->read(0, m->size());
    if (!all) {
        return std::unexpected(all.error());
    }
    std::vector<char> out(all->size());
    std::ranges::transform(*all, out.begin(), [](std::byte b) { return static_cast<char>(b); });
    return out;
}
void spoil(std::vector<char> &bytes, std::uint64_t from, std::uint64_t size) {
    for (auto i = from; i < std::min<std::uint64_t>(from + size, bytes.size()); ++i) {
        bytes[static_cast<std::size_t>(i)] ^= 0x5a;
    }
}
std::vector<solid::RecoveryLayout> layouts(const std::vector<char> &archive) {
    std::vector<solid::RecoveryLayout> out;
    const auto a = solid::open_archive_bytes(bytes_of(archive));
    for (std::size_t g = 0; a && g < a->index.additions.size(); ++g) {
        if (const auto l = solid::layout_of(a->index, g);
            l && a->index.additions[g].recovery_bytes != 0) {
            out.push_back(*l);
        }
    }
    return out;
}

// What the layout promises, by counting blocks: any m * rows blocks in a row, and any n volumes.
void layout_tests() {
    for (const std::uint64_t length : {1ULL, 4096ULL, 4097ULL, 20'000ULL, 1'000'000ULL,
                                       16'777'215ULL, 16'777'216ULL, 700'000'000ULL, 1ULL << 40}) {
        for (const std::uint16_t p : std::initializer_list<std::uint16_t>{1, 5, 37, 100}) {
            const auto l = solid::recovery_layout({Kind::percent, p, 0}, 77, length);
            check(l && l->k + l->m <= 256 && l->m >= std::min(2U, l->k) && l->copies == 2 &&
                      l->data_blocks() <= (1U << 20) && l->plausible_block() &&
                      l->footer_at() == l->start + l->length + l->segment_bytes() &&
                      l->table_at(1) + l->table_bytes() == l->footer_at(),
                  "recovery layout: percent " + std::to_string(p) + " of " +
                      std::to_string(length));
        }
    }
    for (const std::uint64_t length : {500ULL, 30'000ULL, 200'000ULL, 900'000ULL}) {
        for (const std::uint16_t n : std::initializer_list<std::uint16_t>{1, 2, 3}) {
            for (const std::uint64_t size : {least, least + 4099, 3 * least}) {
                const auto l = solid::recovery_layout({Kind::volumes, n, size}, 0, length);
                if (!l) {
                    check(false, "recovery layout: volumes");
                    continue;
                }
                const auto room = size - solid::volume_head_bytes;
                // Wherever the addition starts in a volume, any n volumes in a row or apart.
                bool enough = true;
                for (std::uint64_t shift = 0; shift < room; shift += 4095) {
                    const auto total = shift + l->footer_at() + solid::footer_v2_bytes;
                    const auto count = (total + room - 1) / room;
                    std::vector<std::vector<std::uint32_t>> lost(
                        static_cast<std::size_t>(count), std::vector<std::uint32_t>(l->rows));
                    for (std::uint64_t i = 0; i < l->blocks(); ++i) {
                        const auto from = shift + l->block_at(i);
                        const auto x =
                            i < l->data_blocks() ? i % l->rows : (i - l->data_blocks()) % l->rows;
                        for (auto v = from / room; v <= (from + l->bytes_of(i) - 1) / room; ++v) {
                            ++lost[static_cast<std::size_t>(v)][static_cast<std::size_t>(x)];
                        }
                    }
                    for (std::uint32_t x = 0; x < l->rows; ++x) {
                        std::vector<std::uint32_t> each;
                        for (const auto &v : lost) {
                            each.push_back(v[x]);
                        }
                        std::ranges::sort(each, std::greater<>{});
                        std::uint32_t worst = 0;
                        for (std::size_t v = 0; v < std::min<std::size_t>(n, each.size()); ++v) {
                            worst += each[v];
                        }
                        enough = enough && worst <= l->m;
                    }
                    // And one table is left.
                    std::set<std::uint64_t> hit;
                    std::uint32_t apart = 0;
                    for (std::uint32_t c = 0; c < l->copies; ++c) {
                        const auto from = (shift + l->table_at(c)) / room;
                        const auto to = (shift + l->table_at(c) + l->table_bytes() - 1) / room;
                        const bool shared = hit.contains(from) || hit.contains(to);
                        hit.insert(from);
                        hit.insert(to);
                        apart += shared ? 0U : 1U;
                    }
                    enough = enough && apart > n;
                }
                check(enough, "recovery layout: any " + std::to_string(n) + " volumes of " +
                                  std::to_string(size) + " for " + std::to_string(length));
            }
        }
    }
    check(!solid::recovery_layout({Kind::percent, 0, 0}, 0, 10) &&
              !solid::recovery_layout({Kind::percent, 101, 0}, 0, 10) &&
              !solid::recovery_layout({Kind::volumes, 1, least - 1}, 0, 10) &&
              !solid::recovery_layout({Kind::percent, 5, 0}, 0, 0) &&
              !solid::recovery_layout({Kind::percent, 5, 0}, 0, (1ULL << 50) + 1),
          "recovery layout: refuses what cannot be");
}

struct Sample {
    fs::path plain, one, two; // without, with 10%, appended to with another 10%
    std::vector<char> bytes;  // of `two`
};
Sample make_sample(const fs::path &work) {
    make_tree(work / "in");
    write_all(work / "in" / "big.bin", noise(300'000, 3));
    write_all(work / "more" / "later.bin", noise(150'000, 4));
    Sample s{work / "plain.sarc", work / "one.sarc", work / "two.sarc", {}};
    ok(pack_tree(work / "in", s.plain, with({})), "recovery: pack without");
    ok(pack_tree(work / "in", s.one, with(percent(10))), "recovery: pack with");
    ok(append_tree(s.one, work / "more", s.two, with({})), "recovery: append");
    s.bytes = read_all(s.two);
    return s;
}

void same_archive_tests(const fs::path &work, const Sample &s) {
    const auto out = [&](const char *name) { return work / name; };
    const auto d = describe_archive(s.two);
    check(d && d->generations.size() == 2 && d->generations[0].recovery == percent(10) &&
              d->generations[1].recovery == percent(10) && d->generations[1].recovery_bytes != 0,
          "recovery: an append keeps the setting");
    const auto p = describe_archive(s.plain), q = describe_archive(s.one);
    check(p && q && p->generations[0].recovery == Recovery{} &&
              p->generations[0].recovery_bytes == 0 && q->generations[0].recovery_bytes != 0 &&
              q->archive_bytes - q->generations[0].recovery_bytes - p->archive_bytes < 64 &&
              p->generations[0].content_fingerprint == q->generations[0].content_fingerprint,
          "recovery: only the segment and its item more, the same content");
    const auto v = verify_archive(s.two);
    check(v && v->recovery_bytes != 0, "recovery: verify counts it");

    GenerationsOptions g;
    g.recovery = percent(10);
    ok(protect_archive(s.plain, out("protected.sarc"), g), "recovery: protect");
    check(read_all(out("protected.sarc")) == read_all(s.one),
          "recovery: protecting gives the bytes of packing with it");
    g.recovery = Recovery{};
    ok(protect_archive(s.one, out("off.sarc"), g), "recovery: protect off");
    check(read_all(out("off.sarc")) == read_all(s.plain),
          "recovery: taking it out gives the bytes of packing without");
    ok(strip_archive(s.one, out("strip1.sarc"), {}), "recovery: strip with");
    ok(strip_archive(s.plain, out("strip2.sarc"), {}), "recovery: strip without");
    check(read_all(out("strip1.sarc")) == read_all(out("strip2.sarc")), "recovery: stripped alike");

    // Every other command leaves it valid.
    const std::uint32_t second[] = {1};
    ok(split_archive(s.two, second, out("split.sarc"), {}), "recovery: split");
    const fs::path parts[] = {s.one, out("split.sarc")};
    ok(splice_archives(parts, out("splice.sarc"), {}), "recovery: splice");
    const std::string gone[] = {"later.bin", "a/x.txt"};
    ok(remove_from_archive(s.two, std::span{gone}.subspan(1), out("remove.sarc"), {}),
       "recovery: remove");
    ok(consolidate_archive(s.two, out("whole.sarc"), with({})), "recovery: consolidate");
    fs::copy_file(s.one, out("in_place.sarc"));
    ok(append_in_place(out("in_place.sarc"), std::vector{work / "more"}, with({})),
       "recovery: append in place");
    check(read_all(out("in_place.sarc")) == s.bytes, "recovery: appended in place, the same bytes");
    for (const auto *name : {"split.sarc", "splice.sarc", "remove.sarc", "whole.sarc"}) {
        const auto done = verify_archive(out(name));
        check(done && done->recovery_bytes != 0,
              std::string{"recovery: valid after "} + name + " (" + message(done) + ")");
        auto bytes = read_all(out(name));
        const auto whole = bytes;
        spoil(bytes, 1000, 3000);
        const auto r = mend(bytes);
        check(r && *r == whole, std::string{"recovery: repairs after "} + name);
    }
    // An empty archive, and one smaller than a block.
    fs::create_directories(work / "nothing");
    auto empty = with(percent(5));
    empty.allow_empty = true;
    ok(pack_tree(work / "nothing", out("empty.sarc"), empty), "recovery: an empty archive");
    write_all(work / "tiny" / "t", {'t'});
    ok(pack_tree(work / "tiny", out("tiny.sarc"), with(percent(5))), "recovery: a tiny archive");
    for (const auto *name : {"empty.sarc", "tiny.sarc"}) {
        const auto whole = read_all(out(name));
        for (std::size_t i = 0; i < whole.size(); i += 5) {
            auto bytes = whole;
            bytes[i] ^= 1;
            const auto r = mend(bytes);
            if (!r || *r != whole) {
                check(false, std::string{"recovery: repairs any byte of "} + name + " at " +
                                 std::to_string(i) + " (" + message(r) + ")");
                break;
            }
        }
    }
    // Refusals.
    auto old = with(percent(5));
    old.format = 1;
    old.front_tables.reset();
    check_code(pack_tree(work / "in", out("no.sarc"), old), ErrorCode::invalid_argument,
               "recovery: not in format version 1");
    check_code(pack_tree(work / "in", out("no.sarc"), with(volumes(2))),
               ErrorCode::invalid_argument, "recovery: volumes only in volumes");
    check_code(pack_tree(work / "in", out("no.sarc"), with(percent(101))),
               ErrorCode::invalid_argument, "recovery: more than everything");
    check(!fs::exists(out("no.sarc")), "recovery: a refusal writes nothing");
}

void mend_tests(const Sample &s) {
    const auto l = layouts(s.bytes);
    check(l.size() == 2, "mend: two segments");
    if (l.size() != 2) {
        return;
    }
    const auto whole = mend(s.bytes);
    check(whole && *whole == s.bytes, "mend: a whole archive stays as it is");
    // As much in a row as is promised, everywhere.
    for (const auto &x : l) {
        const auto most = (std::uint64_t{x.m} * x.rows - 1) * x.block + 1;
        bool good = true;
        for (auto at = x.start; at < x.footer_at() + 44; at += 1999) {
            auto bytes = s.bytes;
            spoil(bytes, at, std::min(most, x.footer_at() + 44 - at));
            const auto r = mend(bytes);
            if (!r || *r != s.bytes) {
                check(false,
                      "mend: a run of damage at " + std::to_string(at) + " (" + message(r) + ")");
                good = false;
                break;
            }
        }
        (void)good;
        // One block more in one column.
        auto bytes = s.bytes;
        for (std::uint32_t slice = 0; slice <= x.m; ++slice) {
            spoil(bytes, x.start + std::uint64_t{slice} * x.rows * x.block, 1);
        }
        const auto r = mend(bytes);
        check(!r && r.error().code == ErrorCode::integrity_error &&
                  r.error().message.contains("salvage"),
              "mend: one too many is refused (" + message(r) + ")");
    }
    // Every byte of the recovery data and of what is around it.
    const auto &x = l.back();
    for (auto at = x.start + x.length - 200; at < s.bytes.size(); at += 3) {
        auto bytes = s.bytes;
        bytes[static_cast<std::size_t>(at)] =
            static_cast<char>(~bytes[static_cast<std::size_t>(at)]);
        const auto r = mend(bytes);
        if (!r || *r != s.bytes) {
            check(false, "mend: a wrong byte at " + std::to_string(at) + " (" + message(r) + ")");
            break;
        }
    }
    // Several blocks at random, as many in a column as can be.
    std::uint64_t seed = 99;
    const auto next = [&](std::uint64_t n) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        return (seed >> 33) % n;
    };
    for (int round = 0; round < 60; ++round) {
        auto bytes = s.bytes;
        for (const auto &y : l) {
            for (std::uint32_t column = 0; column < y.rows; ++column) {
                std::set<std::uint64_t> slices;
                for (std::uint32_t i = 0; i < y.m; ++i) {
                    slices.insert(next(y.k + y.m));
                }
                for (const auto slice : slices) {
                    const auto i = slice < y.k ? slice * y.rows + column
                                               : y.data_blocks() + (slice - y.k) * y.rows + column;
                    if (slice >= y.k || i < y.data_blocks()) {
                        spoil(bytes, y.block_at(i) + next(y.bytes_of(i)), 1);
                    }
                }
            }
            spoil(bytes, y.table_at(static_cast<std::uint32_t>(next(2))) + next(y.table_bytes()),
                  1);
        }
        const auto r = mend(bytes);
        if (!r || *r != s.bytes) {
            check(false, "mend: random blocks (" + message(r) + ")");
            break;
        }
    }
    // Cut short; and with something behind.
    for (const std::uint64_t less : {1ULL, 44ULL, 45ULL, 2000ULL, 9000ULL}) {
        auto bytes = s.bytes;
        bytes.resize(bytes.size() - static_cast<std::size_t>(less));
        const auto r = mend(bytes);
        check(r && *r == s.bytes, "mend: cut short by " + std::to_string(less));
    }
    for (const char c : {'\0', 'x'}) {
        auto bytes = s.bytes;
        bytes.resize(bytes.size() + 5000, c);
        const auto r = mend(bytes);
        check(r && *r == s.bytes, "mend: something behind the archive is left out");
    }
    // Anything at all in the tables neither crashes nor gives other bytes.
    for (int round = 0; round < 400; ++round) {
        auto bytes = s.bytes;
        for (std::uint32_t copy = 0; copy < x.copies; ++copy) {
            for (int i = 0; i < 3; ++i) {
                bytes[static_cast<std::size_t>(x.table_at(copy) + next(120))] =
                    static_cast<char>(next(256));
            }
        }
        const auto r = mend(bytes);
        if (r && *r != s.bytes) {
            // Without a table the last addition is taken as it is, tables damaged and all.
            auto file = solid::open_archive_bytes(bytes_of(*r));
            check(!file || !solid::check_recovery_data(*file, {}),
                  "mend: a lying table is not taken for a good one");
        }
    }
}

void file_tests(const fs::path &work, const Sample &s) {
    const auto damaged = work / "damaged.sarc", fixed = work / "fixed" / "a.sarc";
    fs::create_directories(work / "fixed");
    const auto intact = repair_archive(s.two, fixed);
    check(intact && intact->intact() && intact->written == 0 && contents(work / "fixed").empty(),
          "repair: a whole archive writes nothing (" + message(intact) + ")");
    auto bytes = s.bytes;
    spoil(bytes, 0, 5000);
    spoil(bytes, bytes.size() - 44, 44);
    write_all(damaged, bytes);
    check(!verify_archive(damaged), "repair: the sample is damaged");
    const auto could = check_repair(damaged);
    check(could && !could->intact() && could->damaged_bytes != 0 && could->written == 0,
          "repair: the check says it can (" + message(could) + ")");
    const auto r = repair_archive(damaged, fixed, {4, {}, {}});
    check(r && r->written == 1 && read_all(fixed) == s.bytes,
          "repair: a file (" + message(r) + ")");
    check(read_all(damaged) == bytes, "repair: the damaged archive is not touched");
    check_code(repair_archive(damaged, fixed), ErrorCode::output_conflict,
               "repair: nothing is overwritten");
    check_code(repair_archive(s.plain, work / "fixed" / "p.sarc"), ErrorCode::invalid_argument,
               "repair: no recovery data");
    ok(pack_tree(work / "in", work / "v1.sarc", pack_options(recipe, 1)), "repair: version 1");
    check_code(repair_archive(work / "v1.sarc", work / "fixed" / "p.sarc"),
               ErrorCode::invalid_argument, "repair: not format version 1");

    // An addition behind without recovery data is kept when it is whole, and refused damaged.
    ok(append_tree(s.one, work / "more", work / "mixed.sarc", with(Recovery{})),
       "repair: an append without recovery data");
    const auto mixed = read_all(work / "mixed.sarc");
    bytes = mixed;
    spoil(bytes, 2000, 100);
    write_all(damaged, bytes);
    fs::remove(fixed);
    const auto m = repair_archive(damaged, fixed);
    check(m && m->unprotected == 1 && read_all(fixed) == mixed,
          "repair: keeps what has no recovery data (" + message(m) + ")");
    spoil(bytes, bytes.size() - 100'000, 10);
    write_all(damaged, bytes);
    fs::remove(fixed);
    check_code(repair_archive(damaged, fixed), ErrorCode::integrity_error,
               "repair: damage without recovery data");
    check(contents(work / "fixed").empty(), "repair: a refusal writes nothing");

    // Every kind of failure while writing leaves nothing.
    bytes = s.bytes;
    spoil(bytes, 3000, 5000);
    write_all(damaged, bytes);
    std::size_t failed = 0;
    for (std::uint64_t at = 0; at < s.bytes.size(); at += 50'021) {
        WriteFaults f;
        f.fail_write_at = at;
        const ScopedWriteFaults scoped{f};
        if (repair_archive(damaged, fixed)) {
            fs::remove(fixed);
        } else {
            ++failed;
        }
        check(contents(work / "fixed").empty(), "repair: a failed write leaves nothing");
    }
    check(failed > 0, "repair: writes fail");
    for (int kind = 0; kind < 3; ++kind) {
        fs::remove(fixed);
        WriteFaults f;
        f.fail_flush = kind == 0;
        f.fail_commit = kind == 1;
        f.corrupt_read_back = kind == 2;
        const ScopedWriteFaults scoped{f};
        check(!repair_archive(damaged, fixed) && contents(work / "fixed").empty(),
              "repair: a failed publication leaves nothing");
    }
}

// Volumes: any n lost, their heads or their contents damaged; the rest are not written again.
void volume_repair_tests(const fs::path &work) {
    write_all(work / "in" / "big.bin", noise(330'000, 21));
    write_all(work / "more" / "b.bin", noise(70'000, 22));
    write_all(work / "last" / "c.txt", text("last ", 50));
    const auto set = work / "set";
    fs::create_directories(set);
    const auto archive = set / "a.sarc";
    const auto part = [&](std::uint32_t n) { return volume_path(archive, n); };
    ok(pack_tree(work / "in", archive, with(volumes(2), least)), "volume repair: pack");
    ok(append_in_place(part(1), std::vector{work / "more"}, with({})), "volume repair: append");
    ok(append_in_place(part(1), std::vector{work / "last"}, with({})),
       "volume repair: append a little");
    const auto all = contents(set);
    const auto count = static_cast<std::uint32_t>(all.size());
    const auto restore = [&] {
        remove_tree(set);
        for (const auto &[name, bytes] : all) {
            write_all(set / name, bytes);
        }
    };
    const auto out = work / "out";
    const auto attempt = [&](const std::string &what, std::uint32_t left, std::size_t expected) {
        remove_tree(out);
        const auto r = repair_archive(part(left), out);
        if (!ok(r, "volume repair: " + what)) {
            return;
        }
        const auto got = contents(out);
        bool same = got.size() == expected && r->written == expected;
        for (const auto &[name, bytes] : got) {
            same = same && all.contains(name) && all.at(name) == bytes;
        }
        check(same, "volume repair: " + what + ": the lost volumes, the same bytes (" +
                        std::to_string(got.size()) + ")");
    };
    const auto whole = repair_archive(part(1), out);
    check(whole && whole->intact() && !fs::exists(out),
          "volume repair: nothing to do makes no folder (" + message(whole) + ")");
    for (std::uint32_t a = 1; a <= count; ++a) {
        for (std::uint32_t b = a; b <= count; ++b) {
            const std::string what = "without " + std::to_string(a) + " and " + std::to_string(b);
            restore();
            fs::remove(part(a));
            fs::remove(part(b));
            const auto left = a != 1 ? 1U : b != 2 ? 2U : 3U;
            // At the very end nothing says that there was more.
            const auto r = check_repair(part(left));
            if (!ok(r, "volume repair: check " + what)) {
                continue;
            }
            attempt(what, left, a == b ? 1 : 2);
        }
    }
    restore();
    for (const auto n : {1U, 2U, 3U}) {
        fs::remove(part(n));
    }
    remove_tree(out);
    check_code(repair_archive(part(4), out), ErrorCode::integrity_error,
               "volume repair: three lost of two");
    check(!fs::exists(out), "volume repair: a refusal makes no folder");

    for (const auto n : {1U, 3U, count}) {
        const auto name = part(n).filename().string();
        restore();
        auto bytes = all.at(name);
        spoil(bytes, 0, 40);
        spoil(bytes, 100, 5);
        write_all(part(n), bytes);
        attempt("a damaged head " + std::to_string(n), n, 1);
        restore();
        bytes = all.at(name);
        spoil(bytes, 200, 1000);
        write_all(part(n), bytes);
        attempt("damaged contents " + std::to_string(n), n, 1);
        restore();
        bytes = all.at(name);
        bytes.resize(bytes.size() / 2);
        write_all(part(n), bytes);
        attempt("cut short " + std::to_string(n), n == 1 ? 2 : 1, 1);
    }
    // Into the folder itself.
    restore();
    fs::remove(part(2));
    const auto here = repair_archive(part(1), set);
    check(here && contents(set) == all,
          "volume repair: into the same folder (" + message(here) + ")");
    // Joined it keeps the recovery data; sliced larger it says so.
    ok(join_archive(part(1), work / "joined.sarc"), "volume repair: join");
    const auto joined = verify_archive(work / "joined.sarc");
    check(joined && joined->recovery_bytes != 0, "volume repair: joined and verified");
    const auto same = slice_archive(work / "joined.sarc", work / "s" / "a.sarc", least);
    check(!same, "volume repair: slicing needs the folder");
    fs::create_directories(work / "s");
    const auto fits = slice_archive(work / "joined.sarc", work / "s" / "a.sarc", least);
    const auto large = slice_archive(work / "joined.sarc", work / "s" / "b.sarc", 2 * least);
    check(fits && !fits->recovery_too_small && large && large->recovery_too_small,
          "volume repair: larger volumes than the recovery data is for");
    // Failures while writing volumes.
    restore();
    fs::remove(part(2));
    fs::remove(part(3));
    remove_tree(out);
    for (int kind = 0; kind < 4; ++kind) {
        WriteFaults f;
        f.fail_flush = kind == 0;
        f.fail_commit = kind == 1;
        f.corrupt_read_back = kind == 2;
        if (kind == 3) {
            f.fail_write_at = 100;
        }
        const ScopedWriteFaults scoped{f};
        check(!repair_archive(part(1), out) && !fs::exists(out),
              "volume repair: a failure leaves nothing");
    }
}

// The same bytes however little memory there is, for writing and for repairing.
void memory_tests(const fs::path &work, const Sample &s) {
    auto a = solid::open_archive_bytes(bytes_of(s.bytes));
    if (!ok(a, "recovery memory: sample")) {
        return;
    }
    const auto l = layouts(s.bytes).back();
    const auto directory = SafeOutputDirectory::open_existing(work);
    if (!ok(directory, "recovery memory: folder")) {
        return;
    }
    const solid::Scratch scratch = [&] { return directory->begin_file("scratch"); };
    for (const std::uint64_t memory :
         {std::uint64_t{1}, std::uint64_t{3} * l.block * l.m, solid::recovery_memory}) {
        std::vector<std::byte> out(bytes_of(s.bytes).begin(),
                                   bytes_of(s.bytes).begin() +
                                       static_cast<std::ptrdiff_t>(a->index.trailer_offset));
        auto index = a->index;
        const solid::ArchiveSink sink{
            [&] { return out.size(); },
            [&](std::span<const std::byte> more) -> std::expected<void, seedarc::Error> {
                out.insert(out.end(), more.begin(), more.end());
                return {};
            },
            [&](std::uint64_t at,
                std::uint64_t size) -> std::expected<std::vector<std::byte>, seedarc::Error> {
                const auto part = std::span{out}.subspan(static_cast<std::size_t>(at),
                                                         static_cast<std::size_t>(size));
                return std::vector<std::byte>(part.begin(), part.end());
            },
            scratch};
        ok(solid::write_addition_end(sink, index, {}, memory), "recovery memory: write");
        check(std::ranges::equal(out, bytes_of(s.bytes)), "recovery memory: the same bytes");

        auto damaged = s.bytes;
        spoil(damaged, l.start + 100, std::uint64_t{l.m - 1} * l.rows * l.block);
        auto in = solid::bytes_without_index(bytes_of(damaged));
        auto m = solid::Mended::make(in, scratch, {}, memory);
        const auto all =
            m ? m->read(0, m->size())
              : std::expected<std::vector<std::byte>, seedarc::Error>{std::unexpected(m.error())};
        check(all && std::ranges::equal(*all, bytes_of(s.bytes)),
              "recovery memory: repaired (" + message(all) + ")");
        if (memory == 1) {
            const auto counted = solid::Mended::make(in, {}, {}, memory);
            check(counted && counted->only_counted() && counted->damaged() != 0,
                  "recovery memory: only counted without a file");
        }
    }
    check(!leftovers(work), "recovery memory: no scratch file is left");
}
} // namespace

void recovery_tests(const fs::path &work) {
    layout_tests();
    fs::create_directories(work / "files");
    const auto s = make_sample(work / "files");
    same_archive_tests(work / "files", s);
    mend_tests(s);
    memory_tests(work / "files", s);
    file_tests(work / "files", s);
    volume_repair_tests(work / "volumes");
}
#else
void recovery_tests(const fs::path &) {}
#endif
} // namespace solid_test
