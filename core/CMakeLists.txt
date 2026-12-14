# SPDX-License-Identifier: GPL-3.0-or-later
configure_file(version_config.hpp.in generated/seedarc/version_config.hpp @ONLY)
add_library(libseedarc STATIC version.cpp checked_arithmetic.cpp crc32c.cpp
    filesystem/archive_path.cpp filesystem/unicode_profile.cpp
    filesystem/safe_output.cpp filesystem/input_tree.cpp codec/codec.cpp codec/solid.cpp
    codec/lzma_sdk.cpp codec/x86_filter.cpp
    # Solid recipe archives (docs/core-port-plan.md P2).
    solid/recipe.cpp solid/tiers.cpp solid/constraints.cpp solid/container.cpp solid/layout.cpp solid/encode.cpp
    solid/decode.cpp solid/solid_archive.cpp solid/extract.cpp solid/input_source.cpp solid/inspect.cpp solid/splice.cpp)
# Linux safe output / input enumeration (ADR-0004); the files are empty on other platforms.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(libseedarc PRIVATE filesystem/safe_output_posix.cpp
        filesystem/input_tree_posix.cpp)
endif()
# The safe-output .inc pieces are #included by safe_output(_posix).cpp, not compiled on their own
# (REF-003); listed so IDEs and the dependency scan see them as part of the target.
set(seedarc_safe_output_pieces filesystem/safe_output_nt_tools.inc
    filesystem/safe_output_directory.inc filesystem/safe_output_file.inc
    filesystem/safe_output_posix_tools.inc filesystem/safe_output_posix_directory.inc
    filesystem/safe_output_posix_file.inc)
target_sources(libseedarc PRIVATE ${seedarc_safe_output_pieces})
set_source_files_properties(${seedarc_safe_output_pieces} PROPERTIES HEADER_FILE_ONLY TRUE)
add_library(SeedArc::core ALIAS libseedarc)
target_include_directories(libseedarc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(libseedarc PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}")
seedarc_target_defaults(libseedarc)
if(WIN32)
    # psapi: the process working set for the automatic worker count (solid/encode.cpp).
    target_link_libraries(libseedarc PRIVATE ntdll bcrypt advapi32 psapi)
endif()

# Third-party codecs come from the vcpkg manifest (vcpkg.json, pinned baseline); only the
# adapters in codec/ include their headers (ADR-0003).
find_package(zstd CONFIG REQUIRED)
find_package(liblzma CONFIG REQUIRED)
target_link_libraries(libseedarc PRIVATE zstd::libzstd liblzma::liblzma)

# ADR-0012: LZMA2 encoder from the LZMA SDK 26.06 (third_party/lzma-sdk, with the two SeedArc
# patches listed in its UPSTREAM.md), for recipes whose encoder field selects it. Only
# codec/lzma_sdk.cpp includes its headers; the frame format and its decoder (liblzma) are
# unchanged. Part of libseedarc since the port plan's P1.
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
target_link_libraries(libseedarc PRIVATE seedarc_lzma_sdk_c Threads::Threads)

# Research-only codec adapters (dictionaries, referenced frames, encoder variants).
if((BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS) OR SEEDARC_BUILD_RESEARCH_TOOLS)
    # DEV-013 and the measurement probes: kept out of libseedarc; zstd / liblzma headers stay
    # inside codec/ (ADR-0003). No archive format or decoder uses them.
    add_library(seedarc_codec_dictionary STATIC codec/dictionary.cpp codec/filter_probe.cpp)
    target_link_libraries(seedarc_codec_dictionary PUBLIC SeedArc::core PRIVATE zstd::libzstd
    liblzma::liblzma)
    target_include_directories(seedarc_codec_dictionary PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    seedarc_target_defaults(seedarc_codec_dictionary)
endif()
