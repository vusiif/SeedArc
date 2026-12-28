# SPDX-License-Identifier: GPL-3.0-or-later
# Each target is built twice: as a corpus replay test (ordinary builds, BUILD_TESTING) and, with
# SEEDARC_BUILD_FUZZERS, as a libFuzzer executable (MSVC /fsanitize=fuzzer, or Clang
# -fsanitize=fuzzer on Linux; see docs/testing.md and docs/linux-l1-validation.md).
# path: archive path rules (ADR-0005). solid: the solid recipe archive reader (port plan P3);
# corpus/solid holds the research tool's rev 5 samples (research/tools/fuzz-corpus/append4; since
# format version 1 the reader refuses them at the header, so they only cover that refusal) and
# four small version-1 archives written by seedarc compress (P6): dedup over two groups, an SDK
# LZMA2 frame, empty directories with fixed modification times, and split files with an alias;
# and one of three generations written by compress and two appends, the last with its own recipe
# (P7, core-v1-generations.sarc). The five core-v1 samples were rebuilt by the frozen writer
# (ADR-0017: header flags 0; same trees, recipes and generations, the bytes between header and
# trailer unchanged); pre-freeze-experimental.sarc is the old core-v1-generations.sarc, flag 1,
# which the reader must refuse at the header. The files named by a 40-digit SHA-1 are inputs that
# libFuzzer kept for new coverage in the freeze check on hk1 (2026-12-10, solid 7200 s and path
# 600 s, then -merge=1; research/experiments/20261210-v1-freeze-check-main-001): 42 solid and 779
# path inputs not already here.
# core-v1-x86-filter.sarc (ADR-0019, 2026-12-13): seed mapping revision 5, a zstd-1 frame of
# x86 images the filter changed (PE x64 with an alias, ELF i386, a 4097-byte PE), so the reader's
# inverse filter is reached; tests/golden/v1-bad adds GEN records of revisions 3, 5 and 6.
# tests/golden/v1/spliced.sarc (ADR-0020, 2026-12-13): four generations of revisions 4, 4, 5 and
# 4 joined by seedarc splice, read from the golden directory (its copy corpus/solid/
# core-v1-spliced.sarc, byte for byte the same, was removed 2026-12-18, SLIM-002). The solid
# target also splits every accepted
# archive in memory (generations chosen by the input's bytes) and requires the reader to accept
# the result with exactly the index planned.
# core-v1-store.sarc (ADR-0022, 2026-12-16): seed mapping revision 6, a zstd-1/x86/store archive
# holding a compressed text frame and a store_group (0xff) frame with a PNG and its dedup alias,
# an empty file and an empty directory.
# core-v2-block-file.sarc (ADR-0032, 2026-12-25): seed mapping revision 7, --block file.
# core-v2-change-log.sarc (ADR-0037, 2026-12-27): two-generation v2 archive with item type 4
# change log (removed_files_from_here on gen 0, directory removal entry on gen 1).
# core-v2-volumes*.bin (ADR-0031, 2026-12-25): volumes one after another, as the target reads them:
# three additions in three volumes; the same without the second; the first of two, which cuts its
# frame.
# frame: the Zstandard and LZMA2 frame decoders by themselves, full and partial (REV-002 3.3
# item 9); corpus/frame holds small frames written by make_frame_seeds.py, among them Zstandard
# frames of several blocks and LZMA2 streams of several chunks (review 2026-12-14 R29), and the
# partial decoder is cut at four points of every frame that decodes whole.
# x86 (review 2026-12-14 R29): the per-file x86 filter of seed mapping revision 5 (ADR-0019) by
# itself: the head classifier on any bytes, and decode(encode(file)) == file with the head kept;
# corpus/x86 holds synthetic heads and bodies written by make_x86_seeds.py (no real binaries).
# recipe (review 2026-12-14 R29): recipe texts and the seed mapping (solid/recipe.hpp): canonical
# text and Seed round trips, value mod recipe_count, record revisions; corpus/recipe holds the
# tier recipes' texts and Seeds and the edges of the numbering, written by make_recipe_seeds.py.
# foreign (ADR-0023, ADR-0024, FMT-001): archives of other programs through the 7-Zip subset and,
# for RAR 5, unrarun, from a scratch
# file: detect, list, extract with small limits; corpus/foreign holds an empty zip and an empty tar,
# zip-aes-ntfs-time-1601.zip (found by the fuzzer on 2026-12-19: a 1601 NTFS time overflowed the
# FILETIME conversion), 7z-empty-digest-list.7z (found on 2026-12-27: a list of no digests, patch
# 0009 of third_party/7zip), 7z-header-size.7z (found on 2026-12-28: a header declared as 9 PB, patch
# 0010),
# and the fixtures of tests/foreign (make_fixtures.py, 7-Zip, WinRAR) are its seeds too.
# encrypted (ADR-0034, 2026-12-25): encrypted archives, volumes of them, and plain archives that the
# target seals itself, damages as the input says, repairs and salvages; its password is "fuzz", and
# inputs asking for more than the least Argon2id cost are skipped. corpus/encrypted was written by
# "seedarc_solid_tests <dir> encryption_seeds".
# jpeg (ADR-0038, 2026-12-28): photo streams and JPEG files, limits of 64 and 128 MiB; corpus/jpeg
# was written by "seedarc_jpeg_tests tests/jpeg/fixtures fuzz/corpus/jpeg". core-v2-photos.sarc in
# corpus/solid: seed mapping revision 9, recompressed and stored photos.
set(SEEDARC_FUZZ_TARGETS path solid frame jpeg x86 recipe foreign encrypted)

if(BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS)
    foreach(target IN LISTS SEEDARC_FUZZ_TARGETS)
        add_executable(seedarc_fuzz_replay_${target} ${target}_fuzz.cpp replay_main.cpp)
        target_link_libraries(seedarc_fuzz_replay_${target} PRIVATE SeedArc::core)
        target_include_directories(seedarc_fuzz_replay_${target} PRIVATE "${PROJECT_SOURCE_DIR}/core")
        seedarc_target_defaults(seedarc_fuzz_replay_${target})
        set(extra_seeds)
        if(target STREQUAL "solid")
            # The bad-archive samples of version 1 (ADR-0017) and the spliced golden sample are
            # seeds of this target too.
            set(extra_seeds "${PROJECT_SOURCE_DIR}/tests/golden/v1-bad"
                "${PROJECT_SOURCE_DIR}/tests/golden/v1/spliced.sarc")
        elseif(target STREQUAL "foreign")
            set(extra_seeds "${PROJECT_SOURCE_DIR}/tests/foreign/fixtures")
        endif()
        add_test(NAME fuzz.replay.${target}
            COMMAND seedarc_fuzz_replay_${target} "${CMAKE_CURRENT_SOURCE_DIR}/corpus/${target}" ${extra_seeds})
        # A hang guard, not a speed check: under ASan + UBSan the solid replay (which decodes every
        # input with one and two threads since the 2026-12-14 review) took 22.7 s alone and passed
        # 30 s when the machine was busy, so the limit leaves room for sanitizer builds.
        set_tests_properties(fuzz.replay.${target} PROPERTIES TIMEOUT 120)
    endforeach()
endif()

if(SEEDARC_BUILD_FUZZERS AND NOT MSVC)
    # Linux L1: Clang libFuzzer + ASan + UBSan (clang-linux-fuzz preset). The library gets
    # coverage instrumentation without the libFuzzer main; only the fuzz targets link the
    # runtime, so as with MSVC the build preset builds just these targets.
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR WIN32)
        message(FATAL_ERROR "SEEDARC_BUILD_FUZZERS needs MSVC, or Clang on Linux")
    endif()
    set(seedarc_fuzz_sanitizers -fsanitize=address,undefined -fno-sanitize-recover=undefined
        -fno-omit-frame-pointer)
    # The LZMA SDK's C sources are linked into libseedarc and get the same instrumentation
    # (REV-002 3.3 item 8).
    foreach(library IN ITEMS libseedarc seedarc_7zip_c seedarc_7zip unrarun seedarc_brotli seedarc_brunsli)
        target_compile_options(${library} PRIVATE -fsanitize=fuzzer-no-link ${seedarc_fuzz_sanitizers})
    endforeach()
    foreach(target IN LISTS SEEDARC_FUZZ_TARGETS)
        add_executable(seedarc_fuzz_${target} ${target}_fuzz.cpp)
        target_link_libraries(seedarc_fuzz_${target} PRIVATE SeedArc::core)
        target_include_directories(seedarc_fuzz_${target} PRIVATE "${PROJECT_SOURCE_DIR}/core")
        seedarc_target_defaults(seedarc_fuzz_${target})
        target_compile_options(seedarc_fuzz_${target} PRIVATE -fsanitize=fuzzer
            ${seedarc_fuzz_sanitizers})
        target_link_options(seedarc_fuzz_${target} PRIVATE -fsanitize=fuzzer
            ${seedarc_fuzz_sanitizers})
    endforeach()
elseif(SEEDARC_BUILD_FUZZERS)
    # Instrument the library under test for coverage feedback and ASan. Only the fuzz targets
    # link the libFuzzer runtime, so a fuzz build tree must build just these targets
    # (the msvc-fuzz build preset does).
    foreach(library IN ITEMS libseedarc seedarc_7zip_c seedarc_7zip unrarun seedarc_brotli seedarc_brunsli)
        target_compile_options(${library} PRIVATE /fsanitize=address
            /fsanitize-coverage=inline-8bit-counters /fsanitize-coverage=edge
            /fsanitize-coverage=trace-cmp /fsanitize-coverage=trace-div)
    endforeach()
    foreach(target IN LISTS SEEDARC_FUZZ_TARGETS)
        add_executable(seedarc_fuzz_${target} ${target}_fuzz.cpp)
        target_link_libraries(seedarc_fuzz_${target} PRIVATE SeedArc::core)
        target_include_directories(seedarc_fuzz_${target} PRIVATE "${PROJECT_SOURCE_DIR}/core")
        seedarc_target_defaults(seedarc_fuzz_${target})
        target_compile_options(seedarc_fuzz_${target} PRIVATE /fsanitize=address /fsanitize=fuzzer)
        target_link_options(seedarc_fuzz_${target} PRIVATE /INCREMENTAL:NO)
    endforeach()
endif()
