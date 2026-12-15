#!/usr/bin/env bash
# India, 2026-12-15: old (c49fc69) against new (338cb97), all five tiers, ABBA
# (research/experiments/20261214-review-followup-main-001, part 5).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B timing_task.py
