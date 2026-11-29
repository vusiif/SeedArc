#!/usr/bin/env bash
# DEV-055 in WSL: build zstd_probe against the pinned zstd 1.5.7 (vcpkg static library, as
# SeedArc links it) and run each cell as its own process under /usr/bin/time -v.
#   run.sh ZSTD_PREFIX LIST OUT_DIR smoke|full
set -euo pipefail
PREFIX=$1; LIST=$2; OUT=$3; WHAT=$4
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
g++ -std=c++23 -O2 -DNDEBUG -Wall -Wextra -pthread -I"$PREFIX/include" "$HERE/zstd_probe.cpp" "$PREFIX/lib/libzstd.a" \
  -o "$OUT/zstd_probe"
set +o pipefail
{ g++ --version | head -1; nproc; free -b | head -2; sha256sum "$OUT/zstd_probe"; } > "$OUT/environment.txt" 2>&1
set -o pipefail
run() {
  local tag=$1; shift
  echo "== $tag $(date -u +%T)"
  /usr/bin/time -v "$OUT/zstd_probe" "$LIST" "$@" > "$OUT/$tag.json" 2> "$OUT/$tag.time" || { cat "$OUT/$tag.time"; exit 1; }
  cat "$OUT/$tag.json"
  grep -E 'Maximum resident|Percent of CPU' "$OUT/$tag.time"
}
if [ "$WHAT" = smoke ]; then
  run s-st    19 24 0 0 0 -1
  run s-w1    19 24 0 1 4 -1
  run s-w4    19 24 0 4 4 -1
  run s-w8    19 24 0 8 4 -1
  exit 0
fi
# LEVEL WINDOW_LOG LDM WORKERS JOB_MIB OVERLAP_LOG
run z19-w27-st      19 27 0 0  0  -1   # today's recipe shape: single-threaded API, 128 MiB window
run z19-w27-mt1     19 27 0 1  0  -1   # MT API, one worker, default job size
run z19-w27-j64-w1  19 27 0 1  64 -1
run z19-w27-j64-w4  19 27 0 4  64 -1
run z19-w27-j64-w16 19 27 0 16 64 -1
run z19-w27-j32-w16 19 27 0 16 32 -1
run z19-w29-st      19 29 0 0  0  -1   # 512 MiB window: the whole stand-in
run z19-w29-j64-w8  19 29 0 8  64 -1
run z22-w27-j64-w16 22 27 0 16 64 -1
run z22-w29-j64-w8  22 29 0 8  64 -1
echo "== done $(date -u +%T)"
