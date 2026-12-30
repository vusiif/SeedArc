# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(SeedArc VERSION 1.1.3 LANGUAGES CXX)

include(CTest)

# Linux GCC Release builds use link-time optimization by default (SLIM-004, user 2026-12-18): the
# CLI is 10.7% smaller after strip with the same archives and no measurable change in speed or
# memory (research/experiments/20261218-slim-lto-timing-main-001). It only touches the Release
# configuration, so the Debug sanitizer presets and the RelWithDebInfo fuzz preset are unchanged.
# Clang is left out: its LTO saves only 1.9% and its speed was not measured. MSVC stays without
# it (CLI -2.6%, GUI +0.2%; 20261218-slim-buildflags-main-001). Pass
# -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=OFF to build without it. Old CMake versions pass
# GCC a plain -flto, and the link then prints "lto-wrapper: warning: using serial compilation";
# that line is about how the link step runs, not about the code.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
   AND NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT seedarc_ipo_supported OUTPUT seedarc_ipo_output LANGUAGES CXX)
    if(seedarc_ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    else()
        message(WARNING "Link-time optimization is not available with this toolchain; Release "
            "builds go without it and the CLI is about 11% larger: ${seedarc_ipo_output}")
    endif()
endif()

option(SEEDARC_BUILD_FUZZERS "Build libFuzzer targets (msvc-fuzz or clang-linux-fuzz preset)" OFF)
option(SEEDARC_BUILD_RESEARCH_TOOLS "Build experimental research tools (no archive integration)" OFF)
option(SEEDARC_BUILD_GUI "Build optional Qt 6 Widgets GUI (UI-1)" OFF)

# MSVC builds use Control Flow Guard by default (user 2026-12-19, for v1.0). It adds a check before
# every indirect call, so a corrupted function pointer cannot jump to arbitrary code. The cost
# measured on the desktop was about 1-2% on packing, none on extract or verify
# (research/experiments/20261214-review-followup-main-001). It is applied directory-wide so the
# in-repo C sources (7-Zip / LZMA SDK) get it too; vcpkg's zstd and liblzma are not rebuilt with it.
# Disabled when building libFuzzer targets so standalone SEEDARC_BUILD_FUZZERS=ON builds match
# the msvc-fuzz preset.
option(SEEDARC_MSVC_GUARD_CF "Build with /guard:cf (Control Flow Guard) under MSVC" ON)
if(MSVC AND SEEDARC_MSVC_GUARD_CF AND NOT SEEDARC_BUILD_FUZZERS)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/guard:cf>)
    add_link_options(/guard:cf)
endif()

function(seedarc_target_defaults target)
    target_compile_features(${target} PUBLIC cxx_std_23)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

add_subdirectory(core)
add_subdirectory(cli)
if(SEEDARC_BUILD_GUI)
    add_subdirectory(gui)
    if(WIN32)
        add_subdirectory(shell)
    endif()
endif()
if(SEEDARC_BUILD_RESEARCH_TOOLS)
    add_subdirectory(research/tools)
endif()
if(BUILD_TESTING AND NOT SEEDARC_BUILD_FUZZERS)
    add_subdirectory(tests)
endif()
if(BUILD_TESTING OR SEEDARC_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()
