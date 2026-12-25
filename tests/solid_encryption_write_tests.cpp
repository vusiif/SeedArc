// SPDX-License-Identifier: GPL-3.0-or-later
// Writing from and to encrypted archives (ADR-0034 section 7): decrypted, the result of every
// command is byte for byte what the command makes of the plain archives; it is always encrypted; no
// key is ever used for two contents, whatever fails or is taken back; markers and temporary files
// tell nothing.
#include "codec/crypto.hpp"
#include "codec/sha256.hpp"
#include "filesystem/append_file.hpp"
#include "filesystem/safe_output_internal.hpp"
#include "solid/append_marker.hpp"
#include "solid/encryption.hpp"
#include "solid/pack.hpp"
#include "solid/sealed_files.hpp"
#include "solid_test_support.hpp"

#include <functional>
#include <set>

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using seedarc::experimental::internal::AppendFile;
using seedarc::experimental::internal::ScopedWriteFaults;
using seedarc::experimental::internal::WriteFaults;
using Paths = std::vector<fs::path>;
using Password = std::optional<std::string>;
const std::string secret = "correct horse";
constexpr const char *zstd = "solid/zstd-1/g1-r0/frame-16MiB";
constexpr solid::KeyCost cheap{solid::min_key_memory_kib, 1};

template <class T>
bool ok(const std::expected<T, seedarc::Error> &r, const std::string &description) {
    check(r.has_value(), description + (r ? "" : " (got " + r.error().message + ")"));
    return r.has_value();
}
template <class T>
void says(const std::expected<T, seedarc::Error> &r, std::string_view message,
          const std::string &description) {
    check(!r && r.error().code == ErrorCode::invalid_argument && r.error().message == message,
          description + (r ? " (got success)" : " (got " + r.error().message + ")"));
}

PackOptions options_2(std::string recipe = zstd) {
    auto o = pack_options(std::move(recipe), 2);
    o.format = 2;
    return o;
}
bool lock(const fs::path &from, const fs::path &to, bool padded = false,
          std::string_view password = secret) {
    EncryptOptions o;
    o.padding = padded;
    return ok(solid::encrypt_archive_with(from, to, password, o, {cheap, codec::random_bytes}, {}),
              "write: encrypt " + solid::utf8(to.filename()));
}
std::span<const std::byte> bytes_of(const std::vector<char> &chars) {
    return std::as_bytes(std::span{chars});
}
bool holds(const std::vector<char> &all, std::span<const std::byte> what) {
    return !std::ranges::search(bytes_of(all), what).empty();
}

struct Outside {
    std::vector<solid::EncryptedArchive::Segment> segments;
    std::vector<char> salt;
};
Outside outside(const fs::path &path) {
    const auto all = read_all(path);
    const auto e = solid::EncryptedArchive::open(
        [&](std::uint64_t offset,
            std::uint64_t size) -> std::expected<std::vector<std::byte>, seedarc::Error> {
            const auto part = bytes_of(all).subspan(static_cast<std::size_t>(offset),
                                                    static_cast<std::size_t>(size));
            return std::vector<std::byte>{part.begin(), part.end()};
        },
        all.size());
    if (!ok(e, "write: the outside of " + solid::utf8(path.filename()))) {
        return {};
    }
    return {{e->segments().begin(), e->segments().end()}, {all.begin() + 64, all.begin() + 80}};
}
std::vector<bool> padding_of(const fs::path &path) {
    std::vector<bool> out;
    for (const auto &s : outside(path).segments) {
        out.push_back(s.padded);
    }
    return out;
}

std::vector<char> png(std::size_t size, std::uint64_t seed) {
    static constexpr unsigned char head[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00,
                                             0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
                                             0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00,
                                             0x00, 0x00, 0x90, 0x77, 0x53, 0xde};
    auto out = noise(size, seed);
    std::ranges::transform(head, out.begin(), [](unsigned char c) { return static_cast<char>(c); });
    return out;
}

// Aliases, empty and split files, files that go to the store group, three groups; two additions.
struct Samples {
    fs::path dir;
    fs::path plain, locked;             // two additions, the second one padded
    fs::path other_plain, other_locked; // one, other paths
};
std::optional<Samples> make_samples(const fs::path &dir, const std::string &recipe) {
    Samples s{dir, dir / "p.sarc", dir / "l.sarc", dir / "op.sarc", dir / "ol.sarc"};
    make_tree(dir / "in");
    write_all(dir / "in" / "one.png", png(12'000, 3));
    write_all(dir / "in" / "z" / "two.png", png(12'000, 3));
    write_all(dir / "in" / "big.png", png(180'000, 4));
    fs::create_directories(dir / "in" / "hollow");
    write_all(dir / "more" / "added" / "one.txt", text("one more ", 5000));
    write_all(dir / "more" / "added" / "two.txt", text("two more ", 7000));
    write_all(dir / "more" / "added" / "three.png", png(12'000, 3)); // as in/one.png
    write_all(dir / "more" / "zero", {});
    write_all(dir / "last" / "last.txt", text("the last ", 900));
    fs::create_directories(dir / "last" / "empty");
    write_all(dir / "other" / "o.txt", text("another archive ", 800));
    auto o = options_2(recipe);
    o.front_tables = true;
    o.note = "a note nobody should see";
    o.added_time = 1'700'000'000'000'000'000;
    const auto first = dir / "first.sarc";
    if (!ok(pack_tree(dir / "in", first, o), "write: pack") ||
        !ok(append_tree(first, dir / "more", s.plain, o), "write: append") ||
        !ok(pack_tree(dir / "other", s.other_plain, options_2(recipe)), "write: pack another") ||
        !lock(s.plain, dir / "u.sarc") || !lock(s.other_plain, s.other_locked, true)) {
        return std::nullopt;
    }
    // The second addition padded, the first one not: taken over one by one.
    if (!lock(first, s.locked)) {
        return std::nullopt;
    }
    o.password = secret;
    o.padding = true;
    const Paths more{dir / "more"};
    if (!ok(append_in_place(s.locked, more, o), "write: append in place, padded")) {
        return std::nullopt;
    }
    return s;
}

// Watches a command run: next to the new archive lie only the files the test put there and
// temporary files, never a directory (which would hold the files as they are).
struct Watch {
    fs::path dir;
    bool clean = true;
    void look() {
        for (const auto &e : fs::directory_iterator(dir)) {
            std::error_code ec;
            clean = clean &&
                    !(e.path().filename().string().starts_with(".seedarc-") && e.is_directory(ec));
        }
    }
};

void check_result(const fs::path &locked, const fs::path &plain, const fs::path &before,
                  std::vector<bool> padding, const std::string &name) {
    if (!fs::exists(locked) || !fs::exists(plain)) {
        check(false, name + ": both archives there");
        return;
    }
    const auto back = locked.parent_path() / "back.sarc";
    check(is_encrypted_archive(locked) == true, name + ": still encrypted");
    if (ok(decrypt_archive(locked, back, secret), name + ": the same password")) {
        check(read_all(back) == read_all(plain), name + ": the plain archives are the same");
    }
    check(padding_of(locked) == padding, name + ": padding");
    const auto now = outside(locked), old = outside(before);
    check(now.salt != old.salt, name + ": a new salt");
    for (const auto &a : now.segments) {
        check(
            std::ranges::none_of(old.segments, [&](const auto &b) { return a.random == b.random; }),
            name + ": new random numbers");
    }
    fs::remove(back);
    fs::remove(locked);
    fs::remove(plain);
}

void same_results_tests(const fs::path &work, const std::string &recipe, const std::string &tier) {
    const auto made = make_samples(work / ("same-" + tier), recipe);
    if (!made) {
        return;
    }
    const auto &s = *made;
    const auto out = s.dir / "out.sarc";
    const auto want = s.dir / "want.sarc";
    Watch watch{s.dir};
    const ProgressCallback look = [&](const Progress &) { watch.look(); };
    const auto name = [&](const std::string &what) { return tier + ", " + what; };
    using Padding = std::optional<bool>;

    const Paths last{s.dir / "last"};
    for (const Padding padding : {Padding{}, Padding{false}, Padding{true}}) {
        const auto suffix = padding ? (*padding ? ", --pad on" : ", --pad off") : "";
        auto o = options_2(recipe);
        ok(append_tree(s.plain, last, want, o), name("append, plain"));
        o.password = secret;
        o.padding = padding;
        o.on_progress = look;
        const auto r = append_tree(s.locked, last, out, o);
        if (ok(r, name("append") + suffix)) {
            check(r->old_archive_bytes == fs::file_size(s.locked) &&
                      r->added.archive_bytes == fs::file_size(out),
                  name("append: the sizes told"));
        }
        check_result(out, want, s.locked, {false, true, padding.value_or(true)},
                     name("append") + suffix);

        PackOptions c;
        c.jobs = 2;
        ok(consolidate_archive(s.plain, want, c), name("consolidate, plain"));
        c.password = secret;
        c.padding = padding;
        c.on_progress = look;
        const auto t = consolidate_archive(s.locked, out, c);
        if (ok(t, name("consolidate") + suffix)) {
            check(t->archive_bytes_before == fs::file_size(s.locked) &&
                      t->packed.archive_bytes == fs::file_size(out) && t->leftover.empty(),
                  name("consolidate: the summary"));
        }
        check_result(out, want, s.locked, {padding.value_or(true)}, name("consolidate") + suffix);

        const auto moved = [&](auto run, std::vector<bool> had, const std::string &what) {
            GenerationsOptions g;
            g.recovery = Recovery{};
            g.jobs = 2;
            ok(run(false, want, g), name(what) + ", plain");
            g.password = secret;
            g.padding = padding;
            g.on_progress = look;
            const auto m = run(true, out, g);
            if (ok(m, name(what) + suffix)) {
                check(m->archive_bytes == fs::file_size(out), name(what) + ": the size told");
            }
            if (padding) {
                had.assign(had.size(), *padding);
            }
            check_result(out, want, s.locked, std::move(had), name(what) + suffix);
        };
        const auto from = [&](bool locked) { return locked ? s.locked : s.plain; };
        for (const auto &[chosen, had] :
             std::initializer_list<std::pair<std::vector<std::uint32_t>, std::vector<bool>>>{
                 {{0}, {false}}, {{1}, {true}}, {{0, 1}, {false, true}}}) {
            moved(
                [&](bool l, const fs::path &to, const GenerationsOptions &g) {
                    return split_archive(from(l), chosen, to, g);
                },
                had, "split " + std::to_string(chosen.size()) + "/" + std::to_string(chosen[0]));
        }
        moved([&](bool l, const fs::path &to,
                  const GenerationsOptions &g) { return strip_archive(from(l), to, g); },
              {false, true}, "strip");
        moved([&](bool l, const fs::path &to,
                  const GenerationsOptions &g) { return protect_archive(from(l), to, g); },
              {false, true}, "protect without recovery data");
        const auto splice = [&](const fs::path &a, const fs::path &b, std::vector<bool> had,
                                const std::string &what) {
            moved(
                [&](bool l, const fs::path &to, const GenerationsOptions &g) {
                    return splice_archives(l ? Paths{a, b}
                                             : Paths{a == s.locked         ? s.plain
                                                     : a == s.other_locked ? s.other_plain
                                                                           : a,
                                                     b == s.locked         ? s.plain
                                                     : b == s.other_locked ? s.other_plain
                                                                           : b},
                                           to, g);
                },
                std::move(had), what);
        };
        splice(s.locked, s.other_locked, {false, true, true}, "splice");
        splice(s.locked, s.other_plain, {false, true, false}, "splice, the second plain");
        splice(s.other_plain, s.locked, {false, false, true}, "splice, the first plain");

        const auto removed = [&](const std::vector<std::string> &paths, std::vector<bool> had,
                                 const std::string &what) {
            RemoveOptions g;
            g.jobs = 2;
            ok(remove_from_archive(s.plain, paths, want, g), name(what) + ", plain");
            g.password = secret;
            g.padding = padding;
            g.on_progress = look;
            const auto m = remove_from_archive(s.locked, paths, out, g);
            if (ok(m, name(what) + suffix)) {
                check(m->archive_bytes == fs::file_size(out) &&
                          m->input_archive_bytes == fs::file_size(s.locked) && m->leftover.empty(),
                      name(what) + ": the summary");
            }
            if (padding) {
                had.assign(had.size(), *padding);
            }
            check_result(out, want, s.locked, std::move(had), name(what) + suffix);
        };
        removed({"added/one.txt"}, {false, true}, "remove from the second");
        removed({"a/x.txt", "one.png"}, {false, true}, "remove from the first");
        removed({"a/dup.txt", "added/two.txt"}, {false, true}, "remove from both");
        removed({"a", "b", "c.dat", "one.png", "z", "big.png", "hollow"}, {true},
                "remove all of the first");
        removed({"a", "b", "c.dat", "one.png", "z", "big.png", "hollow", "added", "zero"}, {false},
                "remove everything");
    }
    check(watch.clean, name("no directory with the files as they are"));
    check(!leftovers(s.dir), name("nothing left behind"));
}

// The contents on their way: read back whole, seen by nobody else.
void sealed_files_tests(const fs::path &work) {
    const auto dir = work / "scratch";
    write_all(dir / "in" / "a.txt", text("plain words ", 100));
    write_all(dir / "in" / "b.txt", text("plain words ", 100));
    write_all(dir / "in" / "big", noise((std::size_t{16} << 20) + 12'345, 8)); // two frames
    write_all(dir / "in" / "big2", read_all(dir / "in" / "big"));
    write_all(dir / "in" / "c.bin", noise(4096 * 3, 9));
    write_all(dir / "in" / "d.bin", noise(4096 * 3, 10));
    write_all(dir / "in" / "none", {});
    if (!ok(pack_tree(dir / "in", dir / "a.sarc", options_2()), "scratch: pack")) {
        return;
    }
    auto a = solid::open_archive(dir / "a.sarc");
    const auto directory = seedarc::experimental::SafeOutputDirectory::open_existing(dir);
    if (!ok(a, "scratch: open") || !ok(directory, "scratch: directory")) {
        return;
    }
    {
        auto file = directory->begin_file("scratch");
        if (!ok(file, "scratch: file")) {
            return;
        }
        std::vector<char> chosen(a->index.entries.size(), 1);
        for (std::size_t i = 0; i < chosen.size(); ++i) {
            chosen[i] = a->index.entries[i].path == "d.bin" ? 0 : 1;
        }
        const auto f = solid::SealedFiles::copy(*a, chosen, std::move(*file), {}, nullptr, {});
        if (!ok(f, "scratch: copy")) {
            return;
        }
        const auto &files = f->files();
        check(files.size() == 6, "scratch: only what was chosen");
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto want = read_all(dir / "in" / files[i].path);
            std::vector<std::byte> got;
            for (std::uint64_t at = 0; at < files[i].size;) { // pieces across the blocks
                const auto n =
                    std::min<std::uint64_t>(files[i].size - at, at % 7 == 0 ? 5'000 : 3'000'000);
                ok(f->append(i, at, n, {}, got), "scratch: read a piece");
                at += n;
            }
            check(std::ranges::equal(got, bytes_of(want)), "scratch: " + files[i].path);
            got.clear();
            const auto crc = f->append(i, 0, files[i].size, *f->crc(i), got);
            check(crc && *crc == *f->crc(i), "scratch: the checksum of " + files[i].path);
        }
        check(f->same(0, 1) == true && f->same(2, 3) == true && f->same(2, 4) == false,
              "scratch: which files are the same");
        for (const auto &e : fs::directory_iterator(dir)) {
            if (e.path().filename().string().starts_with(".seedarc-")) {
                std::ifstream in(e.path(), std::ios::binary);
                const std::vector<char> seen{std::istreambuf_iterator<char>{in}, {}};
                // big once, the others once: the same bytes are kept only once.
                check(seen.empty() || seen.size() < (std::size_t{17} << 20),
                      "scratch: each content once");
                check(!holds(seen, bytes_of(text("plain words ", 3))),
                      "scratch: nothing to be read in it");
            }
        }
    }
    check(!leftovers(dir), "scratch: gone afterwards");
}

struct Growing {
    fs::path archive, one, two;
    std::vector<char> before;
};
Growing growing(const fs::path &dir) {
    Growing g{dir / "a.sarc", dir / "one", dir / "two", {}};
    write_all(dir / "in" / "secret-name.txt", text("secret words ", 300));
    write_all(g.one / "one.bin", noise(150'000, 31)); // several sealed blocks
    write_all(g.two / "two.txt", text("two ", 400));
    ok(pack_tree(dir / "in", dir / "plain.sarc", options_2()), "in place: pack");
    lock(dir / "plain.sarc", g.archive);
    g.before = read_all(g.archive);
    return g;
}
std::expected<AppendSummary, seedarc::Error> grow(const Growing &g, const fs::path &what,
                                                  const Password &password = secret) {
    auto o = options_2();
    o.password = password;
    return append_in_place(g.archive, std::span{&what, 1}, o);
}
void set_contents(const fs::path &path, std::span<const char> bytes) {
    std::fstream out(path, std::ios::binary | std::ios::in | std::ios::out);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    fs::resize_file(path, bytes.size());
}

void in_place_tests(const fs::path &work) {
    const auto dir = work / "in-place";
    const auto g = growing(dir);
    const auto marker = solid::marker_path(g.archive);
    // Every R that was ever written, also by an append that failed or was taken back.
    std::set<std::vector<std::byte>> seen;
    std::size_t written = 0;
    const auto note = [&](std::size_t head_at) {
        const auto all = read_all(g.archive);
        if (all.size() >= head_at + 64) {
            const auto r = bytes_of(all).subspan(head_at + 32, 24);
            seen.insert({r.begin(), r.end()});
            ++written;
        }
    };
    for (const auto &s : outside(g.archive).segments) {
        note(static_cast<std::size_t>(s.head_at));
    }

    // Refused before anything is written.
    says(grow(g, g.one, std::nullopt), seedarc::password_needed, "in place: asks for it");
    says(grow(g, g.one, "wrong"), seedarc::wrong_password, "in place: a wrong password");
    check(read_all(g.archive) == g.before && !fs::exists(marker), "in place: nothing changed");

    // The marker, and what a reader sees, at every write.
    const auto plain = solid::open_archive(dir / "plain.sarc");
    std::vector<char> marker_seen;
    bool guarded = plain.has_value(), read_past = true;
    WriteFaults watch;
    watch.after_append = [&](std::uint64_t size) {
        marker_seen = read_all(marker);
        const auto d = describe_archive(g.archive, secret);
        read_past = read_past && d &&
                    (d->unfinished_bytes == 0 || (d->archive_bytes == g.before.size() &&
                                                  d->unfinished_bytes == size - g.before.size()));
        guarded =
            guarded && !holds(marker_seen, plain->index.additions[0].fingerprint) &&
            holds(marker_seen, solid::head_digest(outside(dir / "copy.sarc").segments[0].head));
    };
    fs::copy_file(g.archive, dir / "copy.sarc");
    std::expected<AppendSummary, seedarc::Error> r;
    {
        const ScopedWriteFaults scoped{watch};
        r = grow(g, g.one);
    }
    if (!ok(r, "in place: append") || !r->undo) {
        return;
    }
    note(g.before.size());
    check(guarded && !marker_seen.empty(), "in place: the marker tells nothing of the contents");
    check(read_past, "in place: readers see the archive before, with the password");
    const auto after = read_all(g.archive);
    check(std::ranges::equal(std::span{after}.first(g.before.size()), g.before) &&
              r->old_archive_bytes == g.before.size() && r->added.archive_bytes == after.size() &&
              !fs::exists(marker),
          "in place: the old bytes stay, the sizes are the file's");
    ok(append_tree(dir / "plain.sarc", g.one, dir / "want.sarc", options_2()), "in place: plain");
    if (ok(decrypt_archive(g.archive, dir / "back.sarc", secret), "in place: decrypt")) {
        check(read_all(dir / "back.sarc") == read_all(dir / "want.sarc"),
              "in place: what append makes of the plain archive");
    }

    // Undo needs no password, and only undoes this very append.
    auto other = *r->undo;
    other.new_fingerprint[0] ^= std::byte{1};
    check_code(undo_append(g.archive, other), ErrorCode::output_conflict, "in place: other undo");
    check(ok(undo_append(g.archive, *r->undo), "in place: undo") && read_all(g.archive) == g.before,
          "in place: undone");
    check_code(undo_append(g.archive, *r->undo), ErrorCode::output_conflict, "in place: once");

    // Failing at different places, then again: always another R.
    std::size_t failed = 0;
    for (const std::uint64_t limit : {10, 64, 100, 70'000, 150'300}) {
        WriteFaults faults;
        faults.max_bytes_per_write = 5'000;
        faults.fail_write_at = limit;
        faults.after_append = [&](std::uint64_t size) {
            if (size == g.before.size() + 64) {
                note(g.before.size());
            }
        };
        const ScopedWriteFaults scoped{faults};
        failed += grow(g, g.one) ? 0 : 1;
        check(read_all(g.archive) == g.before && !fs::exists(marker), "in place: cut back");
    }
    for (std::size_t n = 1; n <= 3; ++n) {
        WriteFaults faults;
        faults.fail_append_flush = n;
        const ScopedWriteFaults scoped{faults};
        check(!grow(g, g.one) && read_all(g.archive) == g.before,
              "in place: flush " + std::to_string(n) + " fails"); // the third: before the end mark
    }
    check(failed == 5, "in place: every failure told");
    std::vector<std::size_t> sizes{g.before.size()};
    for (const auto &what : {g.one, g.two}) { // two in a row
        if (ok(grow(g, what), "in place: again")) {
            note(sizes.back());
            sizes.push_back(static_cast<std::size_t>(fs::file_size(g.archive)));
        }
    }
    check(seen.size() == written && written >= 6, "in place: " + std::to_string(seen.size()) +
                                                      " different R in " + std::to_string(written) +
                                                      " additions");
    VerifyOptions v;
    v.password = secret;
    ok(verify_archive(g.archive, v), "in place: verifies");
    check(outside(g.archive).segments.size() == 3 && !leftovers(dir), "in place: three additions");
    std::set<std::string> plain_now;
    if (const auto l = list_archive(g.archive, secret); ok(l, "in place: list")) {
        check(l->files.size() == 3, "in place: every file");
    }
    const auto all = read_all(g.archive);
    check(!holds(all, bytes_of(text("secret", 1))) &&
              !holds(all, plain->index.additions[0].fingerprint),
          "in place: nothing to be read in the archive");
}

// The process dies: the file ends anywhere, its new part whole, torn or zeros.
void interruption_tests(const fs::path &work) {
    const auto g = growing(work / "cut");
    const auto old = g.before.size();
    const auto id = AppendFile::identity_of(g.archive);
    const auto before = outside(g.archive);
    if (!id || before.segments.empty() || !ok(grow(g, g.two), "cut: append")) {
        return;
    }
    const auto after = read_all(g.archive);
    const auto added = after.size() - old;
    const auto put_marker = [&] {
        const auto bytes =
            solid::marker_bytes({*id, old, solid::head_digest(before.segments.back().head), 0});
        std::vector<char> chars(bytes.size());
        std::ranges::transform(bytes, chars.begin(),
                               [](std::byte b) { return static_cast<char>(b); });
        write_all(solid::marker_path(g.archive), chars);
    };
    std::size_t tried = 0, wrong = 0;
    const auto interrupted = [&](const std::vector<char> &bytes) {
        set_contents(g.archive, bytes);
        put_marker();
        const auto d = describe_archive(g.archive, secret);
        const auto refused = grow(g, g.two);
        const bool unchanged = read_all(g.archive) == bytes;
        const auto r = recover_append(g.archive); // no password
        const bool fine =
            d && d->archive_bytes == old && d->unfinished_bytes == bytes.size() - old && !refused &&
            unchanged && r && r->action == RecoverSummary::Action::cut_back &&
            r->removed_bytes == bytes.size() - old && read_all(g.archive) == g.before &&
            !fs::exists(solid::marker_path(g.archive));
        ++tried;
        wrong += fine ? 0 : 1;
    };
    for (std::size_t n = 1; n < added; n += (n < 4 || n + 50 > added) ? 1 : 37) {
        auto bytes = after;
        bytes.resize(old + n);
        interrupted(bytes);
        if (n % 5 == 0) {
            bytes.resize(old + n / 2);
            bytes.resize(old + n, '\0');
            interrupted(bytes);
        }
    }
    check(tried > 60 && wrong == 0, "cut at " + std::to_string(tried) + " places, " +
                                        std::to_string(wrong) + " not put back");
    set_contents(g.archive, after); // only the marker left
    put_marker();
    const auto r = recover_append(g.archive);
    check(r && r->action == RecoverSummary::Action::marker_removed && read_all(g.archive) == after,
          "cut: a finished append stays");
    put_marker();
    check(!grow(g, g.one, "wrong") && fs::exists(solid::marker_path(g.archive)),
          "cut: a wrong password changes nothing, not even the marker");
    check(grow(g, g.one).has_value() && !fs::exists(solid::marker_path(g.archive)),
          "cut: the next append removes the marker");
    // A marker with the content fingerprint, as for a plain archive, is not this one's.
    auto torn = after;
    torn.resize(old + added / 2);
    set_contents(g.archive, torn);
    const auto bytes = solid::marker_bytes({*id, old, {}, 0});
    std::vector<char> chars(bytes.size());
    std::ranges::transform(bytes, chars.begin(), [](std::byte b) { return static_cast<char>(b); });
    write_all(solid::marker_path(g.archive), chars);
    check(!describe_archive(g.archive, secret) && !recover_append(g.archive) &&
              read_all(g.archive) == torn,
          "cut: another marker is not followed");
}

void refusal_tests(const fs::path &work) {
    const auto made = make_samples(work / "refused", zstd);
    if (!made) {
        return;
    }
    const auto &s = *made;
    const auto before = read_all(s.locked);
    const auto out = s.dir / "out.sarc";
    const std::vector<std::uint32_t> zero{0};
    const std::vector<std::string> path{"c.dat"};
    const Paths last{s.dir / "last"};
    const Paths both{s.locked, s.other_locked};
    // Every command with these settings; what each says goes to `told`.
    const auto each = [&](const fs::path &archive, const Password &password,
                          std::optional<bool> padding, const auto &told) {
        auto o = options_2();
        o.password = password;
        o.padding = padding;
        told(append_tree(archive, last, out, o), "append");
        told(append_in_place(archive, last, o), "append in place");
        auto c = o;
        c.recipe.clear();
        told(consolidate_archive(archive, out, c), "consolidate");
        GenerationsOptions g;
        g.password = password;
        g.padding = padding;
        told(split_archive(archive, zero, out, g), "split");
        told(splice_archives(Paths{archive, archive == s.locked ? s.other_locked : s.other_plain},
                             out, g),
             "splice");
        told(strip_archive(archive, out, g), "strip");
        g.recovery = Recovery{};
        told(protect_archive(archive, out, g), "protect");
        RemoveOptions r;
        r.password = password;
        r.padding = padding;
        told(remove_from_archive(archive, path, out, r), "remove");
        check(!fs::exists(out) && !fs::exists(volume_path(out, 1)) && !leftovers(s.dir),
              "refused: nothing written");
    };
    each(s.locked, std::nullopt, {}, [&](const auto &r, const std::string &what) {
        says(r, seedarc::password_needed, "refused: no password, " + what);
    });
    each(s.locked, "wrong", {}, [&](const auto &r, const std::string &what) {
        says(r, seedarc::wrong_password, "refused: a wrong password, " + what);
    });
    // Nothing that is not encrypted seems to become so.
    const auto plain_before = read_all(s.plain);
    each(s.plain, secret, {}, [&](const auto &r, const std::string &what) {
        check_code(r, ErrorCode::invalid_argument, "refused: a password for a plain one, " + what);
    });
    each(s.plain, {}, true, [&](const auto &r, const std::string &what) {
        check_code(r, ErrorCode::invalid_argument, "refused: padding a plain one, " + what);
    });
    check(read_all(s.locked) == before && read_all(s.plain) == plain_before,
          "refused: the archives unchanged");

    // Splicing: one password for all.
    lock(s.other_plain, s.dir / "third.sarc", false, "third");
    GenerationsOptions g;
    g.password = secret;
    const auto r = splice_archives(Paths{s.locked, s.dir / "third.sarc"}, out, g);
    check(!r && r.error().code == ErrorCode::invalid_argument &&
              r.error().message.starts_with("archive 2: its password"),
          "refused: splicing different passwords");

    // The checks: the same answers, with the password.
    const auto asks = [&](const auto &c, std::string_view message, const std::string &what) {
        check(c.issues.size() == 1 && c.issues[0].message == message,
              "check: " + what +
                  (c.issues.empty() ? " (no issue)" : " (" + c.issues[0].message + ")"));
    };
    for (const auto &[password, message] : {std::pair{Password{}, seedarc::password_needed},
                                            {Password{"wrong"}, seedarc::wrong_password}}) {
        asks(check_splice(both, out, {}, password), message, "splice");
        asks(check_split(s.locked, zero, out, {}, password), message, "split");
        asks(check_strip(s.locked, out, {}, password), message, "strip");
        asks(check_protect(s.locked, out, {}, password), message, "protect");
        asks(check_remove(s.locked, path, out, {}, password), message, "remove");
    }
    const auto c = check_splice(both, out, {}, secret);
    check(c.ok() && c.generations.size() == 3 && c.files == 13, "check: splice");
    check(check_split(s.locked, zero, out, {}, secret).ok() &&
              check_strip(s.locked, out, {}, secret).ok() &&
              check_protect(s.locked, out, {}, secret).ok(),
          "check: split, strip and protect");
    const auto p = check_remove(s.locked, path, out, {}, secret);
    check(p.ok() && p.input_archive_bytes == fs::file_size(s.locked), "check: remove");
    check(!check_split(s.plain, zero, out, {}, secret).ok() &&
              !check_remove(s.plain, path, out, {}, secret).ok(),
          "check: a password for a plain archive");

    // Damage and cancelling: nothing left behind.
    auto damaged = before;
    damaged[300] ^= 1;
    write_all(s.dir / "damaged.sarc", damaged);
    PackOptions o;
    o.password = secret;
    check(!consolidate_archive(s.dir / "damaged.sarc", out, o), "damaged: consolidate");
    RemoveOptions rm;
    rm.password = secret;
    check(!remove_from_archive(s.dir / "damaged.sarc", path, out, rm), "damaged: remove");
    std::stop_source stop;
    stop.request_stop();
    check_code(consolidate_archive(s.locked, out, o, stop.get_token()), ErrorCode::cancelled,
               "cancelled: consolidate");
    write_all(out, text("mine", 1));
    check_code(consolidate_archive(s.locked, out, o), ErrorCode::output_conflict,
               "refused: the output is there");
    check(read_all(out) == text("mine", 1) && !leftovers(s.dir), "refused: it stays");
}
} // namespace

void encryption_write_tests(const fs::path &work) {
    sealed_files_tests(work);
    same_results_tests(work, zstd, "zstd");
    for (const auto &t : tiers()) {
        if (t.name == "medium" || t.name == "fastest") {
            same_results_tests(work, std::string{t.recipe}, std::string{t.name});
        }
    }
    in_place_tests(work);
    interruption_tests(work);
    refusal_tests(work);
}
#endif
} // namespace solid_test
