#!/usr/bin/env bash
# perceived-speed-r1 on india (research/experiments/20261210-perceived-speed-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B ps_task.py
