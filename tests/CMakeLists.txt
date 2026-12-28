# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(seedarc_core_tests core_tests.cpp)
target_link_libraries(seedarc_core_tests PRIVATE SeedArc::core)
seedarc_target_defaults(seedarc_core_tests)
add_test(NAME core.boundaries COMMAND seedarc_core_tests)
set_tests_properties(core.boundaries PROPERTIES TIMEOUT 10)

# DEV-013 research zstd dictionary adapter (portable, in-memory).
add_executable(seedarc_codec_dictionary_tests codec_dictionary_tests.cpp)
target_link_libraries(seedarc_codec_dictionary_tests PRIVATE seedarc_codec_dictionary)
seedarc_target_defaults(seedarc_codec_dictionary_tests)
add_test(NAME codec.dictionary_research COMMAND seedarc_codec_dictionary_tests)
set_tests_properties(codec.dictionary_research PROPERTIES TIMEOUT 60)

# ADR-0005: the path profile's Unicode tables against the pinned UCD conformance data.
set(SEEDARC_UCD_DIR "${PROJECT_SOURCE_DIR}/third_party/unicode-ucd/17.0.0")
add_executable(seedarc_unicode_tests unicode_tests.cpp)
target_link_libraries(seedarc_unicode_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_unicode_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_unicode_tests)
add_test(NAME unicode.conformance COMMAND seedarc_unicode_tests
    "${SEEDARC_UCD_DIR}/NormalizationTest.txt")
set_tests_properties(unicode.conformance PROPERTIES TIMEOUT 120)
# The KindProbe matcher against every vector of the pinned seedarc-r2 bundle (third_party/kindprobe).
set(SEEDARC_KINDPROBE_DIR "${PROJECT_SOURCE_DIR}/third_party/kindprobe/seedarc")
add_executable(seedarc_kind_probe_tests kind_probe_tests.cpp)
target_link_libraries(seedarc_kind_probe_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_kind_probe_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_kind_probe_tests)
add_test(NAME kind.vectors COMMAND seedarc_kind_probe_tests
    "${SEEDARC_KINDPROBE_DIR}/rules.json" "${SEEDARC_KINDPROBE_DIR}/vectors.jsonl")
set_tests_properties(kind.vectors PROPERTIES TIMEOUT 120)
# The committed tables must be what the generator makes from the pinned data (needs Python 3).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME unicode.tables_current COMMAND "${Python3_EXECUTABLE}" -I
        "${PROJECT_SOURCE_DIR}/core/filesystem/unicode_tables_gen.py" "${SEEDARC_UCD_DIR}"
        "${PROJECT_SOURCE_DIR}/core/filesystem/unicode_tables.inc" --check)
    set_tests_properties(unicode.tables_current PROPERTIES TIMEOUT 60)
    # FMT-001: the legacy code pages of zip names (third_party/unicode-codepages).
    add_test(NAME unicode.codepages_current COMMAND "${Python3_EXECUTABLE}" -I
        "${PROJECT_SOURCE_DIR}/third_party/unicode-codepages/generate.py" --check)
    set_tests_properties(unicode.codepages_current PROPERTIES TIMEOUT 60)
else()
    # Listed as "Not Run" rather than silently omitted.
    add_test(NAME unicode.tables_current COMMAND "${CMAKE_COMMAND}" -E echo "skipped: no Python 3")
    set_tests_properties(unicode.tables_current PROPERTIES DISABLED TRUE)
    add_test(NAME unicode.codepages_current COMMAND "${CMAKE_COMMAND}" -E echo "skipped: no Python 3")
    set_tests_properties(unicode.codepages_current PROPERTIES DISABLED TRUE)
endif()

foreach(suite IN ITEMS crc32c path)
    add_executable(seedarc_${suite}_tests ${suite}_tests.cpp)
    target_link_libraries(seedarc_${suite}_tests PRIVATE SeedArc::core)
    seedarc_target_defaults(seedarc_${suite}_tests)
    add_test(NAME ${suite}.boundaries COMMAND seedarc_${suite}_tests)
    set_tests_properties(${suite}.boundaries PROPERTIES TIMEOUT 10)
endforeach()
# The 150 001-entry manifest case (REV-002 P0) takes 0.8 s in Release but 12.7 s in an MSVC Debug
# ASan build: a hard limit with room for unoptimized sanitizer builds.
set_tests_properties(path.boundaries PROPERTIES TIMEOUT 120)

# ADR-0023 (FMT-001): archives of other programs, from the fixtures of tests/foreign.
add_executable(seedarc_foreign_tests foreign_archive_tests.cpp)
target_link_libraries(seedarc_foreign_tests PRIVATE SeedArc::core)
seedarc_target_defaults(seedarc_foreign_tests)
add_test(NAME foreign.archives COMMAND seedarc_foreign_tests "${CMAKE_CURRENT_SOURCE_DIR}/foreign/fixtures"
    "${CMAKE_CURRENT_BINARY_DIR}/foreign-work-$<CONFIG>")
set_tests_properties(foreign.archives PROPERTIES TIMEOUT 120)

# The codec boundary (internal header): block encode / decode, limits and errors; in memory only.
add_executable(seedarc_codec_tests codec_tests.cpp)
target_link_libraries(seedarc_codec_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_codec_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_codec_tests)
add_test(NAME codec.boundary COMMAND seedarc_codec_tests)
set_tests_properties(codec.boundary PROPERTIES TIMEOUT 60)

# The photo codec (ADR-0038), and the pinned Brunsli with its patches by itself.
add_executable(seedarc_jpeg_tests jpeg_tests.cpp)
target_link_libraries(seedarc_jpeg_tests PRIVATE SeedArc::core seedarc_brunsli)
target_include_directories(seedarc_jpeg_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_jpeg_tests)
add_test(NAME codec.jpeg COMMAND seedarc_jpeg_tests "${CMAKE_CURRENT_SOURCE_DIR}/jpeg/fixtures")
set_tests_properties(codec.jpeg PROPERTIES TIMEOUT 1800)

# Solid recipe archives (port plan P2): recipes, tiers, grouping, and pack / describe / verify
# with refusals and damage on real directories (Windows and Linux; elsewhere the in-memory part).
# One program from four sources (REF-002): in-memory tests and main, archive / dedup / deep, split
# and generations, and the shared helpers header.
add_executable(seedarc_solid_tests solid_tests.cpp solid_archive_tests.cpp solid_format_tests.cpp solid_filter_tests.cpp
                                   solid_store_tests.cpp solid_splice_tests.cpp solid_remove_tests.cpp solid_format_2_tests.cpp
                                   solid_append_in_place_tests.cpp solid_salvage_tests.cpp solid_volume_tests.cpp solid_recovery_tests.cpp solid_encryption_tests.cpp solid_encryption_write_tests.cpp solid_encryption_outer_tests.cpp
                                   solid_move_2_tests.cpp solid_name_taken_tests.cpp solid_photo_tests.cpp
                                   solid_test_support.hpp)
target_link_libraries(seedarc_solid_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_solid_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_solid_tests)
target_compile_definitions(seedarc_solid_tests PRIVATE
    SEEDARC_JPEG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/jpeg/fixtures")
add_test(NAME solid.archive COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-work-$<CONFIG>")
# Hard limit. Release takes 2-4 s, but the split group (P6) packs files above the 16 MiB minimum
# frame limit several times; unoptimized ASan + UBSan builds on a 3 vCPU server needed more than
# 120 s (TSan 59 s), so the limit leaves room for that rather than marking a slow run as failed.
# DES-003 added runs on 1 to 8 threads: Debug ASan + UBSan then took 571 s on 3 cores of a laptop
# (2026-12-12) and was cut at 900 s on the 3 vCPU server, so the hard limit is 3 x 900 s.
set_tests_properties(solid.archive PROPERTIES TIMEOUT 2700)
# 101 000 empty files packed and verified: past the old 100 000-entry ceiling (REV-002 P0).
add_test(NAME solid.many_files
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-many-$<CONFIG>" many)
set_tests_properties(solid.many_files PROPERTIES TIMEOUT 1800)
# Photo frames (ADR-0038).
add_test(NAME solid.photos
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-photos-$<CONFIG>" photos)
set_tests_properties(solid.photos PROPERTIES TIMEOUT 1800)
# Appending to an archive in place (ADR-0030 section 6), a test of its own so it runs beside the
# others.
add_test(NAME solid.append_in_place
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-in-place-$<CONFIG>" in_place)
set_tests_properties(solid.append_in_place PROPERTIES TIMEOUT 1800)
# Reading damaged archives (ADR-0030 section 7).
add_test(NAME solid.salvage
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-salvage-$<CONFIG>" salvage)
set_tests_properties(solid.salvage PROPERTIES TIMEOUT 1800)
# Archives in volumes (ADR-0031).
add_test(NAME solid.volumes
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-volumes-$<CONFIG>" volumes)
set_tests_properties(solid.volumes PROPERTIES TIMEOUT 1800)
# Recovery data and repairing (ADR-0033).
add_test(NAME solid.recovery
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-recovery-$<CONFIG>" recovery)
set_tests_properties(solid.recovery PROPERTIES TIMEOUT 1800)
# Encrypted archives (ADR-0034), and a second reader of them with other cryptography, which skips
# itself (77) where Python finds no OpenSSL with Argon2id.
add_test(NAME solid.encryption
         COMMAND seedarc_solid_tests "${CMAKE_CURRENT_BINARY_DIR}/solid-encryption-$<CONFIG>" encryption)
set_tests_properties(solid.encryption PROPERTIES TIMEOUT 1800)

# History archives (ADR-0035): read path, state machine, bounded-memory path check, guards.
add_executable(seedarc_history_read_tests solid_history_read_tests.cpp)
target_link_libraries(seedarc_history_read_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_history_read_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_history_read_tests)
if(WIN32)
    target_link_libraries(seedarc_history_read_tests PRIVATE psapi)
endif()
add_test(NAME solid.history.read
         COMMAND seedarc_history_read_tests "${CMAKE_CURRENT_BINARY_DIR}/history-read-work-$<CONFIG>")
set_tests_properties(solid.history.read PROPERTIES TIMEOUT 300)

add_executable(seedarc_history_snapshot_tests solid_history_snapshot_tests.cpp)
target_link_libraries(seedarc_history_snapshot_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_history_snapshot_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_history_snapshot_tests)
add_test(NAME solid.history.snapshot
         COMMAND seedarc_history_snapshot_tests "${CMAKE_CURRENT_BINARY_DIR}/history-snap-work-$<CONFIG>")
set_tests_properties(solid.history.snapshot PROPERTIES TIMEOUT 600)

add_executable(seedarc_history_manage_tests solid_history_manage_tests.cpp)
target_link_libraries(seedarc_history_manage_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_history_manage_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_history_manage_tests)
if(WIN32)
    target_link_libraries(seedarc_history_manage_tests PRIVATE psapi)
endif()
add_test(NAME solid.history.manage
         COMMAND seedarc_history_manage_tests "${CMAKE_CURRENT_BINARY_DIR}/history-manage-work-$<CONFIG>")
set_tests_properties(solid.history.manage PROPERTIES TIMEOUT 600)

add_executable(seedarc_history_salvage_tests solid_history_salvage_tests.cpp)
target_link_libraries(seedarc_history_salvage_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_history_salvage_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_history_salvage_tests)
add_test(NAME solid.history.salvage
         COMMAND seedarc_history_salvage_tests "${CMAKE_CURRENT_BINARY_DIR}/history-salvage-work-$<CONFIG>")
set_tests_properties(solid.history.salvage PROPERTIES TIMEOUT 600)

# Change log for plain format version 2 archives (ADR-0037).
add_executable(seedarc_change_log_tests solid_change_log_tests.cpp)
target_link_libraries(seedarc_change_log_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_change_log_tests PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_change_log_tests)
add_test(NAME solid.change_log
         COMMAND seedarc_change_log_tests "${CMAKE_CURRENT_BINARY_DIR}/change-log-work-$<CONFIG>")
set_tests_properties(solid.change_log PROPERTIES TIMEOUT 600)
if(Python3_Interpreter_FOUND)
    add_test(NAME encryption.second_reader COMMAND "${Python3_EXECUTABLE}" -I -B
        "${CMAKE_CURRENT_SOURCE_DIR}/encryption/read_encrypted.py" check "$<TARGET_FILE:seedarc_cli>"
        "${CMAKE_CURRENT_BINARY_DIR}/encryption-work-$<CONFIG>")
    set_tests_properties(encryption.second_reader PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
else()
    add_test(NAME encryption.second_reader COMMAND "${CMAKE_COMMAND}" -E echo "skipped: no Python 3")
    set_tests_properties(encryption.second_reader PROPERTIES DISABLED TRUE)
endif()

if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # File system tests: Windows (NT safe output) and Linux (ADR-0004) run the same test names.
    # The primitives are platform specific; Linux has its own counterpart of the Windows test.
    if(WIN32)
        add_executable(seedarc_safe_output_tests safe_output_tests.cpp)
    else()
        add_executable(seedarc_safe_output_tests safe_output_posix_tests.cpp)
    endif()
    target_link_libraries(seedarc_safe_output_tests PRIVATE SeedArc::core)
    # Internal test seam (fault injection, volume-root predicate); not a public header.
    target_include_directories(seedarc_safe_output_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/filesystem")
    seedarc_target_defaults(seedarc_safe_output_tests)
    add_test(NAME filesystem.safe_output COMMAND seedarc_safe_output_tests "${PROJECT_SOURCE_DIR}/.sandbox-test")
    set_tests_properties(filesystem.safe_output PROPERTIES TIMEOUT 30)
else()
    # Other platforms: safe output returns unsupported_feature; listed as DISABLED ("Not Run"),
    # not silently omitted.
    foreach(name IN ITEMS filesystem.safe_output)
        add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}" -E echo "skipped: no file system backend")
        set_tests_properties(${name} PROPERTIES DISABLED TRUE LABELS "no-filesystem-backend")
    endforeach()
endif()

# The CLI on the solid recipe format (docs/core-port-plan.md P3): usage, round trips through every
# tier, refusals; posix_refusals (links, shared output directories) on Linux only.
set(cli_cases help short_help help_command version missing unknown extra search benchmark usage
    missing_archive round_trip format_2 change_log encryption tiers old_tiers generations splice remove constraints times_frames
    foreign)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND cli_cases posix_refusals)
endif()
foreach(case IN LISTS cli_cases)
    add_test(NAME cli.${case}
        COMMAND "${CMAKE_COMMAND}"
            "-DSEEDARC_CLI=$<TARGET_FILE:seedarc_cli>"
            "-DSEEDARC_VERSION=${PROJECT_VERSION}"
            "-DCASE=${case}"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli-work-$<CONFIG>"
            "-DFOREIGN_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/foreign/fixtures"
            "-DJPEG_FIXTURES=${CMAKE_CURRENT_SOURCE_DIR}/jpeg/fixtures"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_cli.cmake")
    set_tests_properties(cli.${case} PROPERTIES TIMEOUT 300)
endforeach()

add_executable(seedarc_cli_output_tests cli_output_tests.cpp "${PROJECT_SOURCE_DIR}/cli/output.cpp"
    "${PROJECT_SOURCE_DIR}/cli/eggs.cpp")
target_link_libraries(seedarc_cli_output_tests PRIVATE SeedArc::core)
target_include_directories(seedarc_cli_output_tests PRIVATE "${PROJECT_SOURCE_DIR}/cli")
seedarc_target_defaults(seedarc_cli_output_tests)
add_test(NAME cli.output COMMAND seedarc_cli_output_tests)
set_tests_properties(cli.output PROPERTIES TIMEOUT 60)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(seedarc_cli_prompt_tests cli_prompt_posix_tests.cpp)
    seedarc_target_defaults(seedarc_cli_prompt_tests)
    add_test(NAME cli.password_prompt COMMAND seedarc_cli_prompt_tests "$<TARGET_FILE:seedarc_cli>"
        "${CMAKE_CURRENT_SOURCE_DIR}/foreign/fixtures/enc-headers.7z"
        "${CMAKE_CURRENT_BINARY_DIR}/cli-prompt-out-$<CONFIG>")
    set_tests_properties(cli.password_prompt PROPERTIES TIMEOUT 300)
endif()

# Golden samples of the frozen format version 1 (ADR-0017 item 6, tests/golden/golden.py):
# decode - every committed archive keeps its hash, verifies and extracts to its manifest; this is
#          the permanent promise and must never fail;
# reproduce - packing the same trees again writes the same bytes, on builds with the library
#          versions bound to mapping revision 4 (zstd 1.5.7, liblzma 5.8.4, LZMA SDK 26.06).
foreach(mode IN ITEMS decode reproduce)
    if(Python3_Interpreter_FOUND)
        add_test(NAME golden.v1.${mode} COMMAND "${Python3_EXECUTABLE}" -I -B
            "${CMAKE_CURRENT_SOURCE_DIR}/golden/golden.py" ${mode} "$<TARGET_FILE:seedarc_cli>"
            "${CMAKE_CURRENT_SOURCE_DIR}/golden/v1" "${CMAKE_CURRENT_BINARY_DIR}/golden-work-$<CONFIG>")
        set_tests_properties(golden.v1.${mode} PROPERTIES TIMEOUT 600)
    else()
        add_test(NAME golden.v1.${mode} COMMAND "${CMAKE_COMMAND}" -E echo "skipped: no Python 3")
        set_tests_properties(golden.v1.${mode} PROPERTIES DISABLED TRUE)
    endif()
endforeach()

# Bad-archive samples of version 1 (ADR-0017 item 6, tests/golden/bad_samples.cpp):
# bad - every committed sample is refused as cases.tsv says (describe, verify, extract; extract
#       leaves nothing) and base.sarc is accepted; permanent, like golden.v1.decode;
# bad_reproduce - writing the samples again gives the same bytes (like golden.v1.reproduce).
# The samples also seed the solid fuzz target (fuzz.replay.solid reads the directory too).
if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(seedarc_bad_samples golden/bad_samples.cpp)
    target_link_libraries(seedarc_bad_samples PRIVATE SeedArc::core)
    target_include_directories(seedarc_bad_samples PRIVATE "${PROJECT_SOURCE_DIR}/core")
    seedarc_target_defaults(seedarc_bad_samples)
    foreach(mode IN ITEMS check reproduce)
        set(name golden.v1.bad)
        if(mode STREQUAL "reproduce")
            set(name golden.v1.bad_reproduce)
        endif()
        add_test(NAME ${name} COMMAND seedarc_bad_samples ${mode} "${CMAKE_CURRENT_SOURCE_DIR}/golden/v1-bad"
            "${CMAKE_CURRENT_BINARY_DIR}/bad-work-${mode}-$<CONFIG>")
        set_tests_properties(${name} PROPERTIES TIMEOUT 300)
    endforeach()
endif()
