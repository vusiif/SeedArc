#!/usr/bin/env bash
# India, 2026-12-12: REV-002 4.1 pack time and memory, old (81513d2) against new (0739678)
# (research/experiments/20261212-rev002-servers-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B enc_task.py
