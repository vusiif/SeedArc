#!/usr/bin/env bash
# India (vps-in1), 2026-12-15: Route A timed core grid + feature extraction
# (research/experiments/20261215-ops-route-a-neon-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B route_a_task.py --role in1
