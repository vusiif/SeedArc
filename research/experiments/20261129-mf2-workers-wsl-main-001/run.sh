#!/usr/bin/env bash
# DEV-061: SDK mf2 frame-worker sweep on the laptop's WSL2 (16 threads), DEV-050's copy of the
# DEV-040 "all" tree, GCC Release build of 5a8d3c8 (~/SeedArc-append/build/ad-gcc).
# usage: run.sh REPO (the Windows checkout as seen from WSL, for the sweep script)
set -euo pipefail
REPO=$1
W=~/dev061
rm -rf "$W/work"
mkdir -p "$W"
python3 -I -B "$REPO/research/scripts/mf2_workers_sweep.py" \
  --tool ~/SeedArc-append/build/ad-gcc/research/tools/seedarc_append4_study \
  --tree ~/dev050/data/dup-local-dev-r1 --work "$W/work" --out "$W/results" \
  --recipe solid/lzma2-9e-sdk/g1-r0/frame-16MiB/dedup \
  --recipe solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup \
  --jobs 1,2,3,4,6,8,10,12,14,16 --rounds 2
