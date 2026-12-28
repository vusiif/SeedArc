// SPDX-License-Identifier: GPL-3.0-or-later
// seedarc: compress / describe / verify / extract on the solid recipe format (port plan P3,
// docs/core-port-plan.md section 3.3); append, consolidate and extraction of selected paths (P7,
// ADR-0016); splice and split (ADR-0020); remove (ADR-0021). Format version 1 is frozen
// (ADR-0017); the program itself is still alpha.
#include "args.hpp"
#include "console.hpp"
#include "eggs.hpp"
#include "output.hpp"
#include "password.hpp"
#include "seedarc/error.hpp"
#include "seedarc/foreign_archive.hpp"
#include "seedarc/solid_archive.hpp"
#include "seedarc/version.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif

namespace {
namespace fs = std::filesystem;
using seedarc::Error;
using seedarc::ErrorCode;
using namespace seedarc::cli;

constexpr std::string_view help =
    "SeedArc - experimental compression project (alpha)\n"
    "Usage:\n"
    "  seedarc compress <input>... -o <archive> [--tier <name> [constraints] | --recipe <recipe>]\n"
    "                   [--jobs N|auto] [--memory-budget <bytes>] [--max-files N] [--exact-times]\n"
    "  seedarc compress <input>... -o <archive> --format <format> [--tier <name>] [--jobs N|auto]\n"
    "                   [--max-files N] [--encrypt [--encrypt-names] [--pad on|off]\n"
    "                   [--password-stdin]]\n"
    "  seedarc append <archive> <input>... (-o <new-archive> | --in-place) [--into <folder>]\n"
    "                 [--tier <name> [constraints] | --recipe <recipe>]\n"
    "                 [--jobs N|auto] [--memory-budget <bytes>] [--max-files N] [--exact-times]\n"
    "                 [--pad on|off] [--password-stdin]\n"
    "  seedarc snapshot <archive> <folder> [--tier <name> [constraints] | --recipe <recipe>]\n"
    "                   [--trust-times] [--allow-mass-delete] [--allow-empty]\n"
    "                   [--front-tables on|off] [--recovery <how much>] [--volume-size <size>]\n"
    "                   [--encrypt [--pad on|off] [--password-stdin]] [--note <text>]\n"
    "                   [--added-time now|<UTC>|off] [--jobs N|auto] [--memory-budget <bytes>]\n"
    "                   [--max-files N] [--exact-times]\n"
    "  seedarc recover <archive>\n"
    "  seedarc consolidate <archive> -o <new-archive> [--keep-latest | --keep-last N]\n"
    "                      [--drop-history] [--tier <name> [constraints] | --recipe <recipe>]\n"
    "                      [--jobs N|auto] [--memory-budget <bytes>] [--max-files N]\n"
    "                      [--pad on|off] [--password-stdin]\n"
    "  seedarc splice <archive> <archive>... -o <new-archive> [--check] [--json]\n"
    "                 [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc split <archive> --generations <i,j,...> -o <new-archive> [--check] [--json]\n"
    "                [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc strip <archive> -o <new-archive> [--only-log] [--check] [--json]\n"
    "                [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc protect <archive> [--recovery <how much>] -o <new-archive> [--check] [--json]\n"
    "                  [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc repair <archive> (-o <new-archive or folder> | --check)\n"
    "                 [--jobs N|auto] [--memory-budget <bytes>] [--password-stdin]\n"
    "  seedarc slice <archive> --volume-size <size> -o <name>.sarc\n"
    "  seedarc join <volume> -o <new-archive>\n"
    "  seedarc encrypt <archive> -o <new-archive> [--pad on|off] [--password-stdin]\n"
    "  seedarc decrypt <archive> -o <new-archive> [--password-stdin]\n"
    "  seedarc remove <archive> <path>... -o <new-archive> [--log [--added-time now|<UTC>|off]]\n"
    "                 [--check] [--json] [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  seedarc erase <archive> <path>... -o <new-archive> [--check] [--json]\n"
    "                [--jobs N|auto] [--memory-budget <bytes>]\n"
    "  splice, split, strip, protect, remove and erase also take [--pad on|off] "
    "[--password-stdin]\n"
    "  seedarc describe <archive> [--json] [--password-stdin]\n"
    "  seedarc list <archive> [--at <snapshot>] [--name-encoding <encoding>] [--password-stdin]\n"
    "  seedarc verify <archive> [--jobs N|auto] [--memory-budget <bytes>] [--password-stdin]\n"
    "  seedarc extract <archive> -o <new-directory> [--at <snapshot>] [--max-output <bytes>]\n"
    "                  [--no-recheck] [--jobs N|auto] [--memory-budget <bytes>]\n"
    "                  [--name-encoding <encoding>] [--password-stdin] [<path>...]\n"
    "  seedarc extract <archive> -o <new-directory> --salvage [--max-output <bytes>] [--jobs N]\n"
    "                  [--password-stdin]\n"
    "  seedarc egg --list [--json]\n"
    "  seedarc --help | --version\n"
    "Operands after -- are never taken as options (paths that begin with '-').\n"
    "\n"
    "list and extract also read archives of other programs: zip, 7z, tar, and gzip, bzip2, xz\n"
    "and zstd files, also tar inside one (.tar.gz and the like), and RAR 1.5 to 7, a\n"
    "multi-volume set from any of its parts (RAR is never written).\n"
    "--jobs and --memory-budget do not apply to them. Extracting a <path> decodes what comes\n"
    "before it in its solid block (7z, RAR), or all of a compressed tar. Names are\n"
    "checked as for SeedArc archives and must be UTF-8, except zip, tar and RAR 4 names the "
    "archive\n"
    "does not mark as Unicode: --name-encoding auto (default: UTF-8 if they all are, otherwise a\n"
    "guess from all of them), utf-8, gbk, big5, shift_jis, euc-kr or cp437 reads them (list and\n"
    "extract say which was used); links and special files are skipped and listed. An\n"
    "encrypted archive asks\n"
    "for its password on the terminal (echo off, up to three tries); --password-stdin reads it\n"
    "from the first line of standard input instead. Passwords are never taken as arguments.\n"
    "Files keep their modification times, and so do directories; on Linux a file whose recorded\n"
    "Unix mode lets its owner run it gets the owner's execute bit (the extracted tree stays\n"
    "readable by its owner only: 0600 / 0700). On Windows, an archive downloaded from the\n"
    "internet (with a Zone.Identifier stream, its mark of the web) passes that mark on to every\n"
    "file extracted, as Explorer does.\n"
    "An archive appended to another file (an image with a zip, 7z or RAR after it, a\n"
    "self-extractor) is found too: a zip from its end, a 7z or RAR within the first 1 GiB.\n"
    "\n"
    "compress also writes archives of other programs: --format zip, 7z, tar, tar.gz, tar.bz2,\n"
    "tar.xz, tar.zst, or gz, bz2, xz, zst for one file; without --format an output named .zip,\n"
    ".7z, .tar, .tar.gz / .tgz, .tar.bz2, .tar.xz, .tar.zst, .gz, .bz2, .xz or .zst gets that\n"
    "format (--format sarc keeps a SeedArc archive under any name; --format sarc2 writes the\n"
    "experimental format version 2, which later versions may not read). The inputs are read and\n"
    "named as for a SeedArc archive; files and directories are stored with their modification\n"
    "times and fixed permissions (0644, 0755), names in UTF-8. --tier picks the format's level\n"
    "(smallest .. fastest: 7-Zip levels 9 7 5 3 1, zstd 19 15 9 6 3); --jobs sets the encoder\n"
    "threads (7z and xz bytes depend on it). RAR is never written. --encrypt (zip, 7z and\n"
    "sarc2) asks for a password twice on the terminal (or reads it with --password-stdin); zip\n"
    "and 7z are encrypted with AES-256; a zip password must be printable ASCII (at most 99 "
    "characters), and zip leaves the\n"
    "names and sizes readable. --encrypt-names (7z) encrypts the listing too; sarc2 always does.\n"
    "\n"
    "Tiers: smallest, smaller, medium (default), faster, fastest. A recipe is the canonical\n"
    "recipe text or its 0x Seed value; a tier only names a recipe, and the archive records the\n"
    "recipe. --jobs and --memory-budget change how fast it runs, never the archive bytes.\n"
    "A recipe ending in /x86 (every tier's does) filters x86 executables and shared libraries\n"
    "file by file before compressing; such archives need SeedArc with seed mapping revision 5.\n"
    "A recipe ending in /store (smaller, medium, faster, fastest) routes already-compressed files\n"
    "(KindProbe seedarc-r2: payload compressed, not limited) into uncompressed store frames;\n"
    "such archives need SeedArc with seed mapping revision 6. smallest compresses every file.\n"
    "\n"
    "An egg is a named recipe for one kind of input: egg --list shows them, --recipe egg/photos@1\n"
    "takes one. egg/photos@1 (format version 2 only) recompresses JPEG files and gives back the\n"
    "same bytes. It is experimental: keep the original photos until the format is frozen.\n"
    "\n"
    "Constraints change the tier's recipe by fixed rules (the same on every machine) and print\n"
    "what they changed; if they cannot all be met, nothing is packed:\n"
    "  --fast-decode              Zstandard instead of LZMA2 (medium only; smallest and smaller\n"
    "                             have no fast-decode version)\n"
    "  --max-extract <bytes>      decode at most this much to extract one file (frame size)\n"
    "  --max-decode-memory <bytes>  memory to decode one frame (frame size)\n"
    "  --max-pack-memory <bytes>  memory of the packing process with one worker (dictionary,\n"
    "                             then frame size); also bounds the workers' memory budget\n"
    "\n"
    "Archive format version 1 is frozen: later versions of SeedArc keep reading it. SeedArc is\n"
    "still alpha software; keep other copies of data you cannot lose.\n"
    "\n"
    "An <input> is a file or a directory. One directory alone is packed as its contents (the\n"
    "paths below it); a single file, or each of several inputs, is stored under its own name\n"
    "(a directory's files below name/). Two inputs with the same name, or names differing only in\n"
    "case, are refused. Regular files are packed with their modification times, and so are\n"
    "empty directories; symbolic links and junctions are refused. Files larger than a frame\n"
    "are split over frames of their own. --max-files (default 2000000, at most 4000000)\n"
    "bounds the files and empty directories packed. Modification times are recorded rounded down\n"
    "to 100 ns, as NTFS keeps them, so the same files copied between Windows and Linux pack to "
    "the\n"
    "same bytes; --exact-times keeps every nanosecond the file system gives instead (consolidate\n"
    "always keeps the times the archive records). Every frame is decoded and checked while the\n"
    "archive is written. describe prints the recipe and sizes as JSON; list prints every file\n"
    "and empty directory (see below); verify decodes the\n"
    "whole archive and needs no source directory. Outputs are never overwritten: the archive\n"
    "and the extraction directory must not exist yet. Work happens in a temporary named\n"
    ".seedarc-<hex>.tmp next to the output; one may remain only if the process is killed.\n"
    "\n"
    "append writes a new archive: the old one's contents as they are plus a new generation\n"
    "with the files of the inputs, named as compress names them; paths already in the archive\n"
    "are refused. --into puts them below that folder of the archive, new or not.\n"
    "Without --tier or --recipe the new generation uses the last generation's\n"
    "recipe.\n"
    "append --in-place writes the new generation at the end of the archive itself, only for\n"
    "format version 2: nothing already in the file is written to, and the old contents are not\n"
    "decoded or checked again (verify does that). Meanwhile a small file, the archive's name\n"
    "with .seedarc-append, lies beside it. On an error or Ctrl+C the archive is cut back to what\n"
    "it was. If the process is killed or the power fails, the archive still reads as before;\n"
    "recover then removes what the interrupted append had written, and nothing else. With an\n"
    "archive in volumes no volume is changed: the new generation goes into new ones.\n"
    "consolidate\n"
    "repacks every generation into one (by default with the last generation's recipe); it\n"
    "extracts into a temporary directory next to the new archive first, so it needs free space\n"
    "for the whole tree there. extract with paths writes only those files and folders (archive\n"
    "paths, as list prints them; a folder means everything below it). describe prints the bytes\n"
    "extracting everything writes (expanded_bytes; copies of the same file count each time).\n"
    "extract warns when it would write at least 1 GiB and more than 1000 times the archive's\n"
    "size; --max-output refuses, before anything is written, when the selection is larger.\n"
    "extract and verify decode frames on --jobs threads (default auto: the processor's\n"
    "threads, at most 8), and extract also writes and checks files on that many; the files and\n"
    "any error reported do not depend on it. --memory-budget bounds the frames decoded at once\n"
    "(default with more than one thread: half of the memory). Before the new directory gets\n"
    "its name, extract re-reads every file it wrote and compares it with the archive's\n"
    "checksum; --no-recheck skips that re-read (faster). The decoded data is still checked\n"
    "before it is written, and the names, sizes and links of the files written still are.\n"
    "\n"
    "extract --salvage, for a damaged archive of format version 2, or one with volumes missing\n"
    "(give any volume that is left): searches the whole archive for\n"
    "intact file lists and writes every file that is still there whole, never part of one. What "
    "is\n"
    "missing is listed on standard error, and the exit code is 1 when anything is. An archive\n"
    "without front tables cannot give back the files of an addition whose own list is damaged.\n"
    "Files saved this way are only as trustworthy as the damaged archive.\n"
    "\n"
    "splice joins archives into a new one: every generation of each, in the order given, with\n"
    "their compressed data copied as it is (nothing is recompressed). A path in two archives, or\n"
    "two paths differing only in case, are refused. split writes the chosen generations of an\n"
    "archive (numbers as describe gives them, any of them, in any order) into a new archive, the\n"
    "same way; choosing every generation gives the same archive again. Recorded empty\n"
    "directories stay when every generation is chosen; otherwise only those below a top-level\n"
    "folder that holds a chosen file (format version 2: every generation takes its own along).\n"
    "Archives of version 1 and 2 cannot be joined. strip writes an archive of format version 2\n"
    "again with only its content: no notes, added times, front tables, recovery data or change\n"
    "logs, every generation and its content fingerprint as before; strip --only-log removes only\n"
    "the change log and added times while keeping notes, front tables and recovery data. Archives\n"
    "with the same fingerprint give the same bytes after strip. All three decode and check every\n"
    "frame they copy. --check only\n"
    "reads the indexes and reports every problem found (writing nothing); --json prints the\n"
    "result, or the check, as JSON.\n"
    "\n"
    "remove writes a new archive holding the old one minus the chosen paths (archive paths, as\n"
    "list prints them; a folder means everything below it). Generations untouched by the removal\n"
    "have their compressed frames copied after decoding and checking; touched generations are\n"
    "rebuilt with their own recipe and recorded modification times; emptied generations are\n"
    "dropped. Emptying a parent directory records it as an empty directory (removing a recorded\n"
    "empty directory a/b records a if a is now empty; remove the top-level folder a to drop the\n"
    "whole chain). Removing everything is refused (delete the archive file instead);\n"
    "with format version 2 it leaves an empty archive. --log (format version 2 plain archives\n"
    "only) records the removed paths in the archive's change log with the current UTC time (or\n"
    "--added-time <UTC>|now|off); without --log nothing is added to the change log. --check only\n"
    "reads the index and reports what would happen and any problems; --json prints JSON.\n"
    "\n"
    "list reads only the index, never the compressed data. One line per file, tab separated:\n"
    "size, modification time (UTC), generation, frames, the bytes decoded to extract that file\n"
    "alone, alias (stored once under an earlier file with the same bytes) and the path; then one\n"
    "line per recorded empty directory, its path ending in /.\n"
    "\n"
    "--block 4M|1M|file, for archives of format version 2 only: small files share blocks of at\n"
    "most that size (file: every file has its own) instead of the tier's 32 MiB to 1 GiB, so one\n"
    "file is reached by decoding less and damage reaches fewer files, but the archive is larger.\n"
    "Larger files are packed as before. append and consolidate without a tier or recipe keep the\n"
    "last generation's setting unless --block gives another.\n"
    "\n"
    "--volume-size <size>, for archives of format version 2 only, writes the new archive in\n"
    "several files (volumes) of at most that size: photos.part001.sarc, photos.part002.sarc and\n"
    "so on for -o photos.sarc, at most 999. The size is in bytes, or with K, M, G or T (100M is\n"
    "100 x 1024 x 1024 bytes), at least 64K; a FAT32 disk takes files of at most 4095M.\n"
    "compress, append, consolidate, splice, split, strip, protect and remove take it. Every "
    "command that\n"
    "reads an archive takes any one of its volumes and finds the others beside it; all of them\n"
    "are needed. slice puts an archive there is into volumes and join puts volumes into one\n"
    "file again: the same bytes as if packed that way, with nothing compressed again. verify\n"
    "names the volumes that are damaged. Front tables are on by default in volumes.\n"
    "\n"
    "--recovery [<how much>], for archives of format version 2 only, adds recovery data, with\n"
    "which repair rebuilds damaged parts: 5% (the default) to 100% of what is protected, or 2v\n"
    "and the like, with --volume-size: any 2 volumes may be lost, whatever the size. A small\n"
    "archive takes more than its percentage, and 2v always takes at least about 2 volumes. off\n"
    "(the default) adds none. append, consolidate, splice, split and remove keep what each part\n"
    "had; strip drops it. protect writes an archive again with recovery data and otherwise the\n"
    "same, nothing compressed again; --recovery off takes it out. verify checks it too.\n"
    "repair reads a damaged archive and writes a new file, checked like any archive before it\n"
    "gets its name; the damaged one is never changed. For an archive in volumes give any one\n"
    "that is left and a folder: only the missing and damaged volumes are written there, to be put\n"
    "beside the others. --check says what is damaged and whether it can be repaired, and writes\n"
    "nothing; its exit code is 1 when it cannot. Without enough recovery data extract --salvage\n"
    "is what is left.\n"
    "\n"
    "encrypt writes an archive of format version 2 again, encrypted with a password: contents,\n"
    "names, sizes and notes; nothing is compressed again. An encrypted archive gets a new\n"
    "password that way. decrypt writes the archive that was encrypted, byte for byte. A\n"
    "forgotten password cannot be recovered by anyone, and a weak one can be guessed. The\n"
    "archive's size stays visible; --pad on rounds it up (small ones to 64 KiB, larger ones by\n"
    "at most 3.1%). With --password-stdin the first line is the password; when encrypt changes\n"
    "it, the first line is the old one and the second the new one. compress --format sarc2\n"
    "--encrypt [--pad on] writes such an archive at once. Every command that reads its contents\n"
    "asks for the password. What append, consolidate, splice, split, strip, protect and remove\n"
    "write from an encrypted archive is encrypted again with the same password, and padded as it\n"
    "was unless --pad says otherwise (append: what is added); only decrypt writes a readable\n"
    "archive. splice encrypts everything as soon as one of its archives is encrypted; those that\n"
    "are must have the same password. Meanwhile no contents or names lie on the disk unencrypted.\n"
    "recover, slice, join and repair need no password: volumes and recovery data lie around what\n"
    "is encrypted. repair then checks only what the recovery data covers; with --password-stdin "
    "it\n"
    "checks the contents too. extract --salvage needs the password.\n"
    "\n"
    "--front-tables on|off, for archives of format version 2 only: a copy of the file list before\n"
    "every frame, for salvaging a damaged archive; by default when the files added average at\n"
    "least 32 KiB.\n"
    "--note <text> and --added-time now|<UTC time> (2026-01-02T03:04:05Z, up to nine decimals),\n"
    "for format version 2 only: recorded with what compress, append or consolidate adds, and\n"
    "shown by describe. Nothing is recorded without them, so the same input gives the same\n"
    "archive. They change neither the compressed files nor the content fingerprint. consolidate\n"
    "drops the notes and times of the generations it joins.\n"
    "--allow-empty lets compress --format sarc2 or snapshot write an empty archive when the inputs "
    "hold\n"
    "nothing, for appending or snapshotting later.\n"
    "snapshot creates or updates a format version 2 archive with history: each snapshot records "
    "only\n"
    "changed files, references to unchanged/renamed files, and deletions. Deleted files remain in\n"
    "older snapshots; before sharing, use seedarc erase to permanently remove them from all "
    "history.\n"
    "The contents of all files are compared with the last snapshot (--check-content says the\n"
    "same). --trust-times takes a file with the recorded size and modification time as unchanged\n"
    "without reading it: faster, but wrong for files that keep a time after a change, as\n"
    "releases built with one fixed file time do.\n"
    "\n"
    "Exit codes: 0 success, 1 damaged or invalid archive, 2 usage error, 3 not implemented,\n"
    "4 cancelled, 5 I/O, conflict, limit, unsupported or path error.\n"
    "Planned commands (not implemented): search, benchmark\n";

// The pack options of compress, append and consolidate. Without --tier and --recipe: the default
// tier for compress; empty (the last generation's recipe) for the others. Returns an exit code on
// a usage error. Constraints (ADR-0013 amendment 2) change the tier's recipe and need a tier.
struct PackChoice {
    std::string tier_name;
    std::string egg_name;
    std::vector<seedarc::experimental::ConstraintChange> changes;
};

std::optional<int> pack_options(const Operands &o, bool default_to_tier,
                                seedarc::experimental::PackOptions &options, PackChoice &choice) {
    using namespace seedarc::experimental;
    if (o.tier && o.recipe) {
        return usage_error("give either --tier or --recipe, not both");
    }
    if (o.constraints.any() && !o.tier && (o.recipe || !default_to_tier)) {
        return usage_error("--max-extract, --max-decode-memory, --max-pack-memory and "
                           "--fast-decode apply to a tier, not to a recipe; give --tier");
    }
    if (o.recipe && o.small_blocks) {
        return usage_error("--block does not apply to a recipe, which says it itself "
                           "(/block-4MiB, /block-1MiB or /block-file after the frame)");
    }
    if (o.recipe) {
        const auto text = ascii(*o.recipe);
        // An empty recipe would mean "the last generation's" to append and consolidate
        // (REV-002 3.2 item 5); leaving out --recipe says that, so an empty one is refused.
        if (!text || text->empty()) {
            return usage_error("not a solid recipe (canonical text or 0x Seed value)");
        }
        options.recipe = *text;
        if (text->starts_with(egg_prefix)) {
            const auto *egg = find_egg(*text);
            if (egg == nullptr) {
                return usage_error("unknown egg: " + *text + " (seedarc egg --list shows them)");
            }
            choice.egg_name = egg->name;
            options.recipe = egg->recipe;
        }
    } else if (o.tier || default_to_tier) {
        const auto name = o.tier ? ascii(*o.tier) : std::optional<std::string>{default_tier};
        const auto tier = find_tier(name ? std::string_view{*name} : std::string_view{"?"});
        if (!tier) {
            return report_error(tier.error());
        }
        choice.tier_name = tier->name;
        options.recipe = tier->recipe;
        options.memory_budget_percent = tier->memory_budget_percent;
        if (o.constraints.any()) {
            auto constrained = constrain_tier(*tier, o.constraints);
            if (!constrained) {
                return report_error(constrained.error());
            }
            options.recipe = std::move(constrained->recipe);
            choice.changes = std::move(constrained->changes);
        }
    }
    options.jobs = o.jobs;
    options.memory_budget = o.memory_budget;
    options.volume_size = o.volume_size;
    options.recovery = o.recovery;
    if (o.constraints.max_pack_memory) { // also the workers' budget (never changes the bytes)
        options.memory_budget = std::min(o.memory_budget.value_or(*o.constraints.max_pack_memory),
                                         *o.constraints.max_pack_memory);
    }
    options.max_files = o.max_files.value_or(default_max_files);
    options.front_tables = o.front_tables;
    options.small_blocks = o.small_blocks;
    options.note = o.note.value_or(std::string{});
    options.added_time = o.added_time;
    options.allow_empty = o.allow_empty;
    if (o.exact_times) {
        options.time_resolution_ns = exact_time_resolution_ns;
    }
    return std::nullopt;
}

bool recompresses_photos(std::string_view recipe) { return recipe.ends_with("/jpeg"); }

// The recipe, constraint, Seed and workers lines of a pack summary.
void print_recipe(const seedarc::experimental::PackSummary &packed, const PackChoice &choice,
                  bool from_last) {
    std::cout << "recipe: " << packed.recipe;
    if (!choice.tier_name.empty()) {
        std::cout << " (tier " << choice.tier_name
                  << (choice.changes.empty() ? "" : ", constrained") << ')';
    } else if (!choice.egg_name.empty()) {
        std::cout << " (" << choice.egg_name << ')';
    } else if (from_last) {
        std::cout << " (the last generation's)";
    }
    for (const auto &c : choice.changes) {
        std::cout << "\nconstraint: " << c.constraint << " changed " << c.field << ' ' << c.from
                  << " -> " << c.to;
    }
    if (packed.front_table_bytes != 0) {
        std::cout << "\nfront tables: " << packed.front_table_bytes << " bytes";
    }
    if (packed.recovery_bytes != 0) {
        std::cout << "\nrecovery data: " << packed.recovery_bytes << " bytes";
    }
    std::cout << "\nseed: 0x" << std::hex << packed.recipe_seed;
    if (packed.given_seed && *packed.given_seed != packed.recipe_seed) {
        std::cout << " (canonical; given 0x" << *packed.given_seed << ')';
    }
    std::cout << std::dec << "\nworkers: " << packed.jobs.workers
              << (packed.jobs.automatic ? " (auto, limited by " + packed.jobs.limited_by + ")"
                                        : std::string{})
              << '\n';
    if (recompresses_photos(packed.recipe)) {
        std::cerr << "seedarc: note: recompressed photos are experimental: a later version may not "
                     "read this archive, so keep the original photos until the format is frozen\n";
    }
}

// Tells of the egg for photos when it would help; `options` is complete otherwise.
void hint_at_photos(seedarc::experimental::PackOptions &options) {
    const auto resolved = seedarc::experimental::resolve_recipe(options.recipe, options.format);
    if (options.format != 2 || !resolved || recompresses_photos(resolved->recipe)) {
        return;
    }
    options.on_probed = [](std::uint64_t photos, std::uint64_t total) {
        if (const auto hint = photo_hint(photos, total)) {
            std::cerr << "seedarc: note: " << *hint << '\n';
        }
    };
}

int list_eggs(bool json) {
    using namespace seedarc::experimental;
    if (json) {
        std::cout << "{\"eggs\":[";
        for (const auto &e : eggs()) {
            const auto resolved = resolve_recipe(e.recipe, 2);
            if (!resolved) {
                return report_error(resolved.error());
            }
            std::cout << (&e == eggs().data() ? "" : ",") << "{\"name\":" << json_string(e.name)
                      << ",\"recipe\":" << json_string(e.recipe)
                      << ",\"recipe_seed\":" << resolved->recipe_seed
                      << ",\"what\":" << json_string(e.what) << ",\"gain\":" << json_string(e.gain)
                      << ",\"cost\":" << json_string(e.cost)
                      << ",\"format_version\":2,\"experimental\":true}";
        }
        std::cout << "]}\n";
        return std::cout ? 0 : 5;
    }
    for (const auto &e : eggs()) {
        std::cout << e.name << "\n  for: " << e.what << "\n  gain: " << e.gain
                  << "\n  cost: " << e.cost << "\n  recipe: " << e.recipe
                  << "\n  needs --format sarc2; experimental, keep the original files\n";
    }
    return std::cout ? 0 : 5;
}

void note_forgotten_password() {
    std::cerr << "seedarc: note: without the password nobody can read this archive; it cannot be "
                 "recovered\n";
}

// The password to encrypt with: the first line of standard input with --password-stdin, else
// asked twice on the terminal (echo off), which must agree. Never from the arguments.
std::expected<std::string, Error> new_password(std::string_view who, bool from_stdin,
                                               std::stop_token stop) {
    if (from_stdin) {
        auto password = seedarc::cli::password_from_stdin();
        if (!password || password->empty()) {
            if (password) {
                seedarc::cli::wipe(*password);
            }
            return std::unexpected(Error{ErrorCode::invalid_argument,
                                         "--password-stdin: standard input holds no password"});
        }
        return std::move(*password);
    }
    if (!seedarc::cli::stdin_is_terminal()) {
        return std::unexpected(
            Error{ErrorCode::invalid_argument,
                  std::string{who} +
                      " asks for the password on a terminal; --password-stdin reads it from "
                      "standard input"});
    }
    for (int tries = 0; tries < 3; ++tries) {
        auto first = seedarc::cli::ask_password("new password: ", stop);
        if (!first) {
            break;
        }
        if (first->empty()) {
            std::cerr << "seedarc: the password is empty\n";
            continue;
        }
        auto again = seedarc::cli::ask_password("repeat the password: ", stop);
        if (!again) {
            seedarc::cli::wipe(*first);
            break;
        }
        const bool same = *first == *again;
        seedarc::cli::wipe(*again);
        if (same) {
            return std::move(*first);
        }
        seedarc::cli::wipe(*first);
        std::cerr << "seedarc: the passwords differ\n";
    }
    if (stop.stop_requested()) {
        return std::unexpected(Error{ErrorCode::cancelled, "cancelled"});
    }
    return std::unexpected(Error{ErrorCode::invalid_argument, "no password given"});
}

// ADR-0023 phase 4: compress into another program's format. --tier picks the format's level;
// --jobs its encoder threads.
int compress_foreign(const Operands &o, const seedarc::experimental::ForeignLayers &format,
                     std::stop_token stop) {
    using namespace seedarc::experimental;
    if (o.volume_size) {
        return usage_error("--volume-size applies only to SeedArc archives of format version 2 "
                           "(--format sarc2)");
    }
    if (o.recovery) {
        return usage_error("--recovery applies only to SeedArc archives of format version 2 "
                           "(--format sarc2)");
    }
    if (o.pad) {
        return usage_error("--pad applies only to SeedArc archives of format version 2 "
                           "(--format sarc2)");
    }
    if (o.front_tables || o.small_blocks || o.note || o.added_time || o.allow_empty) {
        return usage_error("--block, --front-tables, --note, --added-time and --allow-empty apply "
                           "only to SeedArc archives of format version 2 (--format sarc2)");
    }
    if (o.recipe || o.constraints.any() || o.exact_times || o.memory_budget) {
        return usage_error("--recipe, --exact-times, --memory-budget and the constraints apply "
                           "only to SeedArc archives (--format sarc)");
    }
    ForeignCreateOptions options;
    options.format = format;
    if (o.tier) {
        const auto name = ascii(*o.tier);
        options.tier = name ? *name : std::string{"?"};
    } else {
        options.tier = std::string{default_tier};
    }
    if (o.jobs) {
        options.threads = *o.jobs;
    }
    options.max_files = o.max_files.value_or(default_max_files);
    if (o.encrypt) {
        const bool zip = format == ForeignLayers{ForeignFormat::zip, std::nullopt};
        const bool seven = format == ForeignLayers{ForeignFormat::seven_zip, std::nullopt};
        if (!zip && !seven) {
            return usage_error("--encrypt applies only to zip and 7z");
        }
        if (o.encrypt_names && !seven) {
            return usage_error("--encrypt-names applies only to 7z (zip cannot encrypt names)");
        }
        auto password = new_password("--encrypt", o.password_stdin, stop);
        if (!password) {
            return report_error(password.error());
        }
        options.password = std::move(*password);
        options.encrypt_names = o.encrypt_names;
    }
    const auto made = create_foreign_archive(std::span{o.positional}, *o.output, options, stop);
    if (options.password) {
        seedarc::cli::wipe(*options.password);
    }
    if (!made) {
        return report_error(made.error());
    }
    std::cout << "compressed: " << made->files << " files, " << made->directories
              << " directories, " << made->input_bytes << " bytes -> " << made->archive_bytes
              << " bytes\nformat: " << foreign_format_label(made->layers);
    if (made->layers.outer != ForeignFormat::tar) {
        std::cout << " (level " << made->level << ", tier " << options.tier << ')';
    }
    std::cout << '\n';
    if (made->encrypted) {
        std::cout << "encrypted: AES-256"
                  << (made->names_encrypted ? ", names too" : ", names readable") << '\n';
    }
    return std::cout ? 0 : 5;
}

// Where the volumes went, if there are any.
void print_volumes(const Operands &o, std::uint32_t volumes, std::uint32_t before = 0) {
    if (volumes == 0) {
        return;
    }
    const auto &path = o.in_place ? o.positional.front() : *o.output;
    const auto name = [&](std::uint32_t n) {
        const auto u = seedarc::experimental::volume_path(path, n).filename().u8string();
        return terminal_text(std::string{u.begin(), u.end()});
    };
    std::cout << (before != 0 ? "new volumes: " : "volumes: ") << volumes << ", "
              << name(before + 1);
    if (volumes > 1) {
        std::cout << " to " << name(before + volumes);
    }
    std::cout << (before != 0 ? "; the old ones are unchanged, and all are needed\n"
                              : "; all of them are needed\n");
}

// Said when losing one volume would lose files that lie in many others.
void note_long_frames(const seedarc::experimental::PackSummary &s) {
    if (s.max_frame_volumes > 2) {
        std::cerr << "seedarc: note: one compressed block lies in " << s.max_frame_volumes
                  << " volumes; if one of them is lost, the files behind the gap are lost too "
                     "(--block 1M or a faster tier makes the blocks smaller)\n";
    }
}

int compress(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    // --format, or the output's name (.zip, .tar.gz, ...); anything else is a SeedArc archive.
    std::optional<ForeignLayers> foreign;
    bool version_2 = false;
    if (o.format) {
        const auto name = ascii(*o.format);
        version_2 = name && *name == "sarc2";
        if (!name || (*name != "sarc" && !version_2)) {
            foreign = name ? parse_foreign_format(*name) : std::nullopt;
            if (!foreign) {
                return usage_error("--format takes sarc, zip, 7z, tar, tar.gz, tar.bz2, tar.xz, "
                                   "tar.zst, gz, bz2, xz, zst or sarc2 (experimental)");
            }
        }
    } else {
        foreign = foreign_format_for_name(*o.output);
    }
    if (foreign) {
        return compress_foreign(o, *foreign, stop);
    }
    if (o.encrypt && !version_2) {
        return usage_error("--encrypt applies only to zip, 7z and SeedArc archives of format "
                           "version 2 (--format sarc2)");
    }
    PackOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, true, options, choice)) {
        return *bad;
    }
    options.format = version_2 ? 2 : 1;
    if (o.encrypt) {
        auto password = new_password("--encrypt", o.password_stdin, stop);
        if (!password) {
            return report_error(password.error());
        }
        options.password = std::move(*password);
        options.padding = o.pad;
    }
    hint_at_photos(options);
    const auto packed = pack_tree(std::span{o.positional}, *o.output, options, stop);
    if (options.password) {
        seedarc::cli::wipe(*options.password);
    }
    if (!packed) {
        return report_error(packed.error());
    }
    std::cout << "compressed: " << packed->files << " files, " << packed->input_bytes
              << " bytes -> " << packed->archive_bytes << " bytes, " << packed->frames
              << " frames\n"
              << "also: " << packed->empty_directories << " empty directories, "
              << packed->split_files << " files split over frames\n";
    print_recipe(*packed, choice, false);
    print_volumes(o, packed->volumes);
    note_long_frames(*packed);
    if (o.encrypt) {
        std::cout << "encrypted: contents, names and sizes"
                  << (o.pad.value_or(false) ? ", padded" : "") << '\n';
        note_forgotten_password();
    }
    return std::cout ? 0 : 5;
}

// Said once per command that read an archive with an unfinished append behind it.
void note_unfinished(std::uint64_t bytes) {
    if (bytes != 0) {
        std::cerr << "seedarc: warning: an append to this archive is unfinished or still running; "
                     "read as it was before, without the last "
                  << bytes << " bytes (if no append is running: seedarc recover)\n";
    }
}

// `r` of salvage_archive.
int report_salvaged(const std::expected<seedarc::experimental::SalvageSummary, Error> &r,
                    bool password_given) {
    if (!r) {
        return report_error(r.error());
    }
    if (password_given && !r->encrypted) {
        std::cerr << "seedarc: note: what was saved was not encrypted; the password was not used\n";
    }
    const auto say_volumes = [](const std::vector<std::uint32_t> &numbers, std::string_view what) {
        for (const auto n : numbers) {
            std::cerr << "seedarc: volume " << n << what << '\n';
        }
    };
    say_volumes(r->missing_volumes, " is missing");
    say_volumes(r->unusable_volumes, " cannot be used: damaged, or of another archive");
    if (r->end_missing) {
        std::cerr << "seedarc: more volumes are missing behind the last one\n";
    }
    for (const auto &l : r->lost) {
        std::cerr << "seedarc: not saved: " << terminal_text(l.path) << " (" << l.reason << ")\n";
    }
    for (const auto &u : r->undetermined_records) {
        std::cerr << "seedarc: skipped record: " << terminal_text(u) << '\n';
    }
    for (const auto &st : r->possibly_stale) {
        std::cerr << "seedarc: warning: " << terminal_text(st.path) << " (" << st.reason << ")\n";
    }
    if (r->history && r->tail_uncertain) {
        if (r->later_snapshot_unrecognized) {
            std::cerr << "seedarc: warning: archive tail metadata is damaged; at least one later "
                         "snapshot could not be recognized\n";
        } else {
            std::cerr << "seedarc: warning: archive tail is damaged or incomplete; whether later "
                         "snapshots existed is unknown\n";
        }
    }
    if (r->unexplained_bytes != 0) {
        std::cerr << "seedarc: " << r->unexplained_bytes
                  << " bytes of the archive are damaged beyond recognition; files whose names are "
                     "lost may have been there\n";
    }
    std::cout << "salvaged";
    if (r->history) {
        std::cout << " (snapshot " << r->snapshot_generation << ')';
    }
    std::cout << ": " << r->extracted.files << " files, " << r->extracted.bytes << " bytes, "
              << r->extracted.directories << " directories; " << r->lost.size()
              << " files known to be lost\n";
    return !std::cout ? 5 : r->complete() ? 0 : 1;
}

// Of a SeedArc archive or of another program's.
bool password_missing(const seedarc::Error &e) {
    return e.message == seedarc::password_needed ||
           e.message == seedarc::experimental::foreign_password_needed;
}
bool password_error(const seedarc::Error &e) {
    return password_missing(e) || e.message == seedarc::wrong_password;
}

// Runs `attempt` with the password, if any, while the archive needs one (ADR-0023 D5): with
// --password-stdin once, with the first line of standard input; otherwise first without, then
// asked on the terminal, up to three times. The password is wiped afterwards.
template <class Attempt>
auto with_password(bool from_stdin, std::stop_token stop, Attempt attempt)
    -> decltype(attempt(std::optional<std::string>{})) {
    using Result = decltype(attempt(std::optional<std::string>{}));
    std::optional<std::string> password;
    if (from_stdin) {
        password = seedarc::cli::password_from_stdin();
        if (!password) {
            return Result{std::unexpected(
                seedarc::Error{seedarc::ErrorCode::invalid_argument,
                               "--password-stdin: standard input holds no password"})};
        }
    }
    auto r = attempt(password);
    const bool terminal = !from_stdin && seedarc::cli::stdin_is_terminal();
    for (int asked = 0; terminal && asked < 3 && !r && password_error(r.error()); ++asked) {
        if (password) {
            seedarc::cli::wipe(*password);
        }
        if (r.error().message == seedarc::wrong_password) {
            std::cerr << "seedarc: wrong password\n";
        }
        password = seedarc::cli::ask_password("password: ", stop);
        if (!password) {
            break;
        }
        r = attempt(password);
    }
    if (password) {
        seedarc::cli::wipe(*password);
    }
    if (!r && !from_stdin && !terminal && password_missing(r.error())) {
        auto e = r.error();
        e.message += " (asked on a terminal; --password-stdin reads it from standard input)";
        return Result{std::unexpected(std::move(e))};
    }
    return r;
}

// The same for a command that writes a new archive from encrypted ones or appends to one: `attempt`
// runs with the password in `options`, and --pad too.
template <class Options, class Attempt>
auto with_password_in(Options &options, const Operands &o, std::stop_token stop, Attempt attempt) {
    options.padding = o.pad;
    return with_password(o.password_stdin, std::move(stop),
                         [&](const std::optional<std::string> &password) {
                             options.password = password;
                             auto r = attempt();
                             if (options.password) {
                                 seedarc::cli::wipe(*options.password);
                                 options.password.reset();
                             }
                             return r;
                         });
}

// The same for a check that only reads; `check` takes the password. Without the right one what it
// gives lists that alone.
template <class Check>
auto checked_with_password(const Operands &o, std::stop_token stop, Check check) {
    using Result = decltype(check(std::optional<std::string>{}));
    auto r = with_password(
        o.password_stdin, std::move(stop),
        [&](const std::optional<std::string> &password) -> std::expected<Result, seedarc::Error> {
            auto c = check(password);
            for (const auto &issue : c.issues) {
                if (seedarc::Error e{issue.code, issue.message}; password_error(e)) {
                    return std::unexpected(std::move(e));
                }
            }
            return c;
        });
    if (r) {
        return std::move(*r);
    }
    Result none;
    none.issues.push_back({r.error().code, r.error().message, std::nullopt});
    return none;
}

int recover(const fs::path &archive) {
    using namespace seedarc::experimental;
    const auto r = recover_append(archive);
    if (!r) {
        return report_error(r.error());
    }
    switch (r->action) {
    case RecoverSummary::Action::nothing:
        std::cout << "nothing to recover: the archive is complete\n";
        break;
    case RecoverSummary::Action::marker_removed:
        std::cout << "recovered: the last append was complete, only its marker was left\n";
        break;
    case RecoverSummary::Action::cut_back:
        std::cout << "recovered: the archive is as before the interrupted append, "
                  << r->removed_bytes << " unfinished bytes removed\n";
        break;
    }
    return std::cout ? 0 : 5;
}

int append(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    PackOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, false, options, choice)) {
        return *bad;
    }
    if (o.into) {
        const auto text = o.into->generic_u8string();
        options.into.assign(text.begin(), text.end());
        if (options.into.ends_with('/')) {
            options.into.pop_back();
        }
        if (options.into.empty()) {
            return usage_error("--into requires a folder of the archive");
        }
    }
    const auto inputs = std::span{o.positional}.subspan(1);
    const auto r = with_password_in(options, o, stop, [&] {
        return o.in_place ? append_in_place(o.positional.front(), inputs, options, stop)
                          : append_tree(o.positional.front(), inputs, *o.output, options, stop);
    });
    if (!r) {
        return report_error(r.error());
    }
    const auto &added = r->added;
    std::cout << "appended: generation " << r->generation << ", " << added.files << " files, "
              << added.input_bytes << " bytes, " << added.frames << " frames\n"
              << "archive: " << r->old_archive_bytes << " -> " << added.archive_bytes << " bytes, "
              << added.empty_directories << " empty directories\n";
    print_recipe(added, choice, r->recipe_from_last);
    print_volumes(o, added.volumes, r->undo ? r->undo->old_volumes : 0);
    note_long_frames(added);
    if (!r->leftover.empty()) {
        std::cerr << "seedarc: warning: the archive is complete, but " << r->leftover << '\n';
    }
    return std::cout ? 0 : 5;
}

int snapshot(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto &archive = o.positional[0];
    const auto &folder = o.positional[1];

    std::error_code ec;
    const bool direct_exists =
        fs::symlink_status(archive, ec).type() != fs::file_type::not_found && !ec;
    ec.clear();
    const auto vol1 = volume_path(archive, 1);
    const bool vol1_exists =
        !direct_exists && fs::symlink_status(vol1, ec).type() != fs::file_type::not_found && !ec;
    const bool exists = direct_exists || vol1_exists;

    SnapshotOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, !exists, options.pack, choice)) {
        return *bad;
    }
    options.pack.format = 2;
    options.check_content = !o.trust_times;
    options.allow_mass_delete = o.allow_mass_delete;
    if (o.added_time_off) {
        options.added_time_mode = SnapshotAddedTimeMode::off;
    } else if (o.added_time && !o.added_time_now) {
        options.added_time_mode = SnapshotAddedTimeMode::explicit_utc;
        options.explicit_added_time = *o.added_time;
    } else {
        options.added_time_mode = SnapshotAddedTimeMode::now;
    }
    options.pack.added_time.reset();
    if (!exists) {
        hint_at_photos(options.pack);
    }

    std::expected<SnapshotSummary, Error> r =
        std::unexpected(Error{ErrorCode::invalid_argument, "not run"});
    if (!exists) {
        if (o.encrypt) {
            auto password = new_password("--encrypt", o.password_stdin, stop);
            if (!password) {
                return report_error(password.error());
            }
            options.pack.password = std::move(*password);
            options.pack.padding = o.pad;
        }
        r = snapshot_tree(archive, folder, options, stop);
        if (options.pack.password) {
            seedarc::cli::wipe(*options.pack.password);
        }
    } else {
        if (o.encrypt && !is_encrypted_archive(direct_exists ? archive : vol1).value_or(false)) {
            return usage_error("--encrypt applies only when creating a new history archive "
                               "(use seedarc encrypt on an existing archive)");
        }
        r = with_password_in(options.pack, o, stop,
                             [&] { return snapshot_tree(archive, folder, options, stop); });
    }
    if (!r) {
        return report_error(r.error());
    }
    if (r->clock_fallback) {
        std::cerr << "seedarc: note: " << r->fallback_reason << '\n';
    }
    if (r->skipped_self != 0) {
        std::cerr << "seedarc: note: skipped " << r->skipped_self
                  << " archive file(s) inside the source folder\n";
    }
    for (const auto &w : r->warnings) {
        std::cerr << "seedarc: warning: " << terminal_text(w) << '\n';
    }
    if (r->unchanged) {
        std::cout << "snapshot: no changes, archive untouched (still at snapshot " << r->generation
                  << ")\n";
        return std::cout ? 0 : 5;
    }
    if (r->created) {
        std::cout << "snapshot: created generation 0, " << r->stored_files << " files, "
                  << r->added.input_bytes << " bytes -> " << r->added.archive_bytes << " bytes, "
                  << r->added.frames << " frames, " << r->added_empty_dirs
                  << " empty directories\n";
    } else {
        std::cout << "snapshot: generation " << r->generation << ", " << r->stored_files
                  << " stored, " << r->ref_files << " referenced, " << r->deleted_files
                  << " deleted (" << r->net_deleted_files << " net deleted), "
                  << r->added_empty_dirs << " empty dirs added, " << r->deleted_empty_dirs
                  << " empty dirs deleted\n"
                  << "archive: " << r->old_archive_bytes << " -> " << r->added.archive_bytes
                  << " bytes, " << r->added.frames << " new frames\n";
        if (r->deleted_files != 0) {
            std::cerr << "seedarc: note: deleted files remain in older snapshots; use seedarc "
                         "erase to permanently remove them before sharing\n";
        }
    }
    print_recipe(r->added, choice, r->recipe_from_last);
    Operands vol_o = o;
    vol_o.in_place = true;
    print_volumes(vol_o, r->added.volumes, r->undo ? r->undo->old_volumes : 0);
    note_long_frames(r->added);
    if (r->created && o.encrypt) {
        std::cout << "encrypted: contents, names and sizes"
                  << (o.pad.value_or(false) ? ", padded" : "") << '\n';
        note_forgotten_password();
    }
    if (!r->leftover.empty()) {
        std::cerr << "seedarc: warning: the archive is complete, but " << r->leftover << '\n';
    }
    return std::cout ? 0 : 5;
}

int consolidate(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    PackOptions options;
    PackChoice choice;
    if (const auto bad = pack_options(o, false, options, choice)) {
        return *bad;
    }
    if (o.keep_latest) {
        options.history_keep = HistoryKeep::latest;
    } else if (o.keep_last) {
        options.history_keep = HistoryKeep::last_n;
        options.history_keep_last = *o.keep_last;
    }
    options.drop_history = o.drop_history;
    const auto r = with_password_in(options, o, stop, [&] {
        return consolidate_archive(o.positional.front(), *o.output, options, stop);
    });
    if (!r) {
        return report_error(r.error());
    }
    const auto &packed = r->packed;
    std::cout << "consolidated: " << r->generations_before;
    if (r->generations_after > 1) {
        std::cout << " -> " << r->generations_after;
    }
    std::cout << " generations, " << r->archive_bytes_before << " -> " << packed.archive_bytes
              << " bytes\n"
              << "files: " << packed.files << ", " << packed.input_bytes << " bytes, "
              << packed.frames << " frames, " << packed.empty_directories << " empty directories\n";
    print_recipe(packed, choice, r->recipe_from_last);
    print_volumes(o, packed.volumes);
    note_long_frames(packed);
    if (!r->leftover.empty()) {
        std::cerr << "seedarc: warning: the archive is complete, but " << r->leftover << '\n';
    }
    return std::cout ? 0 : 5;
}

// Archive paths from the command line: UTF-8, '/' separated (on Windows '\' is taken as '/').
// A path with no UTF-8 spelling (an unpaired surrogate on Windows) is a usage error, not an
// unexpected failure (review 2026-12-14 R23).
std::optional<std::vector<std::string>> archive_paths(std::span<const fs::path> given) {
    std::vector<std::string> out;
    for (const auto &p : given) {
        try {
            const auto u = p.generic_u8string();
            out.emplace_back(reinterpret_cast<const char *>(u.data()), u.size());
        } catch (const std::system_error &) {
            return std::nullopt;
        }
    }
    return out;
}

int describe(const fs::path &archive, bool password_stdin, std::stop_token stop) {
    const auto d = with_password(password_stdin, stop, [&](const auto &password) {
        return seedarc::experimental::describe_archive(archive, password);
    });
    if (!d) {
        return report_error(d.error());
    }
    std::cout << "{\"format\":\"seedarc\",\"format_version\":" << d->format_version
              << ",\"experimental\":" << (d->experimental ? "true" : "false")
              << ",\"archive_bytes\":" << d->archive_bytes << ",\"files\":" << d->files
              << ",\"empty_directories\":" << d->empty_directories
              << ",\"split_files\":" << d->split_files << ",\"trailer_level\":" << d->trailer_level
              << ",\"recipe\":" << json_string(d->recipe) << ",\"recipe_seed\":" << d->recipe_seed
              << ",\"generations\":[";
    for (std::size_t i = 0; i < d->generations.size(); ++i) {
        const auto &g = d->generations[i];
        std::cout << (i == 0 ? "" : ",") << "{\"index\":" << g.index << ",\"files\":" << g.files
                  << ",\"frames\":" << g.frames << ",\"raw_bytes\":" << g.raw_bytes
                  << ",\"recipe\":" << json_string(g.recipe)
                  << ",\"recipe_seed\":" << g.recipe_seed;
        if (d->format_version == 2) {
            std::cout << ",\"content_fingerprint\":\"" << g.content_fingerprint
                      << "\",\"front_tables\":" << (g.front_tables ? "true" : "false");
            if (d->encrypted) {
                std::cout << ",\"padded\":" << (g.padded ? "true" : "false");
            }
            if (g.added_time) {
                std::cout << ",\"added_time\":" << *g.added_time;
            }
            if (g.recovery_bytes != 0) {
                using Kind = seedarc::experimental::Recovery::Kind;
                std::cout << ",\"recovery\":\"" << g.recovery.value
                          << (g.recovery.kind == Kind::volumes ? "v" : "%")
                          << "\",\"recovery_bytes\":" << g.recovery_bytes;
                if (g.recovery.kind == Kind::volumes) {
                    std::cout << ",\"recovery_volume_size\":" << g.recovery_volume_size;
                }
            }
            if (!g.note.empty()) {
                std::cout << ",\"note\":" << json_string(g.note);
            }
            if (d->history) {
                std::cout << ",\"ref_files\":" << g.ref_files
                          << ",\"deleted_files\":" << g.deleted_files
                          << ",\"deleted_dirs\":" << g.deleted_dirs;
            } else if (g.removed_files_from_here != 0 || g.omitted_change_log_entries != 0 ||
                       !g.change_log.empty()) {
                std::cout << ",\"removed_files_from_here\":" << g.removed_files_from_here
                          << ",\"omitted_change_log_entries\":" << g.omitted_change_log_entries
                          << ",\"change_log\":[";
                for (std::size_t k = 0; k < g.change_log.size(); ++k) {
                    const auto &entry = g.change_log[k];
                    using Kind = seedarc::experimental::ChangeLogKind;
                    using TargetKind = seedarc::experimental::ChangeLogTargetKind;
                    std::cout << (k == 0 ? "" : ",") << "{\"kind\":\""
                              << (entry.kind == Kind::replaced ? "replaced" : "removed") << '"';
                    if (entry.time) {
                        std::cout << ",\"time\":" << *entry.time;
                    }
                    std::cout << ",\"file_count\":" << entry.file_count
                              << ",\"empty_dir_count\":" << entry.empty_dir_count
                              << ",\"targets\":[";
                    for (std::size_t t = 0; t < entry.targets.size(); ++t) {
                        const auto &target = entry.targets[t];
                        std::cout << (t == 0 ? "" : ",") << "{\"kind\":\""
                                  << (target.kind == TargetKind::directory ? "directory" : "file")
                                  << "\",\"files\":" << target.files
                                  << ",\"path\":" << json_string(target.path) << '}';
                    }
                    std::cout << "]}";
                }
                std::cout << ']';
            }
        }
        std::cout << '}';
    }
    std::cout << "],\"frames\":" << d->frames
              << ",\"max_frame_raw_bytes\":" << d->max_frame_raw_bytes
              << ",\"raw_bytes\":" << d->raw_bytes << ",\"alias_files\":" << d->alias_files
              << ",\"alias_bytes\":" << d->alias_bytes
              << ",\"expanded_bytes\":" << d->expanded_bytes
              << ",\"trailer_stored_bytes\":" << d->trailer_stored_bytes
              << ",\"trailer_raw_bytes\":" << d->trailer_raw_bytes;
    if (d->history) {
        std::cout << ",\"history\":true,\"stored_files\":" << d->stored_files
                  << ",\"ref_files\":" << d->ref_files;
    }
    if (d->volumes != 0) {
        std::cout << ",\"volumes\":" << d->volumes << ",\"volume_size\":" << d->volume_size;
    }
    if (d->encrypted) {
        std::cout << ",\"encrypted\":true,\"decrypted_bytes\":" << d->decrypted_bytes;
    }
    if (d->unfinished_bytes != 0) {
        std::cout << ",\"unfinished_append_bytes\":" << d->unfinished_bytes;
    }
    std::cout << "}\n";
    return std::cout ? 0 : 5;
}

std::string sources_json(std::span<const seedarc::experimental::GenerationSource> sources) {
    std::string out = "[";
    for (std::size_t i = 0; i < sources.size(); ++i) {
        out += (i == 0 ? "{\"input\":" : ",{\"input\":") + std::to_string(sources[i].input) +
               ",\"generation\":" + std::to_string(sources[i].generation) + "}";
    }
    return out + "]";
}

// splice / split --check: every problem found, or the new archive's numbers. Exit code: 0, or
// that of the first problem.
int print_check(const seedarc::experimental::GenerationsCheck &c, bool json) {
    if (json) {
        std::cout << "{\"ok\":" << (c.ok() ? "true" : "false") << ",\"issues\":[";
        for (std::size_t i = 0; i < c.issues.size(); ++i) {
            const auto &issue = c.issues[i];
            std::cout << (i == 0 ? "" : ",") << "{\"code\":\"" << code_name(issue.code)
                      << "\",\"message\":" << json_string(issue.message);
            if (issue.input) {
                std::cout << ",\"input\":" << *issue.input;
            }
            std::cout << '}';
        }
        std::cout << "],\"path_conflicts\":" << c.path_conflicts
                  << ",\"generations\":" << sources_json(c.generations) << ",\"files\":" << c.files
                  << ",\"empty_directories\":" << c.empty_directories << ",\"frames\":" << c.frames
                  << ",\"bytes_before_trailer\":" << c.bytes_before_trailer << "}\n";
    } else if (c.ok()) {
        std::cout << "check: ok, " << c.generations.size() << " generations, " << c.files
                  << " files, " << c.empty_directories << " empty directories, " << c.frames
                  << " frames, " << c.bytes_before_trailer << " bytes before the trailer\n";
    } else {
        for (const auto &issue : c.issues) {
            std::cerr << "seedarc: " << terminal_text(issue.message) << '\n';
        }
    }
    if (!std::cout) {
        return 5;
    }
    return c.ok() ? 0 : exit_code(c.issues.front().code);
}

int print_generations(std::string_view verb, const seedarc::experimental::GenerationsSummary &s,
                      const Operands &o) {
    if (o.json) {
        std::cout << "{\"generations\":" << sources_json(s.generations) << ",\"files\":" << s.files
                  << ",\"empty_directories\":" << s.empty_directories << ",\"frames\":" << s.frames
                  << ",\"archive_bytes\":" << s.archive_bytes
                  << ",\"input_archive_bytes\":" << s.input_archive_bytes;
        if (s.volumes != 0) {
            std::cout << ",\"volumes\":" << s.volumes;
        }
        std::cout << "}\n";
    } else {
        std::cout << verb << ": " << s.generations.size() << " generations, " << s.files
                  << " files, " << s.empty_directories << " empty directories, " << s.frames
                  << " frames\n"
                  << "archive: " << s.input_archive_bytes << " bytes read -> " << s.archive_bytes
                  << " bytes\n";
        for (std::size_t i = 0; i < s.generations.size(); ++i) {
            std::cout << "generation " << i << ": archive " << s.generations[i].input + 1
                      << ", generation " << s.generations[i].generation << '\n';
        }
        print_volumes(o, s.volumes);
    }
    return std::cout ? 0 : 5;
}

// What --check looks at: the output, or its first volume.
fs::path first_output(const Operands &o) {
    return o.volume_size ? seedarc::experimental::volume_path(*o.output, 1) : *o.output;
}

int slice_or_join(const Operands &o, bool slice, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto &archive = o.positional.front();
    const auto r = slice ? slice_archive(archive, *o.output, *o.volume_size, {}, stop)
                         : join_archive(archive, *o.output, {}, stop);
    if (!r) {
        return report_error(r.error());
    }
    std::cout << (slice ? "sliced: " : "joined: ") << r->archive_bytes << " bytes\n";
    print_volumes(o, r->volumes);
    if (r->recovery_too_small) {
        std::cerr << "seedarc: warning: the recovery data was made for smaller volumes; losing as "
                     "many of these may be more than it can repair (seedarc protect with "
                     "--volume-size and --recovery makes it anew)\n";
    }
    return std::cout ? 0 : 5;
}

int repair(const Operands &o, std::size_t threads, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto &archive = o.positional.front();
    RepairOptions options{threads, o.memory_budget, std::nullopt};
    const auto r = with_password(o.password_stdin, stop, [&](const auto &password) {
        options.password = password;
        auto done = o.check_only ? check_repair(archive, options, stop)
                                 : repair_archive(archive, *o.output, options, stop);
        if (options.password) {
            seedarc::cli::wipe(*options.password);
        }
        return done;
    });
    if (!r) {
        return report_error(r.error());
    }
    if (!r->contents_checked) {
        std::cerr << "seedarc: note: the archive is encrypted; without its password only what the "
                     "recovery data covers was checked (--password-stdin: the contents too)\n";
    }
    if (r->unprotected != 0 && !r->contents_checked) {
        std::cerr << "seedarc: warning: " << r->unprotected
                  << " generations have no recovery data; damage in them would not be noticed\n";
    } else if (r->unprotected != 0) {
        std::cerr << "seedarc: note: " << r->unprotected
                  << " generations have no recovery data; they were checked and are whole\n";
    }
    if (r->left_out_bytes != 0) {
        std::cerr << "seedarc: warning: " << r->left_out_bytes
                  << " bytes at the end belong to no generation that can be read (an unfinished "
                     "append, or a damaged generation without recovery data); a repaired archive "
                     "leaves them out\n";
    }
    if (r->intact()) {
        const bool whole = r->contents_checked || r->unprotected == 0;
        std::cout << "nothing to repair" << (whole ? ": the archive is whole" : " was found")
                  << (o.check_only ? "" : "; nothing was written") << '\n';
        return std::cout ? 0 : 5;
    }
    std::cout << (o.check_only ? "can be repaired: " : "repaired: ") << r->damaged_bytes
              << " damaged or missing bytes of " << r->archive_bytes << '\n';
    if (r->only_counted) {
        std::cout << "there is enough recovery data; rebuilding was not tried\n";
    }
    if (!r->volumes.empty()) {
        std::cout << (o.check_only ? "volumes to replace:" : "volumes written:");
        for (const auto n : r->volumes) {
            std::cout << ' ' << n;
        }
        std::cout << (o.check_only ? "\n" : "; put them beside the others\n");
    }
    return std::cout ? 0 : 5;
}

int protect(const Operands &o, std::size_t threads, std::stop_token stop) {
    using namespace seedarc::experimental;
    if (o.check_only) {
        return print_check(checked_with_password(o, stop,
                                                 [&](const auto &password) {
                                                     return check_protect(o.positional.front(),
                                                                          first_output(o), stop,
                                                                          password);
                                                 }),
                           o.json);
    }
    GenerationsOptions options;
    options.jobs = threads;
    options.memory_budget = o.memory_budget;
    options.volume_size = o.volume_size;
    options.recovery = o.recovery.value_or(Recovery{Recovery::Kind::percent, 5});
    const auto r = with_password_in(options, o, stop, [&] {
        return protect_archive(o.positional.front(), *o.output, options, stop);
    });
    return r ? print_generations("protected", *r, o) : report_error(r.error());
}

int strip(const Operands &o, std::size_t threads, std::stop_token stop) {
    using namespace seedarc::experimental;
    StripOptions options;
    options.jobs = threads;
    options.memory_budget = o.memory_budget;
    options.volume_size = o.volume_size;
    options.only_change_log = o.only_log;
    if (o.check_only) {
        return print_check(checked_with_password(o, stop,
                                                 [&](const auto &password) {
                                                     StripOptions check_opts = options;
                                                     check_opts.password = password;
                                                     auto r =
                                                         check_strip(o.positional.front(),
                                                                     *o.output, check_opts, stop);
                                                     if (check_opts.password) {
                                                         seedarc::cli::wipe(*check_opts.password);
                                                     }
                                                     return r;
                                                 }),
                           o.json);
    }
    const auto r = with_password_in(options, o, stop, [&] {
        return strip_archive(o.positional.front(), *o.output, options, stop);
    });
    return r ? print_generations("stripped", *r, o) : report_error(r.error());
}

int splice_or_split(const Operands &o, bool splice, std::size_t threads, std::stop_token stop) {
    using namespace seedarc::experimental;
    const std::span<const std::uint32_t> chosen =
        o.generations ? std::span<const std::uint32_t>{*o.generations}
                      : std::span<const std::uint32_t>{};
    if (o.check_only) {
        return print_check(
            checked_with_password(o, stop,
                                  [&](const auto &password) {
                                      return splice ? check_splice(o.positional, first_output(o),
                                                                   stop, password)
                                                    : check_split(o.positional.front(), chosen,
                                                                  first_output(o), stop, password);
                                  }),
            o.json);
    }
    GenerationsOptions options;
    options.jobs = threads;
    options.memory_budget = o.memory_budget;
    options.volume_size = o.volume_size;
    options.recovery = o.recovery;
    const auto r = with_password_in(options, o, stop, [&] {
        return splice ? splice_archives(o.positional, *o.output, options, stop)
                      : split_archive(o.positional.front(), chosen, *o.output, options, stop);
    });
    if (!r) {
        return report_error(r.error());
    }
    return print_generations(splice ? "spliced" : "split", *r, o);
}

std::string_view remove_action_name(seedarc::experimental::RemoveAction action) {
    using seedarc::experimental::RemoveAction;
    switch (action) {
    case RemoveAction::copy:
        return "copy";
    case RemoveAction::rebuild:
        return "rebuild";
    case RemoveAction::drop:
        return "drop";
    }
    return "copy";
}

std::string
remove_generations_json(std::span<const seedarc::experimental::RemoveGenerationPlan> gens) {
    std::string out = "[";
    for (std::size_t i = 0; i < gens.size(); ++i) {
        const auto &g = gens[i];
        out += (i == 0 ? "{" : ",{");
        out += "\"old_generation\":" + std::to_string(g.old_generation) + ",\"new_generation\":";
        out += g.new_generation ? std::to_string(*g.new_generation) : std::string{"null"};
        out += ",\"action\":\"" + std::string{remove_action_name(g.action)} +
               "\",\"kept_files\":" + std::to_string(g.kept_files) +
               ",\"removed_files\":" + std::to_string(g.removed_files) +
               ",\"kept_bytes\":" + std::to_string(g.kept_bytes) +
               ",\"removed_bytes\":" + std::to_string(g.removed_bytes) +
               ",\"recipe\":" + json_string(g.recipe) + "}";
    }
    return out + "]";
}

int print_remove_check(const seedarc::experimental::RemovePlan &p, bool json) {
    if (json) {
        std::cout << "{\"ok\":" << (p.ok() ? "true" : "false") << ",\"issues\":[";
        for (std::size_t i = 0; i < p.issues.size(); ++i) {
            const auto &issue = p.issues[i];
            std::cout << (i == 0 ? "" : ",") << "{\"code\":\"" << code_name(issue.code)
                      << "\",\"message\":" << json_string(issue.message) << '}';
        }
        std::cout << "],\"generations\":" << remove_generations_json(p.generations)
                  << ",\"removed_files\":" << p.removed_files
                  << ",\"removed_bytes\":" << p.removed_bytes
                  << ",\"removed_empty_directories\":" << p.removed_empty_directories
                  << ",\"added_empty_directories\":" << p.added_empty_directories
                  << ",\"kept_files\":" << p.kept_files << ",\"kept_bytes\":" << p.kept_bytes
                  << ",\"kept_empty_directories\":" << p.kept_empty_directories
                  << ",\"staging_bytes\":" << p.staging_bytes
                  << ",\"copied_frame_bytes\":" << p.copied_frame_bytes
                  << ",\"input_archive_bytes\":" << p.input_archive_bytes << "}\n";
    } else if (p.ok()) {
        std::size_t copied = 0, rebuilt = 0, dropped = 0;
        for (const auto &g : p.generations) {
            if (g.action == seedarc::experimental::RemoveAction::copy) {
                ++copied;
            } else if (g.action == seedarc::experimental::RemoveAction::rebuild) {
                ++rebuilt;
            } else {
                ++dropped;
            }
        }
        std::cout << "check: ok, removing " << p.removed_files << " files (" << p.removed_bytes
                  << " bytes), " << p.removed_empty_directories << " empty directories; keeping "
                  << p.kept_files << " files (" << p.kept_bytes << " bytes), "
                  << p.kept_empty_directories << " empty directories (" << p.added_empty_directories
                  << " added)\n"
                  << "generations: " << copied << " copy, " << rebuilt << " rebuild, " << dropped
                  << " drop; staging: " << p.staging_bytes << " bytes\n";
    } else {
        for (const auto &issue : p.issues) {
            std::cerr << "seedarc: " << terminal_text(issue.message) << '\n';
        }
    }
    if (!std::cout) {
        return 5;
    }
    return p.ok() ? 0 : exit_code(p.issues.front().code);
}

int remove_cmd(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto chosen = archive_paths(std::span{o.positional}.subspan(1));
    if (!chosen) {
        return usage_error("a path to remove is not valid Unicode");
    }
    RemoveOptions options;
    options.jobs = o.jobs;
    options.memory_budget = o.memory_budget;
    options.volume_size = o.volume_size;
    options.recovery = o.recovery;
    if (o.log) {
        ChangeLogRecord rec;
        rec.kind = ChangeLogKind::removed;
        if (o.added_time_off) {
            rec.time = std::nullopt;
        } else if (o.added_time) {
            rec.time = *o.added_time;
        } else {
            using namespace std::chrono;
            rec.time = duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
        }
        options.change_log = rec;
    }
    if (o.check_only) {
        return print_remove_check(
            checked_with_password(o, stop,
                                  [&](const auto &password) {
                                      RemoveOptions check_opts = options;
                                      check_opts.password = password;
                                      auto r = check_remove(o.positional.front(), *chosen,
                                                            first_output(o), check_opts, stop);
                                      if (check_opts.password) {
                                          seedarc::cli::wipe(*check_opts.password);
                                      }
                                      return r;
                                  }),
            o.json);
    }
    const auto r = with_password_in(options, o, stop, [&] {
        return remove_from_archive(o.positional.front(), *chosen, *o.output, options, stop);
    });
    if (!r) {
        return report_error(r.error());
    }
    if (o.json) {
        std::cout << "{\"generations\":" << remove_generations_json(r->generations)
                  << ",\"removed_files\":" << r->removed_files
                  << ",\"removed_bytes\":" << r->removed_bytes
                  << ",\"removed_empty_directories\":" << r->removed_empty_directories
                  << ",\"added_empty_directories\":" << r->added_empty_directories
                  << ",\"files\":" << r->files << ",\"empty_directories\":" << r->empty_directories
                  << ",\"frames\":" << r->frames << ",\"archive_bytes\":" << r->archive_bytes
                  << ",\"input_archive_bytes\":" << r->input_archive_bytes
                  << ",\"leftover\":" << json_string(r->leftover);
        if (r->volumes != 0) {
            std::cout << ",\"volumes\":" << r->volumes;
        }
        if (r->change_log_dropped) {
            std::cout << ",\"change_log_dropped\":true";
        }
        if (r->change_log_omitted != 0) {
            std::cout << ",\"change_log_omitted\":" << r->change_log_omitted;
        }
        std::cout << "}\n";
    } else {
        std::cout << "removed: " << r->removed_files << " files (" << r->removed_bytes
                  << " bytes), " << r->removed_empty_directories << " empty directories\n"
                  << "archive: " << r->input_archive_bytes << " -> " << r->archive_bytes
                  << " bytes, " << r->files << " files, " << r->empty_directories
                  << " empty directories (" << r->added_empty_directories << " added), "
                  << r->frames << " frames\n";
        for (const auto &g : r->generations) {
            std::cout << "generation " << g.old_generation << ": " << remove_action_name(g.action);
            if (g.new_generation) {
                std::cout << " -> generation " << *g.new_generation;
            }
            std::cout << " (" << g.kept_files << " kept, " << g.removed_files << " removed)\n";
        }
        print_volumes(o, r->volumes);
    }
    if (r->change_log_dropped) {
        std::cerr << "seedarc: warning: the archive change log exceeded the 4 MiB limit; this "
                     "removal was not recorded in the change log\n";
    } else if (r->change_log_omitted != 0) {
        std::cerr << "seedarc: note: " << r->change_log_omitted
                  << " older change log entries were omitted to stay within the size limit\n";
    }
    if (!r->leftover.empty()) {
        std::cerr << "seedarc: warning: the archive is complete, but " << terminal_text(r->leftover)
                  << '\n';
    }
    return std::cout ? 0 : 5;
}

std::string
erase_generations_json(std::span<const seedarc::experimental::EraseGenerationPlan> gens) {
    std::string out = "[";
    for (std::size_t i = 0; i < gens.size(); ++i) {
        const auto &g = gens[i];
        out += (i == 0 ? "{" : ",{");
        out += "\"old_generation\":" + std::to_string(g.old_generation) + ",\"new_generation\":";
        out += g.new_generation ? std::to_string(*g.new_generation) : std::string{"null"};
        out += ",\"action\":\"" + std::string{remove_action_name(g.action)} +
               "\",\"kept_stored_files\":" + std::to_string(g.kept_stored_files) +
               ",\"erased_stored_files\":" + std::to_string(g.erased_stored_files) +
               ",\"materialized_files\":" + std::to_string(g.materialized_files) +
               ",\"has_note\":" + std::string{g.has_note ? "true" : "false"} +
               ",\"recipe\":" + json_string(g.recipe) + "}";
    }
    return out + "]";
}

std::string string_array_json(std::span<const std::string> items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        out += (i == 0 ? "" : ",") + json_string(items[i]);
    }
    return out + "]";
}

std::string u32_array_json(std::span<const std::uint32_t> items) {
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        out += (i == 0 ? "" : ",") + std::to_string(items[i]);
    }
    return out + "]";
}

void print_erase_reminders(std::span<const std::string> same_content,
                           std::span<const std::uint32_t> note_gens, bool check_only) {
    for (const auto &p : same_content) {
        std::cerr << "seedarc: warning: identical content still exists at another path: "
                  << terminal_text(p) << '\n';
    }
    if (!note_gens.empty()) {
        std::cerr << "seedarc: note: generation notes are kept (new snapshot";
        if (note_gens.size() > 1) {
            std::cerr << 's';
        }
        for (std::size_t i = 0; i < note_gens.size(); ++i) {
            std::cerr << (i == 0 ? " " : ", ") << note_gens[i];
        }
        std::cerr << "); check whether any note mentions an erased filename\n";
    }
    if (!check_only) {
        std::cerr << "seedarc: note: erase writes a new archive and cannot remove external copies "
                     "or the old archive file; if the source folder still has the erased file(s), "
                     "the next snapshot will store them again\n";
    }
}

int print_erase_check(const seedarc::experimental::ErasePlan &p, bool json) {
    if (json) {
        std::cout << "{\"ok\":" << (p.ok() ? "true" : "false") << ",\"issues\":[";
        for (std::size_t i = 0; i < p.issues.size(); ++i) {
            const auto &issue = p.issues[i];
            std::cout << (i == 0 ? "" : ",") << "{\"code\":\"" << code_name(issue.code)
                      << "\",\"message\":" << json_string(issue.message) << '}';
        }
        std::cout << "],\"generations\":" << erase_generations_json(p.generations)
                  << ",\"erased_stored_files\":" << p.erased_stored_files
                  << ",\"erased_refs\":" << p.erased_refs
                  << ",\"kept_stored_files\":" << p.kept_stored_files
                  << ",\"same_content_survivors\":" << string_array_json(p.same_content_survivors)
                  << ",\"retained_note_generations\":"
                  << u32_array_json(p.retained_note_generations)
                  << ",\"input_archive_bytes\":" << p.input_archive_bytes << "}\n";
    } else if (p.ok()) {
        std::cout << "check: ok, erasing " << p.erased_stored_files << " stored files and "
                  << p.erased_refs << " references; keeping " << p.kept_stored_files
                  << " stored files\n";
        for (const auto &g : p.generations) {
            std::cout << "snapshot " << g.old_generation << ": " << remove_action_name(g.action);
            if (g.new_generation) {
                std::cout << " -> snapshot " << *g.new_generation;
            }
            std::cout << " (" << g.kept_stored_files << " kept, " << g.erased_stored_files
                      << " erased, " << g.materialized_files << " materialized)\n";
        }
        print_erase_reminders(p.same_content_survivors, p.retained_note_generations, true);
    } else {
        for (const auto &issue : p.issues) {
            std::cerr << "seedarc: " << terminal_text(issue.message) << '\n';
        }
    }
    if (!std::cout) {
        return 5;
    }
    return p.ok() ? 0 : exit_code(p.issues.front().code);
}

int erase_cmd(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto chosen = archive_paths(std::span{o.positional}.subspan(1));
    if (!chosen) {
        return usage_error("a path to erase is not valid Unicode");
    }
    if (o.check_only) {
        return print_erase_check(checked_with_password(o, stop,
                                                       [&](const auto &password) {
                                                           return check_erase(
                                                               o.positional.front(), *chosen,
                                                               first_output(o), stop, password);
                                                       }),
                                 o.json);
    }
    EraseOptions options;
    options.jobs = o.jobs;
    options.memory_budget = o.memory_budget;
    options.volume_size = o.volume_size;
    options.recovery = o.recovery;
    const auto r = with_password_in(options, o, stop, [&] {
        return erase_from_archive(o.positional.front(), *chosen, *o.output, options, stop);
    });
    if (!r) {
        return report_error(r.error());
    }
    if (o.json) {
        std::cout << "{\"generations\":" << erase_generations_json(r->generations)
                  << ",\"erased_stored_files\":" << r->erased_stored_files
                  << ",\"erased_refs\":" << r->erased_refs
                  << ",\"same_content_survivors\":" << string_array_json(r->same_content_survivors)
                  << ",\"retained_note_generations\":"
                  << u32_array_json(r->retained_note_generations) << ",\"files\":" << r->files
                  << ",\"empty_directories\":" << r->empty_directories
                  << ",\"stored_files\":" << r->stored_files << ",\"frames\":" << r->frames
                  << ",\"archive_bytes\":" << r->archive_bytes
                  << ",\"input_archive_bytes\":" << r->input_archive_bytes
                  << ",\"leftover\":" << json_string(r->leftover);
        if (r->volumes != 0) {
            std::cout << ",\"volumes\":" << r->volumes;
        }
        std::cout << "}\n";
    } else {
        std::cout << "erased: " << r->erased_stored_files << " stored files, " << r->erased_refs
                  << " references\n"
                  << "archive: " << r->input_archive_bytes << " -> " << r->archive_bytes
                  << " bytes, " << r->files << " latest files, " << r->empty_directories
                  << " latest empty directories, " << r->stored_files << " stored files, "
                  << r->frames << " frames\n";
        for (const auto &g : r->generations) {
            std::cout << "snapshot " << g.old_generation << ": " << remove_action_name(g.action);
            if (g.new_generation) {
                std::cout << " -> snapshot " << *g.new_generation;
            }
            std::cout << " (" << g.kept_stored_files << " kept, " << g.erased_stored_files
                      << " erased, " << g.materialized_files << " materialized)\n";
        }
        print_volumes(o, r->volumes);
        print_erase_reminders(r->same_content_survivors, r->retained_note_generations, false);
    }
    if (!r->leftover.empty()) {
        std::cerr << "seedarc: warning: the archive is complete, but " << terminal_text(r->leftover)
                  << '\n';
    }
    return std::cout ? 0 : 5;
}

// An error of a command that only reads, with a word about repair when that could help.
int report_unreadable(const fs::path &archive, const Error &error) {
    const auto code = report_error(error);
    if ((error.code == ErrorCode::integrity_error || error.code == ErrorCode::malformed_archive) &&
        seedarc::experimental::may_be_repairable(archive)) {
        std::cerr << "seedarc: if the archive has recovery data, repair can restore it; repair "
                     "--check tells\n";
    }
    return code;
}

int list(const fs::path &archive, std::optional<std::uint32_t> at, bool password_stdin,
         std::stop_token stop) {
    const auto l = with_password(password_stdin, stop, [&](const auto &password) {
        seedarc::experimental::ListOptions options;
        options.password = password;
        options.at_generation = at;
        return seedarc::experimental::list_archive(archive, options);
    });
    if (!l) {
        return report_unreadable(archive, l.error());
    }
    note_unfinished(l->unfinished_bytes);
    std::uint64_t bytes = 0;
    for (const auto &f : l->files) {
        bytes += f.size;
    }
    // Paths go to a terminal escaped (R20); to a pipe or file byte for byte.
    const bool terminal = stdout_is_terminal();
    const auto shown = [terminal](const std::string &path) {
        return terminal ? terminal_text(path) : path;
    };
    std::cout << "size\tmodified (UTC)\tgeneration\tframes\tdecode bytes\talias\tpath\n";
    for (const auto &f : l->files) {
        if (!std::cout) {
            return 5; // a closed pipe (| head): stop, main reports it (review 2026-12-14 R24)
        }
        if (stop.stop_requested()) {
            return report_error({ErrorCode::cancelled, "cancelled"});
        }
        std::cout << f.size << '\t' << utc_text(f.modified) << '\t' << f.generation;
        if (f.source_generation) {
            std::cout << " (ref:" << *f.source_generation << ')';
        }
        std::cout << '\t' << f.first_frame;
        if (f.frames > 1) {
            std::cout << '-' << f.first_frame + f.frames - 1;
        }
        std::cout << '\t' << f.decode_bytes << '\t' << (f.alias ? "alias" : "-") << '\t'
                  << shown(f.path) << '\n';
    }
    for (const auto &d : l->empty_directories) {
        std::cout << "-\t-\t-\t-\t-\t-\t" << shown(d) << "/\n";
    }
    std::cout << l->files.size() << " files, " << bytes << " bytes, " << l->empty_directories.size()
              << " empty directories";
    if (l->history) {
        std::cout << ", snapshot " << l->snapshot_generation;
    }
    std::cout << '\n';
    return std::cout ? 0 : 5;
}

// ---- archives of other programs (ADR-0023) ----

std::string_view kind_name(seedarc::experimental::ForeignEntryKind kind) {
    using enum seedarc::experimental::ForeignEntryKind;
    switch (kind) {
    case file:
        return "file";
    case directory:
        return "directory";
    case symlink:
        return "symlink";
    case hardlink:
        return "hardlink";
    case special:
        return "special";
    case alternate_stream:
        return "stream";
    case anti:
        return "anti-item";
    }
    return "?";
}

std::string layers_name(const seedarc::experimental::ForeignLayers &layers) {
    std::string out{seedarc::experimental::foreign_format_name(layers.outer)};
    if (layers.inner) {
        out = std::string{seedarc::experimental::foreign_format_name(*layers.inner)} + "." + out;
    }
    return out;
}

// The line that says how legacy names were read, if any were.
std::string legacy_names_note(const std::optional<seedarc::experimental::ForeignNameEncoding> &used,
                              seedarc::experimental::ForeignNameEncoding asked) {
    using seedarc::experimental::ForeignNameEncoding;
    if (!used) {
        return {};
    }
    return std::string{"names not marked as Unicode read as "} +
           std::string{seedarc::experimental::foreign_name_encoding_label(*used)} +
           (asked == ForeignNameEncoding::automatic ? " (guessed; --name-encoding chooses)" : "") +
           "\n";
}

int encrypt(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto &archive = o.positional.front();
    const auto encrypted = is_encrypted_archive(archive);
    if (!encrypted) {
        return report_error(encrypted.error());
    }
    EncryptOptions options;
    options.padding = o.pad;
    if (*encrypted) { // checked before the new one is asked for
        const auto known = with_password(
            o.password_stdin, stop,
            [&](const std::optional<std::string> &password) -> std::expected<void, Error> {
                auto r = check_archive_password(archive, password);
                if (r) {
                    options.password = password;
                }
                return r;
            });
        if (!known) {
            return report_error(known.error());
        }
    }
    auto password = new_password("encrypt", o.password_stdin, stop);
    const auto r = password
                       ? encrypt_archive(archive, *o.output, *password, options, stop)
                       : std::expected<EncryptSummary, Error>{std::unexpected(password.error())};
    if (password) {
        wipe(*password);
    }
    if (options.password) {
        wipe(*options.password);
    }
    if (!r) {
        return report_error(r.error());
    }
    note_unfinished(r->unfinished_bytes);
    std::cout << "encrypted: " << r->plain_bytes << " bytes, written: " << r->archive_bytes
              << " bytes\n";
    note_forgotten_password();
    return std::cout ? 0 : 5;
}

int decrypt(const Operands &o, std::stop_token stop) {
    using namespace seedarc::experimental;
    const auto r =
        with_password(o.password_stdin, stop, [&](const std::optional<std::string> &password) {
            return decrypt_archive(o.positional.front(), *o.output, password, {}, stop);
        });
    if (!r) {
        return report_error(r.error());
    }
    std::cout << "decrypted: " << r->archive_bytes << " bytes\n";
    return std::cout ? 0 : 5;
}

int foreign_list(const fs::path &archive, seedarc::experimental::ForeignNameEncoding encoding,
                 bool password_stdin, std::stop_token stop) {
    seedarc::experimental::ForeignListOptions options;
    options.name_encoding = encoding;
    const auto l =
        with_password(password_stdin, stop, [&](const std::optional<std::string> &password) {
            options.password = password;
            auto r = seedarc::experimental::list_foreign_archive(archive, options, stop);
            if (options.password) {
                seedarc::cli::wipe(*options.password);
            }
            return r;
        });
    if (!l) {
        return report_error(l.error());
    }
    const bool terminal = stdout_is_terminal();
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t bytes = 0;
    std::cout << "type\tsize\tmodified (UTC)\tpath\n";
    for (const auto &e : l->entries) {
        if (!std::cout) {
            return 5;
        }
        if (stop.stop_requested()) {
            return report_error({seedarc::ErrorCode::cancelled, "list cancelled"});
        }
        const bool dir = e.kind == seedarc::experimental::ForeignEntryKind::directory;
        files += e.kind == seedarc::experimental::ForeignEntryKind::file ? 1 : 0;
        directories += dir ? 1 : 0;
        bytes += e.kind == seedarc::experimental::ForeignEntryKind::file ? e.size.value_or(0) : 0;
        std::cout << kind_name(e.kind) << (e.encrypted ? "*" : "") << '\t';
        if (e.size && !dir) {
            std::cout << *e.size;
        } else {
            std::cout << '-';
        }
        std::cout << '\t' << (e.modified ? utc_text(*e.modified) : std::string{"-"}) << '\t'
                  << (terminal ? terminal_text(e.path) : e.path) << (dir ? "/" : "") << '\n';
    }
    std::cout << layers_name(l->layers) << ": " << l->entries.size() << " entries, " << files
              << " files, " << bytes << " bytes, " << directories << " directories"
              << " (* encrypted)\n"
              << legacy_names_note(l->legacy_names, encoding);
    if (l->archive_offset != 0) {
        std::cout << "the archive starts at byte " << l->archive_offset
                  << " (an image or other data comes before it)\n";
    }
    return std::cout ? 0 : 5;
}

int foreign_extract(const Operands &operands, const fs::path &archive,
                    seedarc::experimental::ForeignNameEncoding encoding, std::stop_token stop) {
    auto selected = archive_paths(std::span{operands.positional}.subspan(1));
    if (!selected) {
        return usage_error("a path to extract is not valid Unicode");
    }
    if (operands.jobs_given || operands.memory_budget) {
        return usage_error("--jobs and --memory-budget apply only to SeedArc archives");
    }
    seedarc::experimental::ForeignExtractOptions options;
    options.paths = std::move(*selected);
    options.limits.max_output_bytes = operands.max_output;
    options.recheck_contents = !operands.no_recheck;
    options.name_encoding = encoding;
    const auto r = with_password(operands.password_stdin, stop,
                                 [&](const std::optional<std::string> &password) {
                                     options.password = password;
                                     auto x = seedarc::experimental::extract_foreign_archive(
                                         archive, *operands.output, options, stop);
                                     if (options.password) {
                                         seedarc::cli::wipe(*options.password);
                                     }
                                     return x;
                                 });
    if (!r) {
        return report_error(r.error());
    }
    for (const auto &w : r->warnings) {
        std::cerr << "seedarc: warning: " << terminal_text(w) << '\n';
    }
    constexpr std::size_t shown = 20;
    for (std::size_t i = 0; i < r->skipped.size() && i < shown; ++i) {
        std::cerr << "seedarc: skipped " << kind_name(r->skipped[i].kind) << ": "
                  << terminal_text(r->skipped[i].path) << '\n';
    }
    if (r->skipped.size() > shown) {
        std::cerr << "seedarc: skipped " << r->skipped.size() - shown << " more\n";
    }
    std::cout << "extracted (" << layers_name(r->layers) << "): " << r->files << " files, "
              << r->bytes << " bytes, " << r->directories << " directories, " << r->skipped.size()
              << " skipped\n"
              << legacy_names_note(r->legacy_names, encoding);
    if (r->zone_identifier) {
        std::cout << "mark of the web: the archive's Zone.Identifier given to every file\n";
    }
    return std::cout ? 0 : 5;
}

int run(const std::vector<Argument> &arguments) {
    using namespace seedarc::experimental;
    if (arguments.size() < 2) {
        std::cerr << help;
        return usage_error("a command is required");
    }
    const auto &command = arguments[1];
    if (is(command, "search") || is(command, "benchmark")) {
        return report_error(
            {ErrorCode::not_implemented, "command is not implemented yet: " + printable(command)});
    }
    if (is(command, "--help") || is(command, "-h") || is(command, "help") ||
        is(command, "--version")) {
        if (arguments.size() != 2) {
            return usage_error("unexpected extra arguments");
        }
        if (is(command, "--version")) {
            std::cout << "SeedArc " << seedarc::version() << '\n';
        } else {
            std::cout << help;
        }
        return 0;
    }
    if (is(command, "egg")) {
        const bool json = arguments.size() == 4 && is(arguments[3], "--json");
        if (arguments.size() < 3 || !is(arguments[2], "--list") ||
            (arguments.size() != 3 && !json)) {
            return usage_error("egg takes --list, and with it --json");
        }
        return list_eggs(json);
    }
    const bool is_compress = is(command, "compress");
    const bool is_append = is(command, "append");
    const bool is_snapshot = is(command, "snapshot");
    const bool is_consolidate = is(command, "consolidate");
    const bool is_extract = is(command, "extract");
    const bool is_splice = is(command, "splice");
    const bool is_split = is(command, "split");
    const bool is_remove = is(command, "remove");
    const bool is_erase = is(command, "erase");
    const bool packs = is_compress || is_append || is_snapshot || is_consolidate;
    const bool is_strip = is(command, "strip");
    const bool is_protect = is(command, "protect");
    const bool is_repair = is(command, "repair");
    const bool is_slice = is(command, "slice");
    const bool is_join = is(command, "join");
    const bool is_encrypt = is(command, "encrypt");
    const bool is_decrypt = is(command, "decrypt");
    // The same archive in other files.
    const bool copies = is_slice || is_join || is_encrypt || is_decrypt;
    // Whole generations, nothing recompressed.
    const bool moves = is_splice || is_split || is_strip || is_protect;
    if (!packs && !moves && !copies && !is_repair && !is_remove && !is_erase && !is_extract &&
        !is(command, "verify") && !is(command, "describe") && !is(command, "list") &&
        !is(command, "recover")) {
        return usage_error("unknown command or option: " + printable(command));
    }
    std::string problem;
    const auto operands = parse_operands(arguments, problem);
    if (!operands) {
        return usage_error(std::move(problem));
    }
    const auto count = operands->positional.size();
    if (is_snapshot                                         ? count != 2
        : (is_append || is_splice || is_remove || is_erase) ? count < 2
        : (is_extract || is_compress)                       ? count == 0
                                                            : count != 1) {
        return usage_error(
            is_snapshot   ? std::string{"snapshot requires an archive and a folder"}
            : is_append   ? std::string{"append requires an archive and an input"}
            : is_splice   ? std::string{"splice requires at least two archives"}
            : is_remove   ? std::string{"remove requires an archive and at least one path"}
            : is_erase    ? std::string{"erase requires an archive and at least one path"}
            : is_extract  ? std::string{"extract requires an archive"}
            : is_compress ? std::string{"compress requires an input"}
                          : printable(command) + " requires exactly one input path");
    }
    if (operands->in_place && !is_append) {
        return usage_error("--in-place applies only to append");
    }
    if (operands->in_place && operands->output) {
        return usage_error("give either -o or --in-place, not both");
    }
    if (is_snapshot && operands->output) {
        return usage_error("snapshot updates <archive> in place and does not take -o");
    }
    if (!operands->in_place && !is_snapshot &&
        (packs || moves || copies || is_remove || is_erase || is_extract ||
         (is_repair && !operands->check_only)) != operands->output.has_value()) {
        return usage_error(packs || moves || copies || is_remove || is_erase || is_extract ||
                                   is_repair
                               ? printable(command) + " requires -o <path>" +
                                     (is_repair ? " or, without it, --check" : "")
                               : printable(command) + " does not take -o");
    }
    if (operands->log && !is_remove) {
        return usage_error("--log applies only to remove");
    }
    if (operands->only_log && !is_strip) {
        return usage_error("--only-log applies only to strip");
    }
    if (is_remove && !operands->log && (operands->added_time || operands->added_time_off)) {
        return usage_error("--added-time with remove requires --log");
    }
    if (operands->added_time_off && !is_snapshot && !(is_remove && operands->log)) {
        return usage_error("--added-time off applies only to snapshot and remove --log");
    }
    if ((operands->check_content || operands->trust_times || operands->allow_mass_delete) &&
        !is_snapshot) {
        return usage_error("--check-content, --trust-times and --allow-mass-delete apply only to "
                           "snapshot");
    }
    if (operands->check_content && operands->trust_times) {
        return usage_error("--check-content and --trust-times contradict each other");
    }
    if ((operands->keep_latest || operands->keep_last || operands->drop_history) &&
        !is_consolidate) {
        return usage_error("--keep-latest, --keep-last and --drop-history apply only to "
                           "consolidate");
    }
    if (operands->keep_latest && operands->keep_last) {
        return usage_error("give either --keep-latest or --keep-last, not both");
    }
    if (operands->recovery && !packs && !moves && !is_remove && !is_erase) {
        return usage_error("--recovery applies only to compress, append, snapshot, consolidate, "
                           "splice, split, protect, remove and erase");
    }
    if (is_strip && operands->recovery) {
        return usage_error("strip leaves only the content; it takes no --recovery");
    }
    if (is_split != operands->generations.has_value()) {
        return usage_error(is_split ? std::string{"split requires --generations"}
                                    : std::string{"--generations applies only to split"});
    }
    // What reads an archive and writes one: encrypted when the old one is.
    const bool rewrites =
        is_append || is_snapshot || is_consolidate || moves || is_remove || is_erase;
    if (operands->pad && !is_encrypt && !rewrites && !(is_compress && operands->encrypt)) {
        return usage_error("--pad applies only to encrypt, to compress --encrypt, and to append, "
                           "snapshot, consolidate, splice, split, strip, protect, remove and "
                           "erase");
    }
    if (is_slice && !operands->volume_size) {
        return usage_error("slice requires --volume-size");
    }
    if (!packs && !moves && !is_remove && !is_erase && !is_slice && operands->volume_size) {
        return usage_error("--volume-size applies only to compress, append, snapshot, consolidate, "
                           "splice, split, strip, protect, remove, erase and slice");
    }
    if (operands->in_place && operands->volume_size) {
        return usage_error("append --in-place keeps the archive's volume size");
    }
    if (!is_compress && operands->format) {
        return usage_error("--format applies only to compress");
    }
    if (!is_append && operands->into) {
        return usage_error("--into applies only to append");
    }
    if (is_repair && operands->json) {
        return usage_error("repair prints no --json");
    }
    if (is(command, "describe") && operands->check_only) {
        return usage_error("--check does not apply to describe");
    }
    if (!moves && !is_remove && !is_erase && !is_repair &&
        (operands->check_only || (operands->json && !is(command, "describe")))) {
        return usage_error("--check and --json apply only to splice, split, strip, protect, "
                           "remove and erase, and --check to repair");
    }
    const bool decodes =
        is_extract || is(command, "verify") || moves || is_remove || is_erase || is_repair;
    if (!packs && (operands->tier || operands->recipe || operands->max_files ||
                   operands->constraints.any() || operands->exact_times)) {
        return usage_error("--tier, --recipe, --max-files, --exact-times and the constraints "
                           "apply only to compress, append and consolidate");
    }
    if (!packs && (operands->front_tables || operands->small_blocks || operands->note ||
                   (operands->added_time && !is_remove))) {
        return usage_error("--block, --front-tables, --note and --added-time apply only to "
                           "compress, append and consolidate (and --added-time to remove --log)");
    }
    if (!is_compress && !is_snapshot && operands->allow_empty) {
        return usage_error("--allow-empty applies only to compress and snapshot");
    }
    if (!packs && !decodes && (operands->jobs_given || operands->memory_budget)) {
        return usage_error("--jobs and --memory-budget apply to compress, append, consolidate, "
                           "splice, split, strip, protect, remove, repair, extract and verify");
    }
    // DES-003: threads to decode (and for extract, to write and check) with. Not given or auto:
    // the processor's threads, at most 8 (P5, 2026-12-12: the smallest count within 10% of the
    // fastest on every measured tree and tier was 4, India's auto).
    // Checked before any work: packing would otherwise refuse it only after reading the whole
    // tree, or after consolidate has decoded every generation (REV-002 3.2 item 7).
    if (operands->jobs && (*operands->jobs < 1 || *operands->jobs > 16)) {
        return usage_error("--jobs must be 1 to 16, or auto");
    }
    const std::size_t threads =
        operands->jobs
            ? *operands->jobs
            : std::min<std::size_t>(std::max(1U, std::thread::hardware_concurrency()), 8);
    if (!is_extract && operands->max_output) {
        return usage_error("--max-output applies only to extract");
    }
    if (operands->salvage && !is_extract) {
        return usage_error("--salvage applies only to extract");
    }
    if (operands->salvage && count != 1) {
        return usage_error("--salvage takes everything it finds; it cannot be given paths");
    }
    if (!is_extract && operands->no_recheck) {
        return usage_error("--no-recheck applies only to extract");
    }
    if (!is_extract && !is(command, "list") && operands->name_encoding) {
        return usage_error("--name-encoding applies only to list and extract");
    }
    if (!is_extract && !is(command, "list") && operands->at) {
        return usage_error("--at applies only to list and extract");
    }
    const bool reads =
        is_extract || is(command, "list") || is(command, "describe") || is(command, "verify");
    if (!reads && !is_compress && !is_encrypt && !is_decrypt && !rewrites && !is_repair &&
        operands->password_stdin) {
        return usage_error("--password-stdin does not apply to " + printable(command));
    }
    if (!is_compress && !is_snapshot && (operands->encrypt || operands->encrypt_names)) {
        return usage_error("--encrypt and --encrypt-names apply only to compress (and --encrypt "
                           "to snapshot)");
    }
    if (is_snapshot && operands->encrypt_names) {
        return usage_error("--encrypt-names applies only to 7z");
    }
    if (is_compress && operands->encrypt_names && !operands->encrypt) {
        return usage_error("--encrypt-names needs --encrypt");
    }
    if (is_compress && operands->password_stdin && !operands->encrypt) {
        return usage_error("--password-stdin with compress needs --encrypt");
    }
    if (is_consolidate && operands->exact_times) {
        return usage_error("consolidate keeps the times the archive records; --exact-times "
                           "applies to compress and append");
    }
    const auto &input = operands->positional.front();
    if (is(command, "recover")) {
        return recover(input);
    }
    // An archive of another program is recognised by its first bytes; a SeedArc archive is none
    // of those formats. A recognised but unreadable file reports its own error here.
    std::optional<ForeignLayers> foreign;
    if (is(command, "list") || (is_extract && !operands->salvage)) {
        auto d = detect_foreign_archive(input);
        if (!d) {
            return report_error(d.error());
        }
        foreign = *d;
    }
    if (foreign && operands->at) {
        return usage_error("--at applies only to SeedArc history archives");
    }
    // An error here is the command's own to report.
    const bool encrypted = reads && !foreign && is_encrypted_archive(input).value_or(false);
    // What a damaged archive was is found out while salvaging it.
    if (operands->password_stdin && reads && !foreign && !encrypted && !operands->salvage) {
        return usage_error("--password-stdin: not an encrypted SeedArc archive");
    }
    auto name_encoding = ForeignNameEncoding::automatic;
    if (operands->name_encoding) {
        const auto name = ascii(*operands->name_encoding);
        const auto parsed = name ? parse_foreign_name_encoding(*name) : std::nullopt;
        if (!parsed) {
            return usage_error("--name-encoding takes auto, utf-8, gbk, big5, shift_jis, euc-kr or "
                               "cp437");
        }
        if (!foreign) {
            return usage_error("--name-encoding applies only to archives of other programs");
        }
        name_encoding = *parsed;
    }
    const auto show = [&](std::stop_token until) {
        return is(command, "list") ? list(input, operands->at, operands->password_stdin, until)
                                   : describe(input, operands->password_stdin, until);
    };
    const bool shows = !foreign && (is(command, "list") || is(command, "describe"));
    if (shows && !encrypted) {
        return show({}); // short, and Ctrl+C may simply end it
    }
#ifdef _WIN32
    const CancelOnConsoleEvent cancel_on_console_event;
#else
    const CancelOnSignal cancel_on_signal;
#endif
    const auto stop = cancellation().get_token();
    // Cancelled like the others: ended in the middle of the password prompt, they would leave the
    // terminal without its echo.
    if (shows) {
        return show(stop);
    }
    if (is(command, "list")) {
        return foreign_list(input, name_encoding, operands->password_stdin, stop);
    }
    if (is_compress) {
        return compress(*operands, stop);
    }
    if (is_append) {
        return append(*operands, stop);
    }
    if (is_snapshot) {
        return snapshot(*operands, stop);
    }
    if (is_consolidate) {
        return consolidate(*operands, stop);
    }
    if (is_encrypt) {
        return encrypt(*operands, stop);
    }
    if (is_decrypt) {
        return decrypt(*operands, stop);
    }
    if (copies) {
        return slice_or_join(*operands, is_slice, stop);
    }
    if (is_repair) {
        return repair(*operands, threads, stop);
    }
    if (is_protect) {
        return protect(*operands, threads, stop);
    }
    if (is_strip) {
        return strip(*operands, threads, stop);
    }
    if (moves) {
        return splice_or_split(*operands, is_splice, threads, stop);
    }
    if (is_remove) {
        return remove_cmd(*operands, stop);
    }
    if (is_erase) {
        return erase_cmd(*operands, stop);
    }
    if (is_extract && foreign) {
        return foreign_extract(*operands, input, name_encoding, stop);
    }
    if (is_extract) {
        const auto chosen = archive_paths(std::span{operands->positional}.subspan(1));
        if (!chosen) {
            return usage_error("a path to extract is not valid Unicode");
        }
        const auto &selected = *chosen;
        seedarc::experimental::ExtractOptions options;
        options.max_output_bytes = operands->max_output;
        options.at_generation = operands->at;
        options.decode_jobs = threads;
        options.write_jobs = threads;
        options.memory_budget = operands->memory_budget;
        options.recheck_contents = !operands->no_recheck;
        // The user's choice (expansion-limits.md): warn about a suspicious expansion, then go on;
        // only --max-output refuses.
        options.on_plan = [](std::uint64_t output, std::uint64_t archive_bytes) {
            if (seedarc::experimental::expansion_is_suspicious(output, archive_bytes)) {
                std::cerr << "seedarc: warning: extracting writes " << output << " bytes from a "
                          << archive_bytes << "-byte archive (more than "
                          << seedarc::experimental::expansion_warn_ratio
                          << " times its size); use --max-output to set a limit\n";
            }
        };
        if (operands->salvage) {
            return report_salvaged(with_password(operands->password_stdin, stop,
                                                 [&](const auto &password) {
                                                     options.password = password;
                                                     auto done = salvage_archive(
                                                         input, *operands->output, options, stop);
                                                     if (options.password) {
                                                         seedarc::cli::wipe(*options.password);
                                                     }
                                                     return done;
                                                 }),
                                   operands->password_stdin);
        }
        const auto r = with_password(operands->password_stdin, stop, [&](const auto &password) {
            options.password = password;
            auto done = extract_archive(input, *operands->output, selected, options, stop);
            if (options.password) {
                seedarc::cli::wipe(*options.password);
            }
            return done;
        });
        if (!r) {
            return report_unreadable(input, r.error());
        }
        note_unfinished(r->unfinished_bytes);
        std::cout << "extracted: " << r->files << " files, " << r->bytes << " bytes, "
                  << r->directories << " directories, " << r->frames << " frames\n";
        return std::cout ? 0 : 5;
    }
    seedarc::experimental::VerifyOptions verify;
    verify.jobs = threads;
    verify.memory_budget = operands->memory_budget;
    const auto r = with_password(operands->password_stdin, stop, [&](const auto &password) {
        verify.password = password;
        auto done = verify_archive(input, verify, stop);
        if (verify.password) {
            seedarc::cli::wipe(*verify.password);
        }
        return done;
    });
    if (!r) {
        return report_unreadable(input, r.error());
    }
    note_unfinished(r->unfinished_bytes);
    std::cout << "verified: " << r->files << " files, " << r->bytes << " bytes, " << r->frames
              << " frames";
    if (r->volumes != 0) {
        std::cout << ", " << r->volumes << " volumes";
    }
    if (r->recovery_bytes != 0) {
        std::cout << ", " << r->recovery_bytes << " bytes of recovery data";
    }
    std::cout << '\n';
    return std::cout ? 0 : 5;
}

} // namespace

int main(int argc, char *argv[]) {
    // Only iostreams write the output, so they need not stay in step with C stdio (review
    // 2026-12-14 R24: a listing of millions of lines).
    std::ios::sync_with_stdio(false);
#ifdef _WIN32
    const Utf8Console console;
#endif
    // REV-002 4.1 item 6: output that fails only when the buffer is flushed at exit, and an
    // exception that escapes a command, end with exit code 5 and a message, not success or a
    // crash. Reading the arguments is inside too (R23: it allocates).
    try {
        std::vector<Argument> arguments;
#ifdef _WIN32
        (void)argc;
        (void)argv;
        int count = 0;
        const std::unique_ptr<wchar_t *, decltype(&LocalFree)> wide{
            CommandLineToArgvW(GetCommandLineW(), &count), &LocalFree};
        if (wide == nullptr) {
            return report_error({ErrorCode::io_error, "cannot read the command line"});
        }
        arguments.assign(wide.get(), wide.get() + count);
#else
        arguments.assign(argv, argv + argc);
#endif
        const int code = run(arguments);
        // Whatever the command returned, output that could not be written is reported (review
        // 2026-12-14 R22: a command that already returned 5 for it, or a failed check whose
        // JSON was lost, used to end without a word).
        if (!std::cout.flush()) {
            const auto written = report_error({ErrorCode::io_error, "cannot write the output"});
            return code == 0 ? written : code;
        }
        return code;
    } catch (const std::bad_alloc &) {
        return report_error({ErrorCode::resource_limit, "out of memory"});
    } catch (const std::exception &e) {
        return report_error({ErrorCode::io_error, std::string{"unexpected failure: "} + e.what()});
    }
}
