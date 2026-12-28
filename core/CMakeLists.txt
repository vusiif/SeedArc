# SPDX-License-Identifier: GPL-3.0-or-later
configure_file(version_config.hpp.in generated/seedarc/version_config.hpp @ONLY)

# KindProbe seedarc-r2 ruleset (third_party/kindprobe/UPSTREAM.md), built into libseedarc as
# bytes. The SHA256 pins the exact file: a changed rules.json stops the configure step instead of
# silently changing what the matcher decides.
set(seedarc_kind_rules "${PROJECT_SOURCE_DIR}/third_party/kindprobe/seedarc/rules.json")
set(seedarc_kind_rules_sha256 "87415d101a6e8b9bc6c906a37bbee57327d7d11143b6cd80ad3542ad52c304ab")
file(SHA256 "${seedarc_kind_rules}" seedarc_kind_rules_actual)
if(NOT seedarc_kind_rules_actual STREQUAL seedarc_kind_rules_sha256)
    message(FATAL_ERROR "third_party/kindprobe/seedarc/rules.json has SHA256 "
        "${seedarc_kind_rules_actual}, expected ${seedarc_kind_rules_sha256} (see its UPSTREAM.md)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${seedarc_kind_rules}")
file(READ "${seedarc_kind_rules}" seedarc_kind_hex HEX)
string(REPEAT "." 64 seedarc_kind_line)
string(REGEX REPLACE "(${seedarc_kind_line})" "\\1\n" seedarc_kind_hex "${seedarc_kind_hex}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," seedarc_kind_hex "${seedarc_kind_hex}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/seedarc/kind_rules_json.inc"
    CONTENT "${seedarc_kind_hex}\n" @ONLY)
add_library(libseedarc STATIC version.cpp checked_arithmetic.cpp crc32c.cpp
    filesystem/archive_path.cpp filesystem/unicode_profile.cpp
    filesystem/safe_output.cpp filesystem/append_file.cpp filesystem/input_tree.cpp codec/codec.cpp codec/solid.cpp
    codec/lzma_sdk.cpp codec/jpeg.cpp codec/x86_filter.cpp codec/sha256.cpp codec/reed_solomon.cpp codec/crypto.cpp
    # Solid recipe archives (docs/core-port-plan.md P2).
    solid/recipe.cpp solid/tiers.cpp solid/constraints.cpp solid/container.cpp solid/container_v2.cpp solid/history.cpp solid/snapshot.cpp solid/history_consolidate.cpp solid/erase.cpp solid/volumes.cpp solid/recovery.cpp solid/repair.cpp solid/copy_archive.cpp solid/slice.cpp solid/encryption.cpp solid/encrypted_salvage.cpp solid/sealed_files.cpp solid/append_volumes.cpp solid/append_marker.cpp solid/append_in_place.cpp solid/salvage.cpp solid/addition_writer.cpp solid/layout.cpp solid/encode.cpp
    solid/decode.cpp solid/solid_archive.cpp solid/extract.cpp solid/input_source.cpp solid/inspect.cpp solid/splice.cpp solid/remove.cpp
    # File facts from the pinned KindProbe ruleset (third_party/kindprobe): read-only matcher.
    kind/json_reader.cpp kind/kind_probe.cpp kind/builtin_rules.cpp)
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
# ADR-0034: the encryption of archives; only codec/crypto.cpp includes its header.
find_package(unofficial-sodium CONFIG REQUIRED)
target_link_libraries(libseedarc PRIVATE unofficial-sodium::sodium)

# 7-Zip / LZMA SDK 26.06 subset (third_party/7zip, with the SeedArc patches listed in its
# UPSTREAM.md). Two users share one copy of the C code, because the same C functions linked
# twice would clash:
# - ADR-0012: the LZMA2 encoder for recipes whose encoder field selects the SDK. Only
#   codec/lzma_sdk.cpp includes those headers; .sarc frames are still decoded by liblzma.
# - ADR-0023: 7-Zip's archive handlers and codecs for zip, 7z, tar, gzip, bzip2, xz and zstd
#   (foreign/). Only the foreign/ adapter includes the 7-Zip C++ headers.
# The file list is third_party/7zip/sources.txt. Never define Z7_ST: it drops LzFindMt.c and
# changes the SDK encoder's output (ADR-0012).
enable_language(C)
find_package(Threads REQUIRED)
set(sevenzip_root "${PROJECT_SOURCE_DIR}/third_party/7zip")
file(STRINGS "${sevenzip_root}/sources.txt" sevenzip_sources REGEX "^[^#]")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sevenzip_root}/sources.txt")
list(TRANSFORM sevenzip_sources PREPEND "${sevenzip_root}/")
set(sevenzip_c_sources ${sevenzip_sources})
list(FILTER sevenzip_c_sources INCLUDE REGEX "/C/[^/]+\\.c$")
set(sevenzip_cpp_sources ${sevenzip_sources})
list(FILTER sevenzip_cpp_sources INCLUDE REGEX "/CPP/.+\\.cpp$")
if(WIN32)
    list(FILTER sevenzip_cpp_sources EXCLUDE REGEX "/MyWindows\\.cpp$")
endif()

add_library(seedarc_7zip_c STATIC ${sevenzip_c_sources})
target_include_directories(seedarc_7zip_c SYSTEM PUBLIC "${sevenzip_root}/C")
if(NOT WIN32)
    target_compile_definitions(seedarc_7zip_c PRIVATE _REENTRANT _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE)
endif()
if(NOT MSVC)
    # The SDK reads typed values through casted pointers in places; this makes that
    # type punning defined for GCC / Clang (MSVC has no type-based alias analysis).
    target_compile_options(seedarc_7zip_c PRIVATE -fno-strict-aliasing)
endif()
target_link_libraries(seedarc_7zip_c PUBLIC Threads::Threads)
if(WIN32)
    # 7-Zip is a UNICODE program on Windows (C/Precomp.h defines UNICODE unless _MBCS is set,
    # and the Visual Studio generator sets _MBCS by default). Only the Win32 API names change.
    target_compile_definitions(seedarc_7zip_c PRIVATE UNICODE _UNICODE)
endif()

# The archive formats and codecs register themselves from static constructors in files nothing
# else references, so the library is linked whole (WHOLE_ARCHIVE) or the linker drops them.
# foreign/decoder_alloc.cpp: the capped allocators that patch 0007 gives 7-Zip's decoders.
add_library(seedarc_7zip STATIC ${sevenzip_cpp_sources} foreign/sevenzip_guids.cpp foreign/decoder_alloc.cpp)
target_include_directories(seedarc_7zip SYSTEM PUBLIC "${sevenzip_root}/CPP")
target_compile_features(seedarc_7zip PRIVATE cxx_std_17)
target_compile_definitions(seedarc_7zip PRIVATE Z7_ZIP_LZFSE_DISABLE)
if(NOT WIN32)
    target_compile_definitions(seedarc_7zip PRIVATE _REENTRANT _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE)
endif()
if(NOT MSVC)
    target_compile_options(seedarc_7zip PRIVATE -fno-strict-aliasing)
endif()
target_link_libraries(seedarc_7zip PUBLIC seedarc_7zip_c)
if(WIN32)
    # Kept private so the rest of libseedarc is unchanged; the foreign/ sources that include
    # 7-Zip headers get the same definitions through their source properties.
    target_compile_definitions(seedarc_7zip PRIVATE UNICODE _UNICODE)
    target_link_libraries(seedarc_7zip PUBLIC oleaut32)
endif()

target_link_libraries(libseedarc PRIVATE seedarc_7zip_c "$<LINK_LIBRARY:WHOLE_ARCHIVE,seedarc_7zip>"
    Threads::Threads)

# ADR-0038: Brunsli (third_party/brunsli, with the SeedArc patches listed in its UPSTREAM.md) and the
# Brotli it needs (third_party/brotli). Only codec/jpeg.cpp includes Brunsli's headers. Encoders of
# both choose by floating-point sums, so contraction into fused multiply-adds is off: the bytes
# must not depend on the compiler.
set(brotli_root "${PROJECT_SOURCE_DIR}/third_party/brotli")
file(GLOB brotli_sources CONFIGURE_DEPENDS "${brotli_root}/c/common/*.c" "${brotli_root}/c/dec/*.c"
    "${brotli_root}/c/enc/*.c")
add_library(seedarc_brotli STATIC ${brotli_sources})
target_include_directories(seedarc_brotli SYSTEM PUBLIC "${brotli_root}/c/include")
set(brunsli_root "${PROJECT_SOURCE_DIR}/third_party/brunsli")
file(GLOB brunsli_sources CONFIGURE_DEPENDS "${brunsli_root}/c/common/*.cc" "${brunsli_root}/c/dec/*.cc"
    "${brunsli_root}/c/enc/*.cc")
add_library(seedarc_brunsli STATIC ${brunsli_sources})
target_include_directories(seedarc_brunsli SYSTEM PUBLIC "${brunsli_root}/c/include")
target_compile_features(seedarc_brunsli PRIVATE cxx_std_17)
target_link_libraries(seedarc_brunsli PRIVATE seedarc_brotli)
# It writes what it dislikes about a file to stderr otherwise.
target_compile_definitions(seedarc_brunsli PRIVATE BRUNSLI_DISABLE_LOG)
if(MSVC)
    target_compile_options(seedarc_brotli PRIVATE /fp:precise)
    target_compile_options(seedarc_brunsli PRIVATE /fp:precise /utf-8)
else()
    target_compile_options(seedarc_brotli PRIVATE -ffp-contract=off)
    target_compile_options(seedarc_brunsli PRIVATE -ffp-contract=off -include cstdint)
    target_link_libraries(seedarc_brotli PUBLIC m)
endif()
target_link_libraries(libseedarc PRIVATE seedarc_brunsli)

# ADR-0024: RAR 5 / RAR 7 extraction through unrarun (third_party/unrarun, the user's GPL-3.0-or-
# later decoder, pinned; UPSTREAM.md there). Its own CMake builds the library only; its headers
# are SYSTEM for us. The global sanitizer flags of the sanitizer presets reach it as they reach
# everything else; fuzz/CMakeLists.txt instruments it explicitly like the 7-Zip libraries.
set(UNRARUN_BUILD_TESTS OFF CACHE BOOL "unrarun's own tests (not built inside SeedArc)" FORCE)
set(UNRARUN_BUILD_CLI OFF CACHE BOOL "unrarun's verification CLI (not built inside SeedArc)" FORCE)
add_subdirectory("${PROJECT_SOURCE_DIR}/third_party/unrarun" "${CMAKE_BINARY_DIR}/third_party/unrarun"
    EXCLUDE_FROM_ALL SYSTEM)
target_link_libraries(libseedarc PRIVATE unrarun::unrarun)
# ADR-0023: the foreign-archive adapter. Only these files include 7-Zip's headers, and on Windows
# they need 7-Zip's UNICODE build (the rest of libseedarc keeps its own definitions).
set(seedarc_foreign_sources foreign/foreign_archive.cpp foreign/sevenzip.cpp foreign/create.cpp)
target_sources(libseedarc PRIVATE ${seedarc_foreign_sources} foreign/output_tree.cpp foreign/run.cpp
    foreign/rar.cpp foreign/name_encoding.cpp foreign/embedded.cpp)
# Legacy code pages for zip names (third_party/unicode-codepages, Unicode License V3).
set_source_files_properties(foreign/name_encoding.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/third_party/unicode-codepages")
if(WIN32)
    set_source_files_properties(${seedarc_foreign_sources} PROPERTIES
        COMPILE_DEFINITIONS "UNICODE;_UNICODE;NOMINMAX")
endif()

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
