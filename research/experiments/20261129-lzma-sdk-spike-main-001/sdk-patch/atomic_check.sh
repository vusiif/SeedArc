#!/usr/bin/env bash
# DEV-054 wrap-up step 1: patch a copy of the SDK (atomic stopWriting), rerun TSan on the MT
# paths, and check that a normal build still writes the same bytes on the real 491 MB input.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)  # the experiment directory
OUT=~/dev054-atomic; rm -rf "$OUT" ~/lzma-sdk-seedarc; mkdir -p "$OUT"
cp -r ~/lzma-sdk ~/lzma-sdk-seedarc && chmod -R u+w ~/lzma-sdk-seedarc
python3 -I "$REPO/sdk-patch/apply_stopwriting_atomic.py" ~/lzma-sdk-seedarc
diff -u ~/lzma-sdk/C/LzFindMt.c ~/lzma-sdk-seedarc/C/LzFindMt.c | sed 's/\r$//' > "$OUT/stopwriting-atomic.diff" || true
C=~/lzma-sdk-seedarc/C
LZ=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed/x64-linux
echo "liblzma prefix: $LZ"
build() { # dir cc cxx flags...
  local B=$1 CC=$2 CXX=$3; shift 3
  rm -rf "$B"; mkdir -p "$B"
  for f in Alloc CpuArch LzFind LzFindMt LzFindOpt LzmaEnc Lzma2Enc MtCoder MtDec 7zStream Threads Sha256 Sha256Opt; do
    $CC "$@" -Wall -Wextra -D_REENTRANT -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -pthread -c "$C/$f.c" -o "$B/$f.o" 2>>"$B/warnings.txt"
  done
  $CXX -std=c++23 "$@" -pthread -I"$C" -I"$LZ/include" -c "$REPO/probe/lzma_sdk_probe.cpp" -o "$B/probe.o"
  $CXX "$@" -pthread "$B"/*.o "$LZ/lib/liblzma.a" -o "$B/probe"
}
build "$OUT/tsan" clang clang++ -O1 -g -fsanitize=thread
build "$OUT/rel" gcc g++ -O2 -DNDEBUG
grep -c 'LzFindMt' "$OUT/rel/warnings.txt" "$OUT/tsan/warnings.txt" || true
cd ~/dev054-synth
for mode in "mf2:2 0 1" "block3:2 4194304 3"; do
  for i in 1 2 3; do
    # shellcheck disable=SC2086
    TSAN_OPTIONS=halt_on_error=0 "$OUT/tsan/probe" listr16.txt sdk 9 273 512 8388608 ${mode#*:} > "$OUT/tsan-${mode%%:*}-$i.json" 2> "$OUT/tsan-${mode%%:*}-$i.log" && rc=0 || rc=$?
    echo "tsan ${mode%%:*} run $i: exit $rc output $(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["output_sha256"][:8])' "$OUT/tsan-${mode%%:*}-$i.json")"
  done
done
echo "race reports: $(cat "$OUT"/tsan-*.log | grep -c 'WARNING: ThreadSanitizer' || true)"
D=$((256 << 20))
for tag in "mf2:9 273 512 $D 2 0 1" "b256x3:9 273 512 $D 2 $D 3" "mf1:9 273 512 $D 1 0 1"; do
  # shellcheck disable=SC2086
  /usr/bin/time -v "$OUT/rel/probe" ~/dev054-out/list.txt sdk ${tag#*:} > "$OUT/real-${tag%%:*}.json" 2> "$OUT/real-${tag%%:*}.time"
  echo "real ${tag%%:*}: $(cat "$OUT/real-${tag%%:*}.json")"
done
echo done
