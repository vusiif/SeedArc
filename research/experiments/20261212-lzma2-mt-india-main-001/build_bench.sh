#!/usr/bin/env bash
# Builds lzma2_bench (research/experiments/20261212-lzma2-mt-india-main-001).
#   build_bench.sh SDK_C DEC_DIR LZMA_PREFIX OUT_DIR CC CXX
# SDK_C: the vendored encoder subset (third_party/lzma-sdk/C, with its local patches).
# DEC_DIR: LzmaDec / Lzma2Dec / Lzma2DecMt .c/.h from the same SDK 26.06 archive (unpatched).
# LZMA_PREFIX: the pinned liblzma (include/lzma.h, lib/liblzma.a).
# C flags follow seedarc_lzma_sdk_c in core/CMakeLists.txt, at CMake's Release level (-O3 -DNDEBUG).
set -euo pipefail
sdk=$1; dec=$2; lz=$3; out=$4; cc=$5; cxx=$6
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out/obj"
cflags=(-O3 -DNDEBUG -D_REENTRANT -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -fno-strict-aliasing -I"$dec" -I"$sdk")
for f in 7zStream Alloc CpuArch LzFind LzFindMt LzFindOpt Lzma2Enc LzmaEnc MtCoder MtDec Threads; do
  "$cc" "${cflags[@]}" -c "$sdk/$f.c" -o "$out/obj/$f.o"
done
for f in LzmaDec Lzma2Dec Lzma2DecMt; do
  "$cc" "${cflags[@]}" -c "$dec/$f.c" -o "$out/obj/$f.o"
done
"$cxx" -O3 -DNDEBUG -std=c++23 -Wall -Wextra -I"$dec" -I"$sdk" -I"$lz/include" \
  "$here/lzma2_bench.cpp" "$out"/obj/*.o "$lz/lib/liblzma.a" -lpthread -o "$out/lzma2_bench"
