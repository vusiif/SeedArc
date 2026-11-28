#!/usr/bin/env bash
# DEV-050: the DEV-045 speed matrix (speed_matrix.py, unchanged rules) on WSL (16 threads, 15 GB),
# two full rounds so the laptop's run-to-run noise is visible. Single-thread cells pinned to CPU 0.
set -euo pipefail
W=~/dev050
for round in A B; do
  echo "== round $round $(date -u +%T)"
  for group in "append-r1-dev=$W/data/append-r1-dev" \
               "cargo=$W/data/dup-local-dev-r1/cargo rustup=$W/data/dup-local-dev-r1/rustup all=$W/data/dup-local-dev-r1"; do
    tag=$(echo "$group" | cut -d= -f1)
    rm -rf "$W/work-$round-$tag"
    # shellcheck disable=SC2086
    python3 -I "$W/scripts/speed_matrix.py" --tool "$W/bin/seedarc_append4_study" --work "$W/work-$round-$tag" \
      --out "$W/results-$round" --sevenzip /usr/lib/7zip/7z --xz "$W/bin/xz" --pin-cpu 0 $group \
      > "$W/logs/speed-$round-$tag.log" 2>&1
    rm -rf "$W/work-$round-$tag"
  done
done
echo "== done $(date -u +%T)"
