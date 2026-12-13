#!/usr/bin/env bash
# India, 2026-12-13: encoder-release fix (old 0739678 against new c56790b) and block split
# measurements (research/experiments/20261213-servers-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B india_task.py
