# SPDX-License-Identifier: GPL-3.0-or-later
configure_file(version_config.hpp.in generated/seedarc/version_config.hpp @ONLY)
add_library(libseedarc STATIC version.cpp checked_arithmetic.cpp archive.cpp archive_index.cpp
    store_archive.cpp filesystem/archive_path.cpp filesystem/unicode_profile.cpp
    filesystem/safe_output.cpp filesystem/input_tree.cpp codec/codec.cpp)
# Linux safe output / input enumeration (ADR-0004); the files are empty on other platforms.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(libseedarc PRIVATE filesystem/safe_output_posix.cpp
        filesystem/input_tree_posix.cpp)
endif()
add_library(SeedArc::core ALIAS libseedarc)
target_include_directories(libseedarc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(libseedarc PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}")
seedarc_target_defaults(libseedarc)
if(WIN32)
    target_link_libraries(libseedarc PRIVATE ntdll bcrypt advapi32)
endif()

# Third-party codecs come from the vcpkg manifest (vcpkg.json, pinned baseline); only the
# adapters in codec/ include their headers (ADR-0003).
find_package(zstd CONFIG REQUIRED)
find_package(liblzma CONFIG REQUIRED)
target_link_libraries(libseedarc PRIVATE zstd::libzstd liblzma::liblzma)

# Seed candidates stay outside the production archive library until experimental selection.
if((BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS) OR SEEDARC_BUILD_RESEARCH_TOOLS)
    add_library(seedarc_seed_study STATIC seed/strategy.cpp seed/file_overrides.cpp
        seed/path_overrides.cpp seed/archive_study.cpp seed/adaptive_file.cpp)
    target_link_libraries(seedarc_seed_study PRIVATE SeedArc::core)
    target_include_directories(seedarc_seed_study PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_include_directories(seedarc_seed_study PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
    seedarc_target_defaults(seedarc_seed_study)

    # DEV-013: research-only zstd dictionary adapter. Kept out of libseedarc; zstd headers stay
    # inside codec/ (ADR-0003). The production archive format and decoder do not use it.
    add_library(seedarc_codec_dictionary STATIC codec/dictionary.cpp)
    target_link_libraries(seedarc_codec_dictionary PUBLIC SeedArc::core PRIVATE zstd::libzstd
    liblzma::liblzma)
    target_include_directories(seedarc_codec_dictionary PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    seedarc_target_defaults(seedarc_codec_dictionary)

    # ADR-0012: LZMA2 encoder from the LZMA SDK 26.06 (third_party/lzma-sdk, with the two SeedArc
    # patches listed in its UPSTREAM.md), for recipes whose encoder field selects it. Research
    # targets only; the frame format and its decoder (liblzma) are unchanged.
    enable_language(C)
    find_package(Threads REQUIRED)
    set(sdk_c "${PROJECT_SOURCE_DIR}/third_party/lzma-sdk/C")
    set(sdk_sources Alloc CpuArch LzFind LzFindMt LzFindOpt LzmaEnc Lzma2Enc MtCoder MtDec 7zStream Threads)
    list(TRANSFORM sdk_sources PREPEND "${sdk_c}/")
    list(TRANSFORM sdk_sources APPEND ".c")
    add_library(seedarc_lzma_sdk_c STATIC ${sdk_sources})
    target_include_directories(seedarc_lzma_sdk_c SYSTEM PUBLIC "${sdk_c}")
    if(NOT WIN32)
        target_compile_definitions(seedarc_lzma_sdk_c PRIVATE _REENTRANT _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE)
    endif()
    if(NOT MSVC)
        # The SDK reads typed values through casted pointers in places; this makes that
        # type punning defined for GCC / Clang (MSVC has no type-based alias analysis).
        target_compile_options(seedarc_lzma_sdk_c PRIVATE -fno-strict-aliasing)
    endif()
    target_link_libraries(seedarc_lzma_sdk_c PUBLIC Threads::Threads)
    add_library(seedarc_codec_lzma_sdk STATIC codec/lzma_sdk.cpp)
    target_link_libraries(seedarc_codec_lzma_sdk PUBLIC seedarc_codec_dictionary
        PRIVATE seedarc_lzma_sdk_c liblzma::liblzma)
    seedarc_target_defaults(seedarc_codec_lzma_sdk)
endif()
