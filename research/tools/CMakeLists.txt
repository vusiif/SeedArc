# SPDX-License-Identifier: GPL-3.0-or-later
if(WIN32)
    # ADR-0005 evidence: portable path profile vs the Win32 APIs it replaced.
    add_executable(seedarc_unicode_win_diff unicode_win_diff.cpp)
    target_link_libraries(seedarc_unicode_win_diff PRIVATE SeedArc::core normaliz)
    target_include_directories(seedarc_unicode_win_diff PRIVATE "${PROJECT_SOURCE_DIR}/core")
    seedarc_target_defaults(seedarc_unicode_win_diff)
endif()

# DEV-016: G5 budgeted grouping / dictionary search (portable; research container v2 only).
add_executable(seedarc_g5_study g5_study.cpp)
target_link_libraries(seedarc_g5_study PRIVATE seedarc_codec_dictionary)
target_include_directories(seedarc_g5_study PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
if(WIN32)
    target_link_libraries(seedarc_g5_study PRIVATE psapi)
endif()
seedarc_target_defaults(seedarc_g5_study)
if(BUILD_TESTING)
    add_test(NAME research.g5_study COMMAND "${CMAKE_COMMAND}" "-DTOOL=$<TARGET_FILE:seedarc_g5_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/g5-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_g5.cmake")
    set_tests_properties(research.g5_study PROPERTIES TIMEOUT 300)
endif()

# DEV-017: append study, research container v4 (generation records, redundancy levels, recovery).
add_executable(seedarc_append4_study append4_study.cpp)
find_package(Threads REQUIRED) # DEV-035: parallel solid frame encoding (--jobs)
# ADR-0012: the LZMA SDK encoder (recipes whose encoder field selects it) is in SeedArc::core since P1.
target_link_libraries(seedarc_append4_study PRIVATE seedarc_codec_dictionary SeedArc::core
    Threads::Threads)
target_include_directories(seedarc_append4_study PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
if(WIN32)
    target_link_libraries(seedarc_append4_study PRIVATE psapi shell32)
endif()
seedarc_target_defaults(seedarc_append4_study)
if(BUILD_TESTING)
    add_test(NAME research.append4_study COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/append4-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_append4.cmake")
    set_tests_properties(research.append4_study PROPERTIES TIMEOUT 600)
    add_test(NAME research.solid_seed COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/solid-seed-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_solid_seed.cmake")
    set_tests_properties(research.solid_seed PROPERTIES TIMEOUT 600)
    add_test(NAME research.solid_search COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/solid-search-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_solid_search.cmake")
    set_tests_properties(research.solid_search PROPERTIES TIMEOUT 600)
    add_test(NAME research.bounded_solid COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/bounded-solid-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_bounded_solid.cmake")
    set_tests_properties(research.bounded_solid PROPERTIES TIMEOUT 600)
    add_test(NAME research.bounded_extract COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/bounded-extract-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_bounded_extract.cmake")
    set_tests_properties(research.bounded_extract PROPERTIES TIMEOUT 600)
    add_test(NAME research.solid_recipe COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/solid-recipe-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_solid_recipe.cmake")
    # Release builds take 6-8 min; the ADR-0010 / ADR-0011 sections pushed the ASan + UBSan
    # build past 900 s (2026-11-28), so the bound leaves room for sanitizer builds.
    set_tests_properties(research.solid_recipe PROPERTIES TIMEOUT 2400)
    add_test(NAME research.drift_probe COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/drift-probe-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_drift_probe.cmake")
    set_tests_properties(research.drift_probe PROPERTIES TIMEOUT 600)
    add_test(NAME research.codec_probe COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/codec-probe-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_codec_probe.cmake")
    set_tests_properties(research.codec_probe PROPERTIES TIMEOUT 600)
    add_test(NAME research.lzma_sdk COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/lzma-sdk-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_lzma_sdk.cmake")
    set_tests_properties(research.lzma_sdk PROPERTIES TIMEOUT 600)
    add_test(NAME research.preference_tier COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/preference-tier-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_preference_tier.cmake")
    set_tests_properties(research.preference_tier PROPERTIES TIMEOUT 600)
endif()

# Port plan P2: a thin driver over libseedarc's solid archive API, and the byte comparison of its
# pack_tree with recipe-pack (research.core_identity).
add_executable(seedarc_solid_core_probe solid_core_probe.cpp)
target_link_libraries(seedarc_solid_core_probe PRIVATE SeedArc::core)
if(WIN32)
    target_link_libraries(seedarc_solid_core_probe PRIVATE shell32)
endif()
seedarc_target_defaults(seedarc_solid_core_probe)
if(BUILD_TESTING)
    add_test(NAME research.core_identity COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_append4_study>" "-DCORE=$<TARGET_FILE:seedarc_solid_core_probe>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/core-identity-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_core_identity.cmake")
    # Release: about ten minutes on us2 (21 MiB LZMA2 9e frames, each case packed twice); ASan +
    # UBSan there took 2335 s for all but the last four tiers, so the hard limit leaves room.
    set_tests_properties(research.core_identity PROPERTIES TIMEOUT 5400)
endif()

# DEV-032: fuzz target for the research container reader. Ordinary builds replay the committed
# corpus as a test; SEEDARC_BUILD_FUZZERS with Clang on Linux builds the libFuzzer executable.
if(BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS)
    add_executable(seedarc_fuzz_replay_append4 append4_fuzz.cpp "${PROJECT_SOURCE_DIR}/fuzz/replay_main.cpp")
    target_link_libraries(seedarc_fuzz_replay_append4 PRIVATE seedarc_codec_dictionary
        SeedArc::core Threads::Threads)
    target_include_directories(seedarc_fuzz_replay_append4 PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
    if(WIN32)
        target_link_libraries(seedarc_fuzz_replay_append4 PRIVATE psapi shell32)
    endif()
    seedarc_target_defaults(seedarc_fuzz_replay_append4)
    add_test(NAME research.append4_fuzz_replay
        COMMAND seedarc_fuzz_replay_append4 "${CMAKE_CURRENT_SOURCE_DIR}/fuzz-corpus/append4")
    set_tests_properties(research.append4_fuzz_replay PROPERTIES TIMEOUT 120)
endif()
if(SEEDARC_BUILD_FUZZERS AND NOT MSVC)
    set(seedarc_append4_fuzz_flags -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined
        -fno-omit-frame-pointer)
    add_executable(seedarc_fuzz_append4 append4_fuzz.cpp)
    target_link_libraries(seedarc_fuzz_append4 PRIVATE seedarc_codec_dictionary
        SeedArc::core Threads::Threads)
    target_include_directories(seedarc_fuzz_append4 PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
    seedarc_target_defaults(seedarc_fuzz_append4)
    target_compile_options(seedarc_fuzz_append4 PRIVATE ${seedarc_append4_fuzz_flags})
    target_link_options(seedarc_fuzz_append4 PRIVATE ${seedarc_append4_fuzz_flags})
endif()

# DES-003 P1: decode-only timing of visit_files with a given number of decoding threads.
add_executable(seedarc_decode_bench decode_bench.cpp)
target_link_libraries(seedarc_decode_bench PRIVATE SeedArc::core)
target_include_directories(seedarc_decode_bench PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_decode_bench)
# Extract stages (20261212-lzma2-asm-stages-main-001): where extraction time goes, from the progress reports.
add_executable(seedarc_extract_stages extract_stages.cpp)
target_link_libraries(seedarc_extract_stages PRIVATE SeedArc::core)
target_include_directories(seedarc_extract_stages PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_extract_stages)
# block-split-r0 section 2 item 2: whole-archive bytes with LZMA2 SDK frames in blocks.
add_executable(seedarc_block_pack block_pack.cpp)
target_link_libraries(seedarc_block_pack PRIVATE SeedArc::core)
target_include_directories(seedarc_block_pack PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_block_pack)
# smallest-order-filter-r0: one-stream bytes by file order and per-file x86 BCJ.
add_executable(seedarc_order_probe order_probe.cpp)
target_link_libraries(seedarc_order_probe PRIVATE seedarc_codec_dictionary SeedArc::core)
target_include_directories(seedarc_order_probe PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_order_probe)
# ADR-0019 pre-adoption measurement: tier frame bytes with the accepted per-file x86 BCJ rule.
add_executable(seedarc_filter_probe filter_probe.cpp)
target_link_libraries(seedarc_filter_probe PRIVATE seedarc_codec_dictionary SeedArc::core)
target_include_directories(seedarc_filter_probe PRIVATE "${PROJECT_SOURCE_DIR}/core")
seedarc_target_defaults(seedarc_filter_probe)
# DEV-016: production path-profile check for corpus builders (portable).
add_executable(seedarc_path_check path_check.cpp)
target_link_libraries(seedarc_path_check PRIVATE SeedArc::core)
seedarc_target_defaults(seedarc_path_check)
# DEV-073: read-only KindProbe directory scanner (kindprobe-store-r0 section 5.3).
add_executable(seedarc_kind_scan kind_scan.cpp)
target_link_libraries(seedarc_kind_scan PRIVATE SeedArc::core)
if(WIN32)
    target_link_libraries(seedarc_kind_scan PRIVATE shell32)
endif()
seedarc_target_defaults(seedarc_kind_scan)
if(BUILD_TESTING)
    add_test(NAME research.kind_scan COMMAND "${CMAKE_COMMAND}"
        "-DTOOL=$<TARGET_FILE:seedarc_kind_scan>"
        "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kind-scan-check-$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_kind_scan.cmake")
    set_tests_properties(research.kind_scan PROPERTIES TIMEOUT 60)
endif()
# V2-F2 (mixed-recipes-r0): standalone PPMd7 32 MiB frame encoder/verifier (measurement only).
add_executable(seedarc_ppmd7_probe ppmd7_probe.cpp)
target_link_libraries(seedarc_ppmd7_probe PRIVATE seedarc_7zip_c Threads::Threads)
seedarc_target_defaults(seedarc_ppmd7_probe)

