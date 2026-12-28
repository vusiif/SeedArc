#!/usr/bin/env bash
set -euo pipefail
cd "$TASK_WORK"
chmod +x bin/*
sha256sum bin/* ./*.py ./*.json > "$TASK_RESULTS/inputs.txt"
{ date -u; uname -r; lscpu; free -m; } > "$TASK_RESULTS/machine.txt"
python3 -I -B repack_photos.py fetch commons-jpeg-r0.json photos
cp commons-jpeg-r0.json "$TASK_RESULTS/fetched.json"
python3 -I -B repack_timing.py run photos bin "$TASK_RESULTS" --rounds 3
python3 -I -B repack_timing.py report "$TASK_RESULTS" | tee "$TASK_RESULTS/report.txt"
date -u >> "$TASK_RESULTS/machine.txt"
