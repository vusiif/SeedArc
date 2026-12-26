#!/usr/bin/env bash
# India: zstd-14 on the 13 trees of AXIS-001 (research/experiments/20261226-axis-zstd14-main-001).
set -euo pipefail
cd "$TASK_WORK"
# The source of AXIS-001 (4b67590), still there in a task of that day that was never started.
cp "$HOME/long-tasks/20261223T151905Z-e6ecc7d1/work/source.zip" .
echo "153aecf51c23bc16141812a4729dc1e6beb8a51c3be1c8b9e8dacff197fd49e7  source.zip" | sha256sum -c
python3 -I -B axis_task.py in1
