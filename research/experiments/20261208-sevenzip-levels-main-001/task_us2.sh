#!/usr/bin/env bash
# sevenzip-levels-r1 on us2 (research/experiments/20261208-sevenzip-levels-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B sz_task.py us2
