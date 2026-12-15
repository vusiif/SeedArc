#!/usr/bin/env bash
# India, 2026-12-14: splice generation limit after the descriptor fix
# (research/experiments/20261214-review-followup-main-001, part 2).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B limit_task.py
