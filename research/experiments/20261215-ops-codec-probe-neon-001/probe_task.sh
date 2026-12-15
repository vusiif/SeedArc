#!/usr/bin/env bash
# India, 2026-12-15: offline-param-search Route B out-of-space LZMA2 probe
# (research/experiments/20261215-ops-codec-probe-neon-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B probe_task.py
