#!/usr/bin/env bash
# India, 2026-12-13: LZMA2 block split timing on whole archives
# (research/experiments/20261213-block-split-archives-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B india_task.py
