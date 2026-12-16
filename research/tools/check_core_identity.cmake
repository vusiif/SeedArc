# SPDX-License-Identifier: GPL-3.0-or-later
# Port plan P2 acceptance, kept through P6: libseedarc's pack_tree writes the same GEN record and
# the same frame bytes as the research tool's recipe-pack (Seed representation) for the same
# recipe and tree, whatever the worker count. Since format version 1 (ADR-0014) only the header,
# trailer and footer differ (compare_frames.py); each tool verifies its own archive; the research
# archives of the DEV-059 cases still equal the committed MSVC reference hashes, made again for
# seed mapping revision 4 (research/experiments/20261204-seed-r4-reference-main-001/; the
# revision-3 ones of 20261129-dev058-verify-main-001 stay as history); the five tiers
# (ADR-0013 amendment 1) pack their recipes; the retired tier names are refused with the new
# name and leave no output. The fixtures have no file above a frame limit and no empty directory.
cmake_minimum_required(VERSION 3.28)
file(MAKE_DIRECTORY "${WORK}")
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef token)
set(root "${WORK}/run-${token}")
if(EXISTS "${root}")
    message(FATAL_ERROR "Refuse fixture reuse")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(MAKE_DIRECTORY "${root}")
foreach(step "recipe_fixture.py;big;${root}/big" "recipe_fixture.py;far;${root}/far"
        "bounded_fixture.py;${root}/small")
    list(POP_FRONT step script)
    execute_process(COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_LIST_DIR}/${script}" ${step}
        RESULT_VARIABLE code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "fixture ${script} failed")
    endif()
endforeach()
execute_process(COMMAND "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_LIST_DIR}/recipe_fixture.py"
    dedup "${root}/dedup" "${root}/big" RESULT_VARIABLE code)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "fixture dedup failed")
endif()
file(READ "${CMAKE_CURRENT_LIST_DIR}/../experiments/20261204-seed-r4-reference-main-001/msvc-reference.json"
    reference)

function(run expected output)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE code OUTPUT_VARIABLE text ERROR_VARIABLE err)
    if(err MATCHES "ERROR: AddressSanitizer|runtime error:|LeakSanitizer|ThreadSanitizer" OR NOT code EQUAL expected)
        message(FATAL_ERROR "${ARGN}: exit ${code}, expected ${expected}\n${text}\n${err}")
    endif()
    set(${output} "${text}" PARENT_SCOPE)
    set(${output}_err "${err}" PARENT_SCOPE)
endfunction()

# Packs TREE with RECIPE by both writers (core with JOBS workers, or by tier name when given),
# compares the GEN record and the frames, verifies both archives and returns the research hash.
# A sixth argument "x86": core's recipe is RECIPE/x86 (ADR-0019), which the research tool cannot
# write; compare_frames.py --core-x86 then wants the revision 5 GEN record of it and equal frames.
function(both name tree recipe jobs core_recipe)
    set(research_out "${root}/${name}.sadx")
    set(core_out "${root}/${name}.sarc")
    set(core_text "${recipe}")
    set(compare_option "")
    if(ARGC GREATER 5 AND ARGV5 STREQUAL "x86")
        set(core_text "${recipe}/x86")
        set(compare_option "--core-x86")
    elseif(ARGC GREATER 5 AND ARGV5 STREQUAL "x86-store")
        set(core_text "${recipe}/x86/store")
        set(compare_option "--core-x86-store")
    endif()
    run(0 ignored "${TOOL}" --jobs 1 recipe-pack seed "${recipe}" "${root}/${tree}" "${research_out}")
    run(0 packed "${CORE}" pack "${core_recipe}" "${root}/${tree}" "${core_out}" --jobs ${jobs})
    file(SHA256 "${research_out}" research_hash)
    run(0 compared "${Python3_EXECUTABLE}" -I -B "${CMAKE_CURRENT_LIST_DIR}/compare_frames.py"
        "${research_out}" "${core_out}" ${compare_option})
    string(JSON packed_recipe GET "${packed}" recipe)
    if(NOT packed_recipe STREQUAL core_text)
        message(FATAL_ERROR "${name}: core reports recipe ${packed_recipe}")
    endif()
    run(0 ignored "${TOOL}" verify "${research_out}" "${root}/${tree}")
    run(0 verified "${CORE}" verify "${core_out}")
    run(0 described "${CORE}" describe "${core_out}")
    string(JSON described_recipe GET "${described}" recipe)
    if(NOT described_recipe STREQUAL core_text)
        message(FATAL_ERROR "${name}: describe says ${described}")
    endif()
    file(REMOVE "${research_out}")
    set(hash "${research_hash}" PARENT_SCOPE)
    set(packed "${packed}" PARENT_SCOPE)
endfunction()

# 1. The DEV-059 cases: every one equals the committed MSVC reference.
foreach(case
        "big-9e-sdk-whole;big;solid/lzma2-9e-sdk/g1-r0/frame-whole;1"
        "big-9e-sdk-whole-dedup;big;solid/lzma2-9e-sdk/g1-r0/frame-whole/dedup;auto"
        "big-6-sdk-16MiB-j1;big;solid/lzma2-6-sdk/g1-r0/frame-16MiB;1"
        "big-6-sdk-16MiB-j2;big;solid/lzma2-6-sdk/g1-r0/frame-16MiB;2"
        "big-9e-liblzma-whole;big;solid/lzma2-9e/g1-r0/frame-whole;1"
        "far-1-sdk;far;solid/lzma2-1-sdk/g1-r0/frame-whole;1"
        "far-1-dict128-sdk;far;solid/lzma2-1-dict128MiB-sdk/g1-r0/frame-whole;1"
        "far-1-dict128-liblzma;far;solid/lzma2-1-dict128MiB/g1-r0/frame-whole;auto"
        "small-9e-sdk-g2;small/all;solid/lzma2-9e-sdk/g2-r0/frame-whole;1"
        "small-first-9-sdk;small/first;solid/lzma2-9-sdk/g1-r0/frame-whole;1")
    list(POP_FRONT case name tree recipe jobs)
    both("${name}" "${tree}" "${recipe}" "${jobs}" "${recipe}")
    string(JSON want GET "${reference}" "${name}")
    if(NOT hash STREQUAL want)
        message(FATAL_ERROR "${name}: ${hash}, reference ${want}")
    endif()
endforeach()

# 2. Grouping rules, Zstd levels, dedup aliases across frames, several frames with workers.
foreach(case
        "zstd-g4-r2;small/all;solid/zstd-9/g4-r2/frame-16MiB;2"
        "zstd-g3-r3;small/all;solid/zstd-19/g3-r3/frame-whole;1"
        "zstd-g8-r1;small/all;solid/zstd-1/g8-r1/frame-16MiB;auto"
        "zstd-dedup;dedup;solid/zstd-3/g3-r0/frame-16MiB/dedup;3"
        "lzma2-dedup;dedup;solid/lzma2-6/g2-r0/frame-16MiB/dedup;2"
        "zstd-big-16;big;solid/zstd-17/g1-r0/frame-16MiB;2")
    list(POP_FRONT case name tree recipe jobs)
    both("${name}" "${tree}" "${recipe}" "${jobs}" "${recipe}")
endforeach()
run(0 described "${CORE}" describe "${root}/zstd-dedup.sarc")
string(JSON aliases GET "${described}" alias_files)
# p/a2 and p/d repeat p/a; q/a is in its own group, so it is a first copy there.
if(NOT aliases EQUAL 2)
    message(FATAL_ERROR "dedup tree: ${aliases} aliases, expected 2")
endif()

# 3. The five tiers by name (automatic workers, the tier's budget) against recipe-pack of the
#    recipe without /x86 (ADR-0019) and /store (ADR-0022; smaller..fastest carry /store, smallest
#    does not). small/all holds no x86 image and no compressed file, so the frames are identical;
#    the retired names fail with the new one and publish nothing.
foreach(case "smallest;solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup;x86"
        "smaller;solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup;x86-store"
        "medium;solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup;x86-store"
        "faster;solid/zstd-15/g1-r0/frame-32MiB/dedup;x86-store"
        "fastest;solid/zstd-3/g1-r0/frame-32MiB/dedup;x86-store")
    list(POP_FRONT case tier recipe mode)
    both("tier-${tier}" "small/all" "${recipe}" auto "tier:${tier}" "${mode}")
    string(JSON packed_tier GET "${packed}" tier)
    if(NOT packed_tier STREQUAL tier)
        message(FATAL_ERROR "tier ${tier}: ${packed}")
    endif()
endforeach()
foreach(case "small;smallest" "middle;smaller" "fast;medium")
    list(POP_FRONT case old new)
    run(2 ignored "${CORE}" pack "tier:${old}" "${root}/small/all" "${root}/old-${old}.sarc")
    if(NOT ignored_err MATCHES "`${new}`" OR EXISTS "${root}/old-${old}.sarc")
        message(FATAL_ERROR "retired tier ${old}: ${ignored_err}")
    endif()
endforeach()

message(STATUS "core pack_tree writes recipe-pack's GEN record and frames byte for byte")
cmake_path(IS_PREFIX WORK "${root}" NORMALIZE owned)
if(NOT owned OR IS_SYMLINK "${root}")
    message(FATAL_ERROR "unexpected cleanup path")
endif()
file(REMOVE_RECURSE "${root}")
