#!/usr/bin/env bash
# List every distinct UBSan / ASan report site in the patched SDK on the MT and ST paths (recover).
set -uo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)  # the experiment directory
C=${1:-$HOME/lzma-sdk-seedarc/C}; OUT=${2:-$HOME/dev054-ubsan}
LZ=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed/x64-linux
rm -rf "$OUT"; mkdir -p "$OUT/b"
F="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"
for f in Alloc CpuArch LzFind LzFindMt LzFindOpt LzmaEnc Lzma2Enc MtCoder MtDec 7zStream Threads Sha256 Sha256Opt; do
  clang $F -D_REENTRANT -pthread -c "$C/$f.c" -o "$OUT/b/$f.o"
done
clang++ -std=c++23 $F -pthread -I"$C" -I"$LZ/include" -c "$REPO/probe/lzma_sdk_probe.cpp" -o "$OUT/b/probe.o"
clang++ $F -pthread "$OUT"/b/*.o "$LZ/lib/liblzma.a" -o "$OUT/probe"
cd ~/dev054-synth
for mode in "mf1:1 0 1" "mf2:2 0 1" "block3:2 4194304 3" "hc4:1 0 1"; do
  args="sdk 9 273 512 8388608 ${mode#*:}"
  [ "${mode%%:*}" = hc4 ] && args="sdk 1 273 0 8388608 1 0 1"
  # shellcheck disable=SC2086
  UBSAN_OPTIONS=print_stacktrace=0:halt_on_error=0 ASAN_OPTIONS=halt_on_error=0 "$OUT/probe" listr16.txt $args > "$OUT/${mode%%:*}.json" 2> "$OUT/${mode%%:*}.log"
  echo "${mode%%:*}: exit $? $(head -c 150 "$OUT/${mode%%:*}.json")"
done
echo "distinct sites:"
cat "$OUT"/*.log | grep -oE '[A-Za-z0-9_]+\.c:[0-9]+:[0-9]+: runtime error: [a-z ]+' | sort | uniq -c
grep -h 'ERROR: AddressSanitizer' "$OUT"/*.log | sort | uniq -c
