#!/usr/bin/env bash
# India, 2026-12-12: asm LZMA2 decoder and extraction stages (research/experiments/20261212-lzma2-asm-stages-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B stages_task.py
