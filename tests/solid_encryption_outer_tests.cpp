// SPDX-License-Identifier: GPL-3.0-or-later
// What lies around the sealed part of an encrypted archive (ADR-0034 section 7): recovery data and
// volumes. Decrypted, the result of every command is what the command makes of the plain archive;
// repairing, slicing and joining need no password and give back the same bytes; salvage finds with
// it whatever is still whole, and never anything wrong.
#include "codec/crypto.hpp"
#include "filesystem/append_file.hpp"
#include "solid/append_marker.hpp"
#include "solid/encryption.hpp"
#include "solid/pack.hpp"
#include "solid/volumes.hpp"
#include "solid_test_support.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <set>

namespace solid_test {
#if defined(_WIN32) || defined(__linux__)
namespace {
using Paths = std::vector<fs::path>;
using Chars = std::vector<char>;
const std::string secret = "correct horse";
constexpr const char *zstd = "solid/zstd-1/g1-r0/frame-16MiB";
constexpr solid::KeyCost cheap{solid::min_key_memory_kib, 1};
constexpr auto least = min_volume_bytes;

template <class T>
bool ok(const std::expected<T, seedarc::Error> &r, const std::string &description) {
    check(r.has_value(), description + (r ? "" : " (got " + r.error().message + ")"));
    return r.has_value();
}
template <class T>
void says(const std::expected<T, seedarc::Error> &r, std::string_view message,
          const std::string &description) {
    check(!r && r.error().message == message,
          description + (r ? " (got success)" : " (got " + r.error().message + ")"));
}
PackOptions options_2() {
    auto o = pack_options(zstd, 2);
    o.format = 2;
    o.front_tables = true;
    return o;
}
Recovery percent(std::uint16_t value) { return {Recovery::Kind::percent, value}; }
Recovery lost_volumes(std::uint16_t value) { return {Recovery::Kind::volumes, value}; }

bool lock(const fs::path &from, const fs::path &to, std::optional<bool> padded = std::nullopt) {
    EncryptOptions o;
    o.padding = padded;
    return ok(solid::encrypt_archive_with(from, to, secret, o, {cheap, codec::random_bytes}, {}),
              "outer: encrypt " + solid::utf8(to.filename()));
}
std::expected<PackSummary, seedarc::Error> pack_locked(const fs::path &in, const fs::path &to,
                                                       PackOptions o) {
    o.password = secret;
    solid::PackHooks hooks;
    hooks.encrypt = {cheap, codec::random_bytes};
    return solid::pack_tree_with(std::span{&in, 1}, to, o, hooks, {});
}
std::vector<solid::EncryptedArchive::Segment> segments_of(const fs::path &path) {
    const auto a = solid::open_any(path);
    if (!ok(a, "outer: open " + solid::utf8(path.filename())) || !a->locked) {
        return {};
    }
    const auto s = a->locked->archive.segments();
    return {s.begin(), s.end()};
}
using Tree = std::map<std::string, Chars>;
Tree tree_of(const fs::path &root) {
    Tree out;
    if (!fs::exists(root)) {
        return out;
    }
    for (const auto &e : fs::recursive_directory_iterator(root)) {
        if (e.is_regular_file()) {
            out[solid::utf8(fs::relative(e.path(), root))] = read_all(e.path());
        }
    }
    return out;
}
void spoil(Chars &bytes, std::uint64_t at, std::uint64_t size) {
    for (auto i = at; i < std::min<std::uint64_t>(at + size, bytes.size()); ++i) {
        bytes[static_cast<std::size_t>(i)] ^= 0x5a;
    }
}
std::uint32_t volumes_at(const fs::path &name) {
    std::uint32_t n = 0;
    while (fs::exists(volume_path(name, n + 1))) {
        ++n;
    }
    return n;
}
void remove_archive(const fs::path &name) {
    fs::remove(name);
    for (auto n = volumes_at(name); n > 0; --n) {
        fs::remove(volume_path(name, n));
    }
}

struct Inputs {
    fs::path dir, in, more, last;
};
Inputs inputs(const fs::path &dir) {
    const Inputs s{dir, dir / "in", dir / "more", dir / "last"};
    make_tree(s.in);
    write_all(s.in / "large.bin", noise(300'000, 51));
    write_all(s.more / "added" / "one.txt", text("one more ", 5000));
    write_all(s.more / "added" / "noise.bin", noise(170'000, 52));
    write_all(s.last / "last.txt", text("the last ", 900));
    return s;
}

// The recovery data and volumes a command is asked for, or finds.
struct Outside {
    std::string name;
    std::optional<Recovery> recovery;
    std::optional<std::uint64_t> volumes;
};

// `locked` made from the encrypted archive as `plain` from the plain one.
void compare(const fs::path &locked, const fs::path &plain, bool volumes, const std::string &name) {
    const auto dir = locked.parent_path();
    const auto at = [&](const fs::path &p) { return volumes ? volume_path(p, 1) : p; };
    const auto back = dir / "back.sarc", joined = dir / "joined.sarc";
    if (!fs::exists(at(locked)) || !fs::exists(at(plain))) {
        check(false, name + ": both are there");
        return;
    }
    if (volumes) {
        ok(join_archive(at(plain), joined), name + ": join the plain one");
    }
    if (ok(decrypt_archive(at(locked), back, secret), name + ": decrypt")) {
        check(read_all(back) == read_all(volumes ? joined : plain), name + ": the same archive");
    }
    VerifyOptions v;
    v.password = secret;
    const auto r = verify_archive(at(locked), v);
    const auto l = describe_archive(at(locked), secret);
    const auto p = describe_archive(at(plain));
    if (ok(r, name + ": verify") && ok(l, name + ": describe") && ok(p, name + ": plain")) {
        std::uint64_t recovery = 0;
        for (std::size_t g = 0; g < l->generations.size() && g < p->generations.size(); ++g) {
            const auto &a = l->generations[g], &b = p->generations[g];
            recovery += a.recovery_bytes;
            check(a.recovery == b.recovery && a.recovery_volume_size == b.recovery_volume_size &&
                      (a.recovery_bytes != 0) == (b.recovery_bytes != 0),
                  name + ": the recovery data told");
        }
        check(l->encrypted && l->volume_size == p->volume_size && (l->volumes != 0) == volumes &&
                  l->volumes == r->volumes && recovery == r->recovery_bytes,
              name + ": the volumes told");
    }
    const auto whole = check_repair(at(locked));
    const auto same = check_repair(at(plain)); // without any recovery data both are refused
    check((!whole && !same && whole.error().code == same.error().code) ||
              (whole && same && whole->intact() && whole->encrypted && !whole->contents_checked),
          name + ": nothing to repair");
    remove_archive(back);
    remove_archive(joined);
    remove_archive(locked);
    remove_archive(plain);
}

void same_results_tests(const fs::path &work) {
    const auto s = inputs(work / "outer-same");
    const auto plain = s.dir / "p.sarc", locked = s.dir / "l.sarc";
    const auto other = s.dir / "o.sarc", other_locked = s.dir / "ol.sarc";
    const auto first = s.dir / "first.sarc";
    auto o = options_2();
    o.recovery = percent(7);
    if (!ok(pack_tree(s.in, first, o), "outer: pack")) {
        return;
    }
    o.recovery = percent(30);
    if (!ok(append_tree(first, s.more, plain, o), "outer: append") ||
        !ok(pack_tree(s.last, other, options_2()), "outer: pack another") ||
        !lock(plain, locked, true) || !lock(other, other_locked)) {
        return;
    }
    // Recovery data moves out when an archive is encrypted and back in when it is decrypted.
    const auto parts = segments_of(locked);
    check(parts.size() == 2 && parts[0].recovery.value == 7 && parts[1].recovery.value == 30 &&
              parts[0].recovery_bytes > 0 && parts[0].padded,
          "outer: the settings are in the heads");
    if (ok(decrypt_archive(locked, s.dir / "back.sarc", secret), "outer: decrypt")) {
        check(read_all(s.dir / "back.sarc") == read_all(plain), "outer: and back in");
        fs::remove(s.dir / "back.sarc");
    }
    EncryptOptions change;
    change.password = secret;
    if (ok(solid::encrypt_archive_with(locked, s.dir / "new.sarc", "new", change,
                                       {cheap, codec::random_bytes}, {}),
           "outer: a new password") &&
        ok(decrypt_archive(s.dir / "new.sarc", s.dir / "back.sarc", std::string{"new"}),
           "outer: decrypt with it")) {
        check(read_all(s.dir / "back.sarc") == read_all(plain), "outer: the same archive");
        check(segments_of(s.dir / "new.sarc").at(1).padded, "outer: still padded");
        fs::remove(s.dir / "back.sarc");
    }

    const auto out = s.dir / "out.sarc", want = s.dir / "want.sarc";
    const std::vector<Outside> kinds{{"as before", {}, {}},
                                     {"other recovery data", percent(12), {}},
                                     {"none", Recovery{}, {}},
                                     {"volumes", {}, least},
                                     {"volumes that may be lost", lost_volumes(2), least}};
    for (const auto &k : kinds) {
        const auto both = [&](const std::string &what, const auto &run) {
            const auto name = what + ", " + k.name;
            const auto p = run(false, want);
            const auto l = run(true, out);
            if (ok(p, name + ", plain") && ok(l, name)) {
                compare(out, want, k.volumes.has_value(), name);
            }
        };
        const auto from = [&](bool l) { return l ? locked : plain; };
        const auto pack_options_for = [&](bool l) {
            auto x = options_2();
            x.recovery = k.recovery;
            x.volume_size = k.volumes;
            if (l) {
                x.password = secret;
            }
            return x;
        };
        both("pack", [&](bool l, const fs::path &to) {
            auto x = pack_options_for(l);
            x.password.reset();
            auto r = l ? pack_locked(s.in, to, x) : pack_tree(s.in, to, x);
            if (l && r) {
                const auto d = describe_archive(k.volumes ? volume_path(to, 1) : to, secret);
                check(d && d->generations[0].recovery_bytes == r->recovery_bytes &&
                          d->archive_bytes == r->archive_bytes && d->volumes == r->volumes &&
                          (r->max_frame_volumes > 0) == k.volumes.has_value(),
                      "pack, " + k.name + ": the summary");
            }
            return r;
        });
        both("append", [&](bool l, const fs::path &to) {
            const auto r = append_tree(from(l), s.last, to, pack_options_for(l));
            if (l && r) {
                const auto d = describe_archive(k.volumes ? volume_path(to, 1) : to, secret);
                check(d && d->generations.back().recovery_bytes == r->added.recovery_bytes,
                      "append, " + k.name + ": the summary");
            }
            return r;
        });
        both("consolidate", [&](bool l, const fs::path &to) {
            auto x = pack_options_for(l);
            x.recipe.clear();
            return consolidate_archive(from(l), to, x);
        });
        const auto moving = [&](bool l) {
            GenerationsOptions g;
            g.recovery = k.recovery;
            g.volume_size = k.volumes;
            if (l) {
                g.password = secret;
            }
            return g;
        };
        both("split", [&](bool l, const fs::path &to) {
            const std::vector<std::uint32_t> one{1};
            return split_archive(from(l), one, to, moving(l));
        });
        both("splice", [&](bool l, const fs::path &to) {
            return splice_archives(l ? Paths{locked, other_locked} : Paths{plain, other}, to,
                                   moving(l));
        });
        both("splice after a plain one", [&](bool l, const fs::path &to) {
            return splice_archives(l ? Paths{other, locked} : Paths{other, plain}, to, moving(l));
        });
        if (k.recovery) {
            both("protect", [&](bool l, const fs::path &to) {
                return protect_archive(from(l), to, moving(l));
            });
        }
        both("remove", [&](bool l, const fs::path &to) {
            RemoveOptions r;
            r.recovery = k.recovery;
            r.volume_size = k.volumes;
            if (l) {
                r.password = secret;
            }
            const std::vector<std::string> path{"added/one.txt"};
            return remove_from_archive(from(l), path, to, r);
        });
    }
    // Volumes as they were for lost ones: kept when an archive in volumes is decrypted.
    auto v = options_2();
    v.volume_size = least;
    v.recovery = lost_volumes(1);
    if (ok(pack_tree(s.in, want, v), "outer: volumes") && lock(volume_path(want, 1), out) &&
        ok(decrypt_archive(out, s.dir / "back.sarc", secret), "outer: from volumes") &&
        ok(join_archive(volume_path(want, 2), s.dir / "joined.sarc"), "outer: joined")) {
        check(read_all(s.dir / "back.sarc") == read_all(s.dir / "joined.sarc"),
              "outer: volumes, encrypted and back");
    }
    check(!leftovers(s.dir), "outer: nothing left behind");
}

// Nobody is asked for a password, and the bytes come out as they were.
void slice_and_join_tests(const fs::path &work) {
    const auto s = inputs(work / "outer-slice");
    for (const bool protect : {false, true}) {
        const auto name = std::string{"slice"} + (protect ? ", with recovery data" : "");
        const auto one = s.dir / (protect ? "r.sarc" : "a.sarc");
        const auto cut = s.dir / (protect ? "rc.sarc" : "c.sarc");
        const auto again = s.dir / (protect ? "rg.sarc" : "g.sarc");
        const auto back = s.dir / (protect ? "rb.sarc" : "b.sarc");
        auto o = options_2();
        if (protect) {
            o.recovery = percent(10);
        }
        if (!ok(pack_locked(s.in, one, o), name + ": pack") ||
            !ok(slice_archive(one, cut, least), name) ||
            !ok(slice_archive(volume_path(cut, 2), again, least + 1000), name + " again") ||
            !ok(join_archive(volume_path(again, 1), back), name + ": join")) {
            continue;
        }
        check(volumes_at(cut) >= 5 && read_all(back) == read_all(one), name + ": the same bytes");
        check(is_encrypted_archive(volume_path(cut, 3)) == true, name + ": told from any volume");
        ExtractOptions x;
        x.password = secret;
        if (ok(extract_archive(volume_path(cut, 1), s.dir / "x", {}, x), name + ": extract")) {
            check(tree_of(s.dir / "x") == tree_of(s.in), name + ": the files");
        }
        fs::remove_all(s.dir / "x");
        says(verify_archive(volume_path(cut, 1)), seedarc::password_needed, name + ": asks");
        // Damage is seen from outside: by the volume's hash, or by the recovery data.
        auto bytes = read_all(volume_path(cut, 2));
        spoil(bytes, 5000, 1);
        write_all(volume_path(cut, 2), bytes);
        check(!join_archive(volume_path(cut, 1), s.dir / "bad.sarc"), name + ": a damaged volume");
        if (protect) {
            bytes = read_all(one);
            spoil(bytes, 100'000, 1);
            write_all(s.dir / "damaged.sarc", bytes);
            check(!slice_archive(s.dir / "damaged.sarc", s.dir / "bad.sarc", least),
                  name + ": a damaged archive");
        }
        // Volumes of two archives do not make one.
        fs::copy_file(volume_path(again, 2), volume_path(cut, 2),
                      fs::copy_options::overwrite_existing);
        check(!join_archive(volume_path(cut, 1), s.dir / "bad.sarc"), name + ": a foreign volume");
    }
    check(!fs::exists(s.dir / "bad.sarc") && !fs::exists(volume_path(s.dir / "bad.sarc", 1)) &&
              !leftovers(s.dir),
          "slice: nothing left behind");
}

void repair_tests(const fs::path &work) {
    const auto s = inputs(work / "outer-repair");
    auto o = options_2();
    o.recovery = percent(20);
    const auto first = s.dir / "first.sarc", good = s.dir / "good.sarc";
    const auto bad = s.dir / "bad.sarc", out = s.dir / "out.sarc";
    if (!ok(pack_locked(s.in, first, o), "repair: pack")) {
        return;
    }
    o.password = secret;
    if (!ok(append_tree(first, s.more, good, o), "repair: append")) {
        return;
    }
    const auto whole = read_all(good);
    const auto parts = segments_of(good);
    if (parts.size() != 2) {
        return;
    }
    const auto end = parts[0].end(), size = std::uint64_t{whole.size()};
    RepairOptions knows;
    knows.password = secret;
    struct Damage {
        std::string name;
        std::uint64_t at, size;
    };
    for (const auto &d : std::vector<Damage>{{"the header", 0, 32},
                                             {"the key parameters", 40, 1},
                                             {"the first head", 128, 64},
                                             {"header, parameters and head", 0, 192},
                                             {"some blocks", 70'000, 9'000},
                                             {"the first end mark", end - 44, 44},
                                             {"mark and head", end - 44, 108},
                                             {"the second head", end, 64},
                                             {"the last end mark", size - 44, 44},
                                             {"a block of the second", end + 50'000, 3'000}}) {
        auto bytes = whole;
        spoil(bytes, d.at, d.size);
        write_all(bad, bytes);
        check(may_be_repairable(bad) || d.at < 32, "repair: may help with " + d.name);
        const auto c = check_repair(bad);
        check(c && !c->intact() && c->encrypted && !c->contents_checked && c->unprotected == 0,
              "repair: --check of " + d.name + (c ? "" : " (" + c.error().message + ")"));
        for (const auto &options : {RepairOptions{}, knows}) {
            const auto r = repair_archive(bad, out, options);
            if (ok(r, "repair: " + d.name)) {
                check(r->contents_checked == options.password.has_value() && r->written == 1 &&
                          read_all(out) == whole,
                      "repair: the same bytes, " + d.name);
            }
            fs::remove(out);
        }
    }
    knows.password = "wrong";
    says(check_repair(bad, knows), seedarc::wrong_password, "repair: a wrong password");
    knows.password = secret;
    const auto same = repair_archive(good, out);
    check(same && same->intact() && !fs::exists(out), "repair: nothing to do");
    // Something behind it, as of an append that was not finished.
    auto bytes = whole;
    bytes.resize(bytes.size() + 5'000, 'x');
    write_all(bad, bytes);
    if (const auto r = repair_archive(bad, out); ok(r, "repair: more behind it")) {
        check(r->left_out_bytes == 5'000 && read_all(out) == whole, "repair: left out");
    }
    fs::remove(out);
    bytes = whole;
    spoil(bytes, 1'000, 250'000);
    write_all(bad, bytes);
    check_code(repair_archive(bad, out), ErrorCode::integrity_error, "repair: too much");

    // A generation without recovery data: what is wrong there only the password can tell.
    o.recovery = Recovery{};
    const auto half = s.dir / "half.sarc";
    if (ok(append_tree(first, s.more, half, o), "repair: a second without")) {
        bytes = read_all(half);
        const auto at = segments_of(half).at(1).head_at + 64 + 10'000;
        const auto original = bytes;
        spoil(bytes, 5'000, 10);
        write_all(bad, bytes);
        if (const auto r = repair_archive(bad, out, knows); ok(r, "repair: the first of two")) {
            check(r->unprotected == 1 && r->contents_checked && read_all(out) == original,
                  "repair: the second as it is");
        }
        fs::remove(out);
        spoil(bytes, at, 1);
        write_all(bad, bytes);
        const auto blind = check_repair(bad);
        check(blind && blind->unprotected == 1 && !blind->contents_checked,
              "repair: says what was not checked");
        check_code(check_repair(bad, knows), ErrorCode::integrity_error,
                   "repair: with the password it is found");
    }
    auto open = options_2();
    open.recovery = percent(5);
    if (ok(pack_tree(s.in, s.dir / "plain.sarc", open), "repair: plain")) {
        check_code(check_repair(s.dir / "plain.sarc", knows), ErrorCode::invalid_argument,
                   "repair: a password for a plain archive");
        const auto r = check_repair(s.dir / "plain.sarc");
        check(r && !r->encrypted && r->contents_checked, "repair: a plain archive as ever");
    }
    check(!fs::exists(out) && !leftovers(s.dir), "repair: nothing left behind");

    // Any two volumes.
    const auto vdir = s.dir / "v", nowhere = s.dir / "new";
    fs::create_directories(vdir);
    const auto name = vdir / "v.sarc";
    o = options_2();
    o.volume_size = least;
    o.recovery = lost_volumes(2);
    if (!ok(pack_locked(s.in, name, o), "repair: volumes")) {
        return;
    }
    o.password = secret;
    const Paths more{s.more};
    if (!ok(append_in_place(volume_path(name, 1), more, o), "repair: more volumes")) {
        return;
    }
    const auto count = volumes_at(name);
    std::vector<Chars> all;
    for (std::uint32_t n = 1; n <= count; ++n) {
        all.push_back(read_all(volume_path(name, n)));
    }
    check(count >= 10, "repair: " + std::to_string(count) + " volumes");
    std::size_t tried = 0, wrong = 0;
    for (std::uint32_t a = 1; a <= count; ++a) {
        for (std::uint32_t b = a + 1; b <= count; b += (b < a + 2 || b + 1 == count) ? 1 : 3) {
            fs::remove(volume_path(name, a));
            fs::remove(volume_path(name, b));
            const auto left = volume_path(name, a == 1 ? (b == 2 ? 3 : 2) : 1);
            const auto r = repair_archive(left, nowhere);
            const bool fine = r && r->volumes == std::vector<std::uint32_t>{a, b} &&
                              r->written == 2 &&
                              read_all(volume_path(nowhere / "v.sarc", a)) == all[a - 1] &&
                              read_all(volume_path(nowhere / "v.sarc", b)) == all[b - 1];
            if (!fine && wrong == 0) {
                check(false, "repair: volumes " + std::to_string(a) + " and " + std::to_string(b) +
                                 (r ? "" : " (" + r.error().message + ")"));
            }
            ++tried;
            wrong += fine ? 0 : 1;
            fs::remove_all(nowhere);
            write_all(volume_path(name, a), all[a - 1]);
            write_all(volume_path(name, b), all[b - 1]);
        }
    }
    check(wrong == 0, "repair: " + std::to_string(tried) + " pairs of volumes, " +
                          std::to_string(wrong) + " not brought back");
    for (std::uint32_t n = 2; n <= 4; ++n) {
        fs::remove(volume_path(name, n));
    }
    check_code(repair_archive(volume_path(name, 1), nowhere), ErrorCode::integrity_error,
               "repair: three volumes are too many");
    check(!fs::exists(nowhere), "repair: no folder left behind");
}

// Whatever is saved is right; `need`: what must be there.
std::optional<SalvageSummary> save(const fs::path &archive, const Tree &original,
                                   const std::set<std::string> &need, const std::string &name) {
    const auto out = archive.parent_path() / "saved";
    ExtractOptions x;
    x.password = secret;
    const auto r = salvage_archive(archive, out, x);
    if (!r) {
        check(need.empty(), "salvage: " + name + " (got " + r.error().message + ")");
        check(!fs::exists(out), "salvage: nothing written, " + name);
        return std::nullopt;
    }
    const auto got = tree_of(out);
    check(std::ranges::all_of(got,
                              [&](const auto &f) {
                                  const auto it = original.find(f.first);
                                  return it != original.end() && it->second == f.second;
                              }),
          "salvage: only what is right, " + name);
    for (const auto &path : need) {
        check(got.contains(path), "salvage: " + path + " saved, " + name);
    }
    check(!r->complete() || got == original, "salvage: complete only when it is, " + name);
    fs::remove_all(out);
    return *r;
}

// A plain archive with an encrypted one packed in it is a plain one, whatever its header has
// become.
void nested_tests(const Inputs &s) {
    const auto dir = s.dir / "nested";
    fs::create_directories(dir / "in");
    if (!ok(pack_locked(s.last, dir / "in" / "locked.sarc", options_2()), "nested: encrypted") ||
        !ok(pack_tree(dir / "in", dir / "plain.sarc", options_2()), "nested: pack")) {
        return;
    }
    auto bytes = read_all(dir / "plain.sarc");
    spoil(bytes, 0, 32);
    write_all(dir / "plain.sarc", bytes);
    if (ok(salvage_archive(dir / "plain.sarc", dir / "out", {}), "nested: no password asked")) {
        check(tree_of(dir / "out") == tree_of(dir / "in"), "nested: the encrypted one is a file");
    }
}

void rescue_tests(const fs::path &work) {
    const auto s = inputs(work / "outer-salvage");
    nested_tests(s);
    Tree original;
    std::set<std::string> every, of_first, of_second;
    for (const auto &[root, mine] : {std::pair{s.in, &of_first}, {s.more, &of_second}}) {
        for (auto &[path, bytes] : tree_of(root)) {
            original[path] = bytes;
            mine->insert(path);
            every.insert(path);
        }
    }
    for (const bool padded : {false, true}) {
        for (const bool guarded : {false, true}) {
            const auto kind =
                std::string{padded ? "padded" : "bare"} + (guarded ? " with recovery data" : "");
            const auto dir = s.dir / (std::string{padded ? "p" : "b"} + (guarded ? "r" : "n"));
            fs::create_directories(dir);
            auto o = options_2();
            o.padding = padded;
            if (guarded) {
                o.recovery = percent(5);
            }
            const auto first = dir / "first.sarc", good = dir / "good.sarc", bad = dir / "bad.sarc";
            if (!ok(pack_locked(s.in, first, o), "salvage: pack")) {
                continue;
            }
            o.password = secret;
            if (!ok(append_tree(first, s.more, good, o), "salvage: append")) {
                continue;
            }
            const auto whole = read_all(good);
            const auto parts = segments_of(good);
            if (parts.size() != 2) {
                continue;
            }
            const auto second = parts[1].head_at, size = std::uint64_t{whole.size()};
            const auto copy = [&](std::size_t i) { // of the parameters and the head
                return parts[i].end() - 44 - parts[i].recovery_bytes - 160;
            };
            const auto damaged = [&](std::vector<std::pair<std::uint64_t, std::uint64_t>> places) {
                auto bytes = whole;
                for (const auto &[at, n] : places) {
                    spoil(bytes, at, n);
                }
                write_all(bad, bytes);
            };
            const auto full = [&](const std::string &what) {
                const auto r = save(bad, original, every, kind + ", " + what);
                check(r && r->complete(), "salvage: everything, " + kind + ", " + what);
            };
            damaged({});
            full("whole");
            says(salvage_archive(bad, dir / "x", {}), seedarc::password_needed,
                 "salvage: asks for the password");
            ExtractOptions x;
            x.password = "wrong";
            says(salvage_archive(bad, dir / "x", x), seedarc::wrong_password,
                 "salvage: a wrong password");
            damaged({{0, 32}});
            full("no header");
            says(salvage_archive(bad, dir / "x", {}), seedarc::password_needed,
                 "salvage: asks for it without a header too");
            damaged({{32, 96}});
            full("no key parameters");
            damaged({{0, 192}});
            full("nothing in front");
            damaged({{second, 64}});
            full("no second head");
            damaged({{parts[0].end() - 44, 44}});
            full("no first end mark");
            damaged({{size - 44, 44}});
            full("no last end mark");
            damaged({{parts[0].end() - 44, 108}, {size - 44, 44}, {0, 192}});
            full("no marks and heads");
            damaged({{copy(0), 160}, {copy(1), 160}});
            full("no copies");
            // A head with a true checksum behind the archive that belongs nowhere.
            for (const std::uint32_t number : {2U, 513U}) {
                std::vector<std::byte> stray(parts[1].head.begin(), parts[1].head.end());
                stray.resize(60);
                stray[16] = static_cast<std::byte>(number);
                stray[17] = static_cast<std::byte>(number >> 8U);
                solid::put(stray, crc32c(stray), 4);
                auto bytes = whole;
                std::ranges::transform(stray, std::back_inserter(bytes),
                                       [](std::byte b) { return static_cast<char>(b); });
                write_all(bad, bytes);
                const auto r_stray = save(bad, original, every, kind + ", a stray head");
                check(r_stray.has_value(), "salvage: with a stray head, " + kind);
            }
            damaged({{copy(1), 160}, {size - 44, 44}});
            if (guarded) { // a copy of the end mark is in the recovery data's tables
                full("no copy and end mark");
            } else {
                save(bad, original, every, kind + ", no copy and end mark");
            }
            // Head and copy both gone: this addition, and the next one's key with it.
            damaged({{second, 64}, {copy(1), 160}});
            auto r = save(bad, original, of_first, kind + ", the second addition lost");
            check(r && !r->complete() && r->unexplained_bytes > 0, "salvage: and says so, " + kind);
            damaged({{128, 64}, {copy(0), 160}});
            check(!save(bad, original, {}, kind + ", the first addition lost"),
                  "salvage: without the first head nothing can be read, " + kind);
            damaged({{32, 96}, {copy(0), 160}, {copy(1), 160}});
            check(!save(bad, original, {}, kind + ", no parameters anywhere"),
                  "salvage: without key parameters nothing can be read, " + kind);
            // One block: only the files in it.
            damaged({{second + 64 + 65'552 + 100, 1}});
            r = save(bad, original, of_first, kind + ", a block of the second");
            check(r && !r->complete(), "salvage: something is lost, " + kind);
            // The last block of the first addition: the second one says itself where it starts.
            damaged({{copy(0) - 200, 200}});
            save(bad, original, of_second, kind + ", the end of the first");
            // Cut anywhere.
            for (std::uint64_t at = 10; at < size; at += size / 23 + 1) {
                auto bytes = whole;
                bytes.resize(static_cast<std::size_t>(at));
                write_all(bad, bytes);
                save(bad, original, at > second ? of_first : std::set<std::string>{},
                     kind + ", cut at " + std::to_string(at));
            }
            // Bytes changed anywhere.
            for (std::uint64_t at = 7; at < size; at += size / 29 + 1) {
                damaged({{at, 3}});
                save(bad, original, {}, kind + ", changed at " + std::to_string(at));
            }
            check(!fs::exists(dir / "x") && !leftovers(dir), "salvage: nothing left behind");

            const auto cut = dir / "v.sarc";
            if (!ok(slice_archive(good, cut, least), "salvage: slice")) {
                continue;
            }
            const auto count = volumes_at(cut);
            for (std::uint32_t n = 1; n <= count; ++n) {
                const auto path = volume_path(cut, n);
                const auto bytes = read_all(path);
                fs::remove(path);
                const auto v = save(volume_path(cut, n == 1 ? 2 : 1), original, {},
                                    kind + ", without volume " + std::to_string(n));
                check(n == 1 ||
                          (v && (n == count ? v->end_missing
                                            : v->missing_volumes == std::vector<std::uint32_t>{n})),
                      "salvage: says which volume, " + kind + ", " + std::to_string(n));
                write_all(path, bytes);
            }
        }
    }
}

void in_place_tests(const fs::path &work) {
    const auto s = inputs(work / "outer-in-place");
    // One file, recovery data as before and as asked.
    const auto one = s.dir / "one.sarc", plain = s.dir / "plain.sarc";
    auto o = options_2();
    o.recovery = percent(10);
    const Paths more{s.more}, last{s.last};
    ok(pack_locked(s.in, one, o), "in place: pack");
    ok(pack_tree(s.in, plain, o), "in place: plain");
    for (const auto &[what, value] :
         {std::pair{&more, std::optional<Recovery>{}}, {&last, std::optional{percent(40)}}}) {
        auto x = options_2();
        x.recovery = value;
        ok(append_in_place(plain, *what, x), "in place: append to the plain one");
        x.password = secret;
        if (const auto r = append_in_place(one, *what, x); ok(r, "in place: append")) {
            const auto p = segments_of(one);
            check(!p.empty() && p.back().recovery.value == (value ? 40 : 10) &&
                      p.back().recovery_bytes == r->added.recovery_bytes &&
                      p.back().end() == fs::file_size(one),
                  "in place: with recovery data");
        }
    }
    compare(one, plain, false, "in place, one file");

    // Volumes: nothing already there is written to, and nothing asks for a password but appending.
    const auto dir = s.dir / "v";
    fs::create_directories(dir);
    const auto name = dir / "v.sarc", want = dir / "want.sarc";
    o.recovery.reset();
    o.volume_size = least;
    if (!ok(pack_locked(s.in, name, o), "in place: volumes") ||
        !ok(pack_tree(s.in, want, o), "in place: plain volumes")) {
        return;
    }
    const auto archive = volume_path(name, 1);
    const auto old = volumes_at(name);
    std::set<std::vector<std::byte>> random;
    std::size_t written = 0;
    const auto note = [&] {
        const auto r = segments_of(archive).back().random;
        random.insert({r.begin(), r.end()});
        ++written;
    };
    note();
    const auto files = [&] {
        auto t = tree_of(dir);
        std::erase_if(t, [](const auto &f) { return !f.first.starts_with("v."); });
        return t;
    };
    const auto before = files();
    auto x = options_2();
    says(append_in_place(archive, more, x), seedarc::password_needed, "in place: asks");
    x.password = "wrong";
    says(append_in_place(archive, more, x), seedarc::wrong_password, "in place: a wrong password");
    check(files() == before, "in place: nothing changed");
    x.password = secret;
    const auto r = append_in_place(archive, more, x);
    if (!ok(r, "in place: append volumes") || !r->undo) {
        return;
    }
    note();
    const auto count = volumes_at(name);
    const auto after = files();
    check(count > old && r->added.volumes == count - old && r->added.max_frame_volumes > 1 &&
              std::ranges::all_of(before,
                                  [&](const auto &f) { return after.at(f.first) == f.second; }),
          "in place: only new volumes");
    ok(append_in_place(volume_path(want, 1), more, options_2()), "in place: append plain volumes");
    ok(decrypt_archive(archive, dir / "back.sarc", secret), "in place: decrypt volumes");
    ok(join_archive(volume_path(want, 1), dir / "joined.sarc"), "in place: join");
    check(read_all(dir / "back.sarc") == read_all(dir / "joined.sarc"),
          "in place: the same archive in the volumes");

    // Interrupted: the last new volumes got their names, the first not yet.
    const auto id = seedarc::experimental::internal::AppendFile::identity_of(archive);
    if (!id) {
        return;
    }
    const auto end = segments_of(archive).at(0);
    const auto put_marker = [&] {
        ok(solid::write_marker(solid::volume_marker_path(archive),
                               {*id, r->old_archive_bytes, solid::head_digest(end.head), old}),
           "in place: marker");
    };
    check(end.end() == r->old_archive_bytes, "in place: the old size");
    for (auto gone = old + 1; gone < count; ++gone) {
        fs::remove(volume_path(name, gone));
        put_marker();
        const auto d = describe_archive(archive, secret);
        check(d && d->unfinished_bytes > 0 && d->volumes == old && d->generations.size() == 1,
              "in place: reads as before" + (d ? std::string{} : " (" + d.error().message + ")"));
        check(is_encrypted_archive(archive) == true, "in place: still told to be encrypted");
        check(!append_in_place(archive, more, x), "in place: to be recovered first");
        const auto c = recover_append(archive);
        check(c && c->action == RecoverSummary::Action::cut_back && files() == before,
              "in place: recovered" + (c ? std::string{} : " (" + c.error().message + ")"));
        for (const auto &[path, bytes] : after) {
            if (!before.contains(path)) {
                write_all(dir / path, bytes);
            }
        }
    }
    put_marker(); // complete but for the marker
    const auto c = recover_append(archive);
    check(c && c->action == RecoverSummary::Action::marker_removed && files() == after,
          "in place: a finished append stays");
    ok(undo_append(archive, *r->undo), "in place: undo");
    check(files() == before, "in place: undone");
    check_code(undo_append(archive, *r->undo), ErrorCode::output_conflict, "in place: once");
    for (int i = 0; i < 2; ++i) {
        const auto again = append_in_place(archive, more, x);
        if (ok(again, "in place: again") && again->undo) {
            note();
            ok(undo_append(archive, *again->undo), "in place: undo again");
        }
    }
    check(random.size() == written && written == 4, "in place: another R every time");
    check(!leftovers(dir) && !fs::exists(solid::volume_marker_path(archive)),
          "in place: nothing left behind");
}

// The encryptor and the reader about recovery data that is not there.
void format_tests() {
    std::vector<std::byte> out;
    auto e = solid::Encryptor::make(
        [&](std::span<const std::byte> bytes) -> std::expected<void, seedarc::Error> {
            out.insert(out.end(), bytes.begin(), bytes.end());
            return {};
        },
        secret, cheap, codec::random_bytes);
    if (!ok(e, "format: encryptor")) {
        return;
    }
    const solid::RecoverySetting setting{Recovery::Kind::percent, 10, 0};
    const std::vector<std::byte> bytes(1000);
    ok(e->begin_addition(false, setting), "format: begin");
    ok(e->append(bytes), "format: append");
    check_code(e->end_addition(), ErrorCode::invalid_argument, "format: nobody writes it");
    check(!e->begin_addition(false, {Recovery::Kind::percent, 101, 0}),
          "format: an impossible setting");
}
} // namespace

// Seeds of the encrypted fuzz target, the same in every run: archives with the password "fuzz" and
// the least cost, and volumes of one.
void write_encryption_seeds(const fs::path &dir) {
    if (fs::exists(dir)) {
        check(false, "seeds: the directory must be new");
        return;
    }
    const auto from = dir / "from";
    write_all(from / "a" / "one.txt", text("one ", 90));
    write_all(from / "a" / "same.txt", text("one ", 90));
    write_all(from / "b" / "noise.bin", noise(150, 71));
    fs::create_directories(from / "empty");
    write_all(dir / "more" / "two.txt", text("two ", 60));
    for (const auto &e : fs::recursive_directory_iterator(dir)) {
        fs::last_write_time(e.path(), std::chrono::clock_cast<fs::file_time_type::clock>(
                                          std::chrono::sys_days{std::chrono::year{2026} / 1 / 2}));
    }
    auto o = options_2();
    const auto one = dir / "one", plain = dir / "plain.sarc";
    ok(pack_tree(from, one, o), "seeds: pack");
    ok(append_tree(one, dir / "more", plain, o), "seeds: append");
    const auto seal = [&](const fs::path &a, const fs::path &to, bool padded) {
        std::uint32_t next = 0;
        EncryptOptions e;
        e.padding = padded;
        ok(solid::encrypt_archive_with(
               a, to, "fuzz", e,
               {cheap,
                [&](std::span<std::byte> out) -> std::expected<void, seedarc::Error> {
                    std::vector<std::byte> seed;
                    solid::put(seed, next++, 4);
                    const auto digest = codec::sha256({seed});
                    std::ranges::copy(std::span{digest}.first(out.size()), out.begin());
                    return {};
                }},
               {}),
           "seeds: encrypt");
    };
    const auto locked = dir / "two-additions.sarc";
    seal(plain, locked, false);
    seal(one, dir / "padded.sarc", true);
    const auto guarded = dir / "guarded";
    GenerationsOptions g;
    g.recovery = percent(100);
    ok(protect_archive(plain, guarded, g), "seeds: protect");
    seal(guarded, dir / "recovery.sarc", false);
    // Volumes of it, cut where the first addition ends as an append in place leaves them.
    const auto bytes = read_all(locked);
    const auto all_bytes = std::as_bytes(std::span{bytes});
    const auto parts = segments_of(locked);
    if (parts.size() != 2) {
        return;
    }
    const auto set = solid::volume_set_id(
        least, all_bytes.subspan(solid::header_bytes, solid::segment_copy_bytes));
    Chars volumes;
    for (std::uint32_t n = 0; n < 2; ++n) {
        const auto start = n == 0 ? 0 : parts[n].head_at;
        const auto length = parts[n].end() - start;
        const auto piece =
            all_bytes.subspan(static_cast<std::size_t>(start), static_cast<std::size_t>(length));
        const auto head =
            solid::volume_head({set, n + 1, true, start, length, least, codec::sha256({piece})});
        const auto append = [&](std::span<const std::byte> more) {
            for (const auto x : more) {
                volumes.push_back(static_cast<char>(x));
            }
        };
        append(head);
        append(piece);
        if (n == 0) {
            write_all(dir / "volumes-hole.bin", volumes); // the second one is missing
        }
    }
    write_all(dir / "volumes.bin", volumes);
    // Plain archives behind what the target is to do with them (encrypted_fuzz.cpp).
    const auto all = read_all(plain);
    const std::vector<std::pair<const char *, std::array<unsigned char, 16>>> plans{
        {"sealed-whole.bin", {'P', 0}},
        {"sealed-padded-recovery.bin", {'P', 3, 49, 1, 0, 0, 0, 80}},
        {"sealed-damaged.bin", {'P', 0, 0, 2, 0x41, 0, 0, 140, 0x32, 0, 2, 0}},
        {"sealed-cut.bin", {'P', 2, 9, 1, 3, 0, 3, 0}}};
    for (const auto &[name, plan] : plans) {
        Chars out(plan.size());
        std::ranges::transform(plan, out.begin(),
                               [](unsigned char c) { return static_cast<char>(c); });
        out.insert(out.end(), all.begin(), all.end());
        write_all(dir / name, out);
    }
    for (const auto &p : {from, dir / "more", one, plain, guarded}) {
        fs::remove_all(p);
    }
}

void encryption_outer_tests(const fs::path &work) {
    format_tests();
    same_results_tests(work);
    slice_and_join_tests(work);
    repair_tests(work);
    rescue_tests(work);
    in_place_tests(work);
}
#endif
} // namespace solid_test