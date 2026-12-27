// SPDX-License-Identifier: GPL-3.0-or-later
// append_in_place, recover_append and undo_append (ADR-0030 section 6): the same bytes as a new
// archive, every failure and every interruption leaves the old archive, nothing else is touched.
#include "filesystem/append_file.hpp"
#include "filesystem/safe_output_internal.hpp"
#include "solid/append_marker.hpp"
#include "solid/container_v2.hpp"
#include "solid_test_support.hpp"

#include <chrono>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using seedarc::experimental::internal::AppendFile;
using seedarc::experimental::internal::ScopedWriteFaults;
using seedarc::experimental::internal::WriteFaults;
using Action = RecoverSummary::Action;
constexpr const char *recipe = "solid/zstd-3/g1-r0/frame-16MiB";

PackOptions options_2() {
    auto o = pack_options(recipe, 1);
    o.format = 2;
    o.front_tables = true;
    return o;
}

// The archive, what an append adds, and the bytes the append gives.
struct Sample {
    fs::path archive;
    fs::path more;
    std::vector<char> before;
    std::vector<char> after;
};

std::expected<AppendSummary, seedarc::Error> grow(const Sample &s, std::stop_token stop = {}) {
    return append_in_place(s.archive, std::span{&s.more, 1}, options_2(), std::move(stop));
}

bool marked(const Sample &s) { return fs::exists(solid::marker_path(s.archive)); }

Sample make_sample(const fs::path &dir) {
    Sample s{dir / "a.sarc", dir / "more", {}, {}};
    write_all(dir / "in" / "one.txt", text("one ", 300));
    write_all(dir / "in" / "two.bin", noise(5000, 7));
    write_all(s.more / "three.txt", text("three ", 400));
    write_all(s.more / "sub" / "four.bin", noise(7000, 9));
    fs::create_directories(s.more / "hollow");
    check(pack_tree(dir / "in", s.archive, options_2()).has_value(), "in place: packs");
    const auto grown = dir / "new.sarc";
    check(append_tree(s.archive, s.more, grown, options_2()).has_value(), "in place: new archive");
    s.before = read_all(s.archive);
    s.after = read_all(grown);
    check(s.after.size() > s.before.size() &&
              std::ranges::equal(std::span{s.after}.first(s.before.size()), s.before),
          "in place: the new archive starts with the old one");
    return s;
}

// Changes the contents without changing which file it is, as an interrupted append would.
void set_contents(const fs::path &path, std::span<const char> bytes) {
    std::fstream out(path, std::ios::binary | std::ios::in | std::ios::out);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    fs::resize_file(path, bytes.size());
}

solid::AppendMarker marker_of(const Sample &s) {
    solid::AppendMarker m;
    const auto id = AppendFile::identity_of(s.archive);
    const auto old = solid::open_archive_bytes(std::as_bytes(std::span{s.before}));
    check(id && old, "in place: marker of the sample");
    if (id && old) {
        m = {*id, s.before.size(), old->index.additions.back().fingerprint};
    }
    return m;
}

void put_marker(const Sample &s, const solid::AppendMarker &m) {
    const auto bytes = solid::marker_bytes(m);
    std::vector<char> chars(bytes.size());
    std::memcpy(chars.data(), bytes.data(), bytes.size());
    write_all(solid::marker_path(s.archive), chars);
}

void same_bytes_tests(const fs::path &work) {
    const auto s = make_sample(work / "same");
    std::vector<std::uint64_t> sizes;
    bool guarded = true;
    WriteFaults watch;
    watch.max_bytes_per_write = 700; // short writes
    watch.after_append = [&](std::uint64_t size) {
        sizes.push_back(size);
        // While it grows: a whole marker lies there, readers see the old archive, and nobody
        // else can start an append.
        const auto m = solid::read_marker(s.archive);
        guarded = guarded && m && *m && **m == marker_of(s);
        if (size < s.after.size()) {
            const auto d = describe_archive(s.archive);
            guarded = guarded && d && d->archive_bytes == s.before.size() &&
                      d->unfinished_bytes == size - s.before.size();
        }
        guarded = guarded && !AppendFile::open(s.archive);
    };
    std::expected<AppendSummary, seedarc::Error> r;
    {
        const ScopedWriteFaults scoped{watch};
        r = grow(s);
    }
    check(r.has_value(), "in place: appends" + (r ? "" : ": " + r.error().message));
    check(guarded && sizes.size() > 10, "in place: marker, readers and lock at every write");
    check(read_all(s.archive) == s.after, "in place: the bytes of a new archive");
    check(!marked(s) && r && r->leftover.empty() && r->old_archive_bytes == s.before.size() &&
              r->added.archive_bytes == s.after.size(),
          "in place: no marker left, sizes reported");
    check(verify_archive(s.archive).has_value(), "in place: verifies");

    // Undo: only while the archive is exactly what the append left.
    if (r && r->undo) {
        auto other = *r->undo;
        other.archive.file[0] ^= std::byte{1};
        check_code(undo_append(s.archive, other), ErrorCode::output_conflict,
                   "undo refuses another file");
        other = *r->undo;
        other.new_fingerprint[0] ^= std::byte{1};
        check_code(undo_append(s.archive, other), ErrorCode::output_conflict,
                   "undo refuses other contents");
        auto longer = s.after;
        longer.push_back('x');
        set_contents(s.archive, longer);
        check_code(undo_append(s.archive, *r->undo), ErrorCode::output_conflict,
                   "undo refuses another size");
        check(read_all(s.archive) == longer, "a refused undo changes nothing");
        set_contents(s.archive, s.after);
        check(undo_append(s.archive, *r->undo).has_value() && read_all(s.archive) == s.before,
              "undo gives the old archive back");
        check_code(undo_append(s.archive, *r->undo), ErrorCode::output_conflict, "undo only once");
    } else {
        check(false, "in place: undo information");
    }

    // Three in a row, the archive itself among the inputs: left out.
    const auto inside = work / "inside";
    write_all(inside / "a.txt", text("a", 10));
    const auto archive = inside / "self.sarc";
    check(pack_tree(inside / "a.txt", archive, options_2()).has_value(), "in place: self packs");
    for (int i = 0; i < 3; ++i) {
        const auto name = "n" + std::to_string(i);
        fs::create_directories(work / "inside-more");
        fs::remove_all(work / "inside-more");
        write_all(work / "inside-more" / name, text(name, 20));
        const std::vector<fs::path> inputs{work / "inside-more" / name};
        check(append_in_place(archive, inputs, options_2()).has_value(), "in place: again");
    }
    auto below = options_2();
    below.into = "copy";
    // Seen once on Windows: another program's short-lived SELF.SARC.SEEDARC-APPEND.tmp, listed and
    // gone before it was opened. Refusing then is right, and nothing was written: try again.
    const auto before = read_all(archive);
    auto self = append_in_place(archive, std::span{&inside, 1}, below);
    for (int i = 0; i < 20 && !self && self.error().code == ErrorCode::io_error &&
                    self.error().message.contains(".SEEDARC-APPEND.tmp");
         ++i) {
        check(read_all(archive) == before, "in place: a refused append changes nothing");
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        self = append_in_place(archive, std::span{&inside, 1}, below);
    }
    check(self && self->added.files == 1,
          "in place: the archive leaves itself out: " +
              (self ? std::to_string(self->added.files) + " files" : self.error().message));
    const auto v = verify_archive(archive);
    check(v && v->files == 5, "in place: five additions verify");
}

// Every way to fail while writing: the old archive, byte for byte, and no marker.
void failure_tests(const fs::path &work) {
    const auto s = make_sample(work / "fail");
    const auto fails = [&](const WriteFaults &faults, ErrorCode code, const std::string &what,
                           std::stop_token stop = {}) {
        std::expected<AppendSummary, seedarc::Error> r;
        {
            const ScopedWriteFaults scoped{faults};
            r = grow(s, std::move(stop));
        }
        check_code(r, code, what);
        check(read_all(s.archive) == s.before && !marked(s), what + ": old archive, no marker");
    };
    const auto added = s.after.size() - s.before.size();
    std::size_t tried = 0;
    // From 76 on: below that the fault would hit the marker file itself (tested as well, at 0).
    for (std::uint64_t at = 0; at < added; at = at == 0 ? 76 : at + added / 12) {
        WriteFaults full;
        full.max_bytes_per_write = 256;
        full.fail_write_at = at;
        fails(full, ErrorCode::io_error, "disk full after " + std::to_string(at) + " bytes");
        ++tried;
    }
    check(tried >= 10, "disk full at many places");
    for (const std::size_t n : {std::size_t{1}, std::size_t{2}}) {
        WriteFaults flush;
        flush.fail_append_flush = n;
        fails(flush, ErrorCode::io_error, "flush " + std::to_string(n) + " fails");
    }
    WriteFaults changed;
    changed.corrupt_append_read_back = true;
    fails(changed, ErrorCode::integrity_error, "the appended bytes read back changed");
    for (const std::uint64_t at : {std::uint64_t{1}, added / 2, added}) {
        std::stop_source source;
        WriteFaults cancel;
        cancel.max_bytes_per_write = 256;
        cancel.after_append = [&](std::uint64_t size) {
            if (size - s.before.size() >= at) {
                source.request_stop();
            }
        };
        fails(cancel, ErrorCode::cancelled, "cancelled after " + std::to_string(at) + " bytes",
              source.get_token());
    }

    // Cutting back fails too: the marker stays, the archive reads as before, recover ends it.
    WriteFaults stuck;
    stuck.max_bytes_per_write = 256;
    stuck.fail_write_at = 1000;
    stuck.fail_append_truncate = true;
    {
        const ScopedWriteFaults scoped{stuck};
        const auto r = grow(s);
        check(!r && r.error().message.contains("undoing it failed"), "a failed undo is reported");
    }
    check(marked(s) && read_all(s.archive).size() > s.before.size(), "the marker stays");
    const auto d = describe_archive(s.archive);
    check(d && d->unfinished_bytes > 0 && d->archive_bytes == s.before.size(),
          "after a failed undo the archive reads as before");
    check_code(grow(s), ErrorCode::integrity_error, "no new append before recovering");
    const auto r = recover_append(s.archive);
    check(r && r->action == Action::cut_back && r->archive_bytes == s.before.size() &&
              read_all(s.archive) == s.before && !marked(s),
          "recover cuts back");

    // Refused before anything is written.
    check_code(append_in_place(s.archive, std::span{&s.archive, 0}, options_2()),
               ErrorCode::invalid_argument, "nothing to append");
    const auto in = s.archive.parent_path() / "in";
    check_code(append_in_place(s.archive, std::span{&in, 1}, options_2()),
               ErrorCode::output_conflict, "paths already there");
    const auto one = s.archive.parent_path() / "one.sarc";
    check(pack_tree(in, one, pack_options(recipe, 1)).has_value(), "in place: version 1 packs");
    const auto v1 = read_all(one);
    check_code(append_in_place(one, std::span{&s.more, 1}, pack_options(recipe, 1)),
               ErrorCode::unsupported_feature, "version 1 is not appended to in place");
    check_code(recover_append(one), ErrorCode::unsupported_feature, "nor recovered");
    check(read_all(one) == v1, "version 1 unchanged");
    fs::permissions(s.archive,
                    fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove);
#ifndef _WIN32
    if (::geteuid() != 0) // root may write anyway
#endif
        check_code(grow(s), ErrorCode::unsupported_feature, "a read-only archive");
    fs::permissions(s.archive, fs::perms::owner_write, fs::perm_options::add);
    std::error_code ec;
    fs::create_hard_link(s.archive, s.archive.parent_path() / "second.sarc", ec);
    if (!ec) {
        check_code(grow(s), ErrorCode::unsupported_feature, "an archive with two names");
        fs::remove(s.archive.parent_path() / "second.sarc");
    }
    {
        const auto held = AppendFile::open(s.archive);
        check(held.has_value(), "in place: held");
        check_code(grow(s), ErrorCode::io_error, "an archive in use");
    }
    check(read_all(s.archive) == s.before && !marked(s), "refusals change nothing");
}

// The process dies: the file ends anywhere, its new part whole, torn or zeros.
void interruption_tests(const fs::path &work) {
    const auto s = make_sample(work / "cut");
    const auto marker = marker_of(s);
    const auto old = s.before.size();
    const auto added = s.after.size() - old;
    std::size_t tried = 0, wrong = 0;
    const auto interrupted = [&](const std::vector<char> &bytes) {
        set_contents(s.archive, bytes);
        put_marker(s, marker);
        const auto d = describe_archive(s.archive);
        const auto v = verify_archive(s.archive);
        const auto held = read_all(s.archive); // reading changes nothing
        const auto refused = grow(s);
        const auto r = recover_append(s.archive);
        const bool ok = d && d->archive_bytes == old && d->unfinished_bytes == bytes.size() - old &&
                        v && v->files == 2 && held == bytes && !refused && r &&
                        r->action == Action::cut_back && r->removed_bytes == bytes.size() - old &&
                        read_all(s.archive) == s.before && !marked(s);
        ++tried;
        wrong += ok ? 0 : 1;
    };
    // Every length near both ends (the index, the footer), steps between.
    const auto end_part = added - 80;
    for (std::size_t n = 1; n < added;
         n += (n < 40 || n >= end_part) ? 1 : std::min<std::size_t>(211, end_part - n)) {
        auto bytes = s.after;
        bytes.resize(old + n);
        interrupted(bytes);
        if (n % 5 == 0) { // the size reached the disk, the last bytes did not
            bytes.resize(old + n / 2);
            bytes.resize(old + n, '\0');
            interrupted(bytes);
        }
    }
    check(tried > 150 && wrong == 0, "interrupted at " + std::to_string(tried) + " places, " +
                                         std::to_string(wrong) + " not put back");

    // Before the first byte, and after the last: only the marker is left.
    for (const auto *bytes : {&s.before, &s.after}) {
        set_contents(s.archive, *bytes);
        put_marker(s, marker);
        const auto d = describe_archive(s.archive);
        check(d && d->unfinished_bytes == 0 && d->archive_bytes == bytes->size(),
              "a marker beside a complete archive does not matter");
        const auto r = recover_append(s.archive);
        check(r && r->action == Action::marker_removed && read_all(s.archive) == *bytes &&
                  !marked(s),
              "recover removes the marker alone");
        const auto again = recover_append(s.archive);
        check(again && again->action == Action::nothing, "nothing left to recover");
    }
    // The next append does that by itself.
    set_contents(s.archive, s.before);
    put_marker(s, marker);
    check(grow(s).has_value() && read_all(s.archive) == s.after && !marked(s),
          "an append after a finished one with its marker left");

    // Markers that are not this archive's: refused, everything stays.
    auto torn = s.after;
    torn.resize(old + added / 2);
    const auto kept = [&](const std::string &what, ErrorCode code) {
        const auto held = read_all(solid::marker_path(s.archive));
        check(!describe_archive(s.archive), what + ": not read past");
        check_code(recover_append(s.archive), code, what);
        check(!grow(s) && read_all(s.archive) == torn &&
                  read_all(solid::marker_path(s.archive)) == held,
              what + ": nothing changed");
        fs::remove(solid::marker_path(s.archive));
    };
    set_contents(s.archive, torn);
    auto other = marker;
    other.archive.file[3] ^= std::byte{1};
    put_marker(s, other);
    kept("a marker of another file", ErrorCode::output_conflict);
    other = marker;
    other.fingerprint[3] ^= std::byte{1};
    put_marker(s, other);
    kept("a marker with another fingerprint", ErrorCode::integrity_error);
    other = marker;
    other.size = torn.size() + 1;
    put_marker(s, other);
    kept("a marker with a size beyond the file", ErrorCode::malformed_archive);
    other = marker;
    --other.size;
    put_marker(s, other);
    kept("a marker with a size that is no end", ErrorCode::malformed_archive);
    write_all(solid::marker_path(s.archive), text("mine", 3));
    kept("a file that is no marker", ErrorCode::output_conflict);
    check(!describe_archive(s.archive) && !recover_append(s.archive),
          "torn without a marker: not read, not cut");

    // Damage in the old part is not taken for an interruption.
    torn[old / 2] = static_cast<char>(torn[old / 2] ^ 1);
    torn[old - 1] = static_cast<char>(torn[old - 1] ^ 1);
    set_contents(s.archive, torn);
    put_marker(s, marker);
    check(!describe_archive(s.archive) && !recover_append(s.archive) &&
              read_all(s.archive) == torn && marked(s),
          "a damaged old archive is left alone");
}

#ifdef _WIN32
// Another program has the archive open, as a virus scanner has a file that was just written.
void in_use_tests(const fs::path &work) {
    write_all(work / "used" / "in" / "a.txt", text("first ", 500));
    write_all(work / "used" / "more" / "b.txt", text("second ", 500));
    const auto archive = work / "used" / "a.sarc";
    check(pack_tree(work / "used" / "in", archive, options_2()).has_value(), "in use: pack");
    const auto before = read_all(archive);
    const auto hold = [&] {
        const HANDLE h = CreateFileW(archive.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(h != INVALID_HANDLE_VALUE, "in use: hold the archive");
        return h;
    };
    const auto append = [&] {
        return append_in_place(archive, std::vector{work / "used" / "more"}, options_2());
    };
    HANDLE held = hold();
    const auto refused = append();
    CloseHandle(held);
    check_code(refused, ErrorCode::io_error, "in use: held all the time");
    check(read_all(archive) == before && !fs::exists(solid::marker_path(archive)),
          "in use: a refusal changes nothing");

    held = hold();
    std::jthread release{[held] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        CloseHandle(held);
    }};
    const auto done = append();
    check(done.has_value(), "in use: let go after a moment");
    check(verify_archive(archive).has_value() && read_all(archive).size() > before.size(),
          "in use: appended after waiting");
}
#endif
} // namespace

void append_in_place_tests(const fs::path &work) {
    same_bytes_tests(work);
    failure_tests(work);
    interruption_tests(work);
#ifdef _WIN32
    in_use_tests(work);
#endif
}
#endif
} // namespace solid_test
