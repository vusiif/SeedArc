#!/usr/bin/env bash
# India, 2026-12-12: LZMA2 block threads and decoders (research/experiments/20261212-lzma2-mt-india-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B lzma2_task.py
