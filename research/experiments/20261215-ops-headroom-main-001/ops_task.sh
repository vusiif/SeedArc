#!/usr/bin/env bash
# India, 2026-12-15: offline-param-search-r0 first round, headroom of the tier rules
# (research/experiments/20261215-ops-headroom-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B ops_task.py
