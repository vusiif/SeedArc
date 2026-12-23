#!/usr/bin/env bash
# US: tier-axis-r0 (research/experiments/20261223-tier-axis-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B axis_task.py us2
