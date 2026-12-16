#!/usr/bin/env bash
# US (vps-us2), 2026-12-15: Route A parallel pure-byte sweep + cross-CPU anchor verification
# (research/experiments/20261215-ops-route-a-neon-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B route_a_task.py --role us2
