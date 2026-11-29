#!/usr/bin/env bash
# DEV-054 wrap-up, change 2: patch a copy, rerun the UBSan site census, then compare bytes and speed
# with the change-1-only build on the real 491 MB input (mf2, alternating, two rounds).
set -uo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)  # the experiment directory
OUT=~/dev054-ub; rm -rf "$OUT" ~/lzma-sdk-seedarc2; mkdir -p "$OUT"
cp -r ~/lzma-sdk-seedarc ~/lzma-sdk-seedarc2
python3 -I "$REPO/sdk-patch/apply_ub_fixes.py" ~/lzma-sdk-seedarc2 || exit 1
for f in CpuArch.h LzFindOpt.c; do diff -u ~/lzma-sdk-seedarc/C/$f ~/lzma-sdk-seedarc2/C/$f | sed 's/\r$//'; done > "$OUT/ub-fixes.diff"
sha256sum ~/lzma-sdk-seedarc2/C/CpuArch.h ~/lzma-sdk-seedarc2/C/LzFindOpt.c
bash ~/ubsan-sites.sh ~/lzma-sdk-seedarc2/C "$OUT/ubsan" 2>&1 | tail -8
LZ=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed/x64-linux
build() { # sdk_c out
  mkdir -p "$2"
  for f in Alloc CpuArch LzFind LzFindMt LzFindOpt LzmaEnc Lzma2Enc MtCoder MtDec 7zStream Threads Sha256 Sha256Opt; do
    gcc -O2 -DNDEBUG -Wall -Wextra -fno-strict-aliasing -D_REENTRANT -pthread -c "$1/$f.c" -o "$2/$f.o" 2>> "$2/warnings.txt"
  done
  g++ -std=c++23 -O2 -DNDEBUG -pthread -I"$1" -I"$LZ/include" -c "$REPO/probe/lzma_sdk_probe.cpp" -o "$2/probe.o"
  g++ -pthread "$2"/*.o "$LZ/lib/liblzma.a" -o "$2/probe"
}
build ~/lzma-sdk-seedarc/C "$OUT/p1"; build ~/lzma-sdk-seedarc2/C "$OUT/p2"
wc -c "$OUT"/p1/warnings.txt "$OUT"/p2/warnings.txt
D=$((256 << 20))
for r in 1 2; do
  for v in p1 p2; do
    /usr/bin/time -f '%e' "$OUT/$v/probe" ~/dev054-out/list.txt sdk 9 273 512 $D 2 0 1 > "$OUT/$v-mf2-$r.json" 2> "$OUT/$v-mf2-$r.time"
    echo "$v mf2 round $r: $(tail -1 "$OUT/$v-mf2-$r.time") s $(python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d["output_sha256"][:8], d["liblzma_round_trip"])' "$OUT/$v-mf2-$r.json")"
  done
done
for t in "mf1:9 273 512 $D 1 0 1" "b256x3:9 273 512 $D 2 $D 3"; do
  # shellcheck disable=SC2086
  "$OUT/p2/probe" ~/dev054-out/list.txt sdk ${t#*:} > "$OUT/p2-${t%%:*}.json"
  echo "p2 ${t%%:*}: $(python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d["output_sha256"][:8], d["liblzma_round_trip"], d["encode_ms"])' "$OUT/p2-${t%%:*}.json")"
done
echo done
