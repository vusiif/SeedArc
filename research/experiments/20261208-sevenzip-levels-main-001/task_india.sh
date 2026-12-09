#!/usr/bin/env bash
# sevenzip-levels-r1 on india (research/experiments/20261208-sevenzip-levels-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B sz_task.py india
