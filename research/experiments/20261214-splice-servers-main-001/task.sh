#!/usr/bin/env bash
# India, 2026-12-14: splice and split on large real archives (research/experiments/20261214-splice-servers-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B splice_task.py
