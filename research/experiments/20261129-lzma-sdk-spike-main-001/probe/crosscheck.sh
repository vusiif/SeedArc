#!/usr/bin/env bash
# DEV-054 cross-machine byte check of the LZMA SDK encoder (task script for us2 / hk1).
#   crosscheck.sh build|prebuilt CASES...
# In TASK_WORK: sdk-c.tgz (LZMA SDK 26.06 C sources), lzma_sdk_probe.cpp, gen_input.py, and for
# "prebuilt" the probe binary from the us2 run (probe-pkg.tgz). "build" compiles against
# $LIBLZMA (the pinned liblzma 5.8.4 prefix) and packs the binary for the next machine.
# CASE: MIB:DICT_MIB:MF:COPIES, e.g. 96:16:2:3 = 96 MiB synthetic input, 16 MiB dictionary, match
# finder thread on, three copies at once (load). Every output is compared with the WSL reference.
set -euo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
mode=$1; shift
declare -A INPUT_SHA=([96]=05548cec4d8df2c813e00e48e1a6b8af4a304fdd817dc80191bf222d3c13f193
                      [256]=47823bb1ba4b04b950e7ff3ebc1653f79b7ea9d6393402d6f983172b625b5f8f)
# Reference output SHA-256 per (MiB, dictionary MiB, mf) from WSL (Ryzen 7 7840H, gcc 15.2).
declare -A WANT=([96:16:1]=5b64bffe [96:16:2]=5b64bffe [96:64:1]=e51f5c19 [96:64:2]=e51f5c19
                 [256:256:1]=298d8b3b [256:256:2]=298d8b3b)
{ uname -m; nproc; grep -m1 'model name' /proc/cpuinfo; grep -m1 -o -w 'avx2' /proc/cpuinfo || echo 'no avx2';
  grep MemTotal /proc/meminfo; python3 --version; } > "$R/machine.txt" 2>&1
sha256sum ./*.tgz ./*.cpp ./*.py > "$R/received.sha256"
P=$TASK_WORK/probe
if [ "$mode" = build ]; then
  mkdir sdk; tar -xzf sdk-c.tgz -C sdk
  B=$TASK_WORK/obj; mkdir "$B"
  for f in Alloc CpuArch LzFind LzFindMt LzFindOpt LzmaEnc Lzma2Enc MtCoder MtDec 7zStream Threads Sha256 Sha256Opt; do
    gcc-14 -O2 -DNDEBUG -D_REENTRANT -pthread -c "sdk/C/$f.c" -o "$B/$f.o"
  done
  g++-14 -std=c++23 -O2 -DNDEBUG -Wall -Wextra -pthread -Isdk/C -I"$LIBLZMA/include" -c lzma_sdk_probe.cpp -o "$B/probe.o" \
    > "$R/probe-build.log" 2>&1
  g++-14 -pthread -static-libstdc++ -static-libgcc "$B"/*.o "$LIBLZMA/lib/liblzma.a" -o "$P"
  { gcc-14 --version | head -1; } > "$R/compiler.txt" 2>&1 || true
  mkdir pkg; cp "$P" pkg/; tar -czf "$R/probe-pkg.tgz" -C pkg .
else
  mkdir pkg; tar -xzf probe-pkg.tgz -C pkg; cp pkg/probe "$P"
fi
chmod 755 "$P"
sha256sum "$P" > "$R/probe.sha256"
ldd "$P" > "$R/probe-ldd.txt" 2>&1 || true
T=(); [ -x /usr/bin/time ] && T=(/usr/bin/time -v)  # peak RSS only where GNU time exists
fails=0
for c in "$@"; do
  IFS=: read -r mib dict mf copies <<< "$c"
  in=$TASK_WORK/in$mib.bin
  if [ ! -f "$in" ]; then
    got=$(python3 -I gen_input.py "$mib" "$in")
    echo "input $mib MiB: $got" | tee -a "$R/summary.txt"
    [ "$got" = "${INPUT_SHA[$mib]}" ] || { echo "INPUT DIFFERS for $mib MiB" | tee -a "$R/summary.txt"; exit 1; }
    echo "$in" > "$TASK_WORK/list$mib.txt"
  fi
  for i in $(seq 1 "$copies"); do
    "${T[@]}" "$P" "$TASK_WORK/list$mib.txt" sdk 9 273 512 $((dict << 20)) "$mf" 0 1 \
      > "$R/case-$c-$i.json" 2> "$R/case-$c-$i.time" &
  done
  wait
  for i in $(seq 1 "$copies"); do
    sha=$(python3 -I -c 'import json,sys; j=json.load(open(sys.argv[1])); print(j["output_sha256"][:8], j["liblzma_round_trip"], j["encode_ms"])' "$R/case-$c-$i.json")
    want=${WANT[$mib:$dict:$mf]}
    verdict=$([ "${sha%% *}" = "$want" ] && echo same || echo DIFFERENT)
    [ "$verdict" = same ] || fails=$((fails + 1))
    echo "case $c copy $i: $sha (reference $want) $verdict" | tee -a "$R/summary.txt"
  done
  rm -f "$TASK_WORK"/out.*
done
rm -f "$TASK_WORK"/in*.bin
echo "different from reference: $fails" | tee -a "$R/summary.txt"
