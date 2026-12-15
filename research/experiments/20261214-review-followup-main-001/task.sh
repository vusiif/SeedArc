#!/usr/bin/env bash
# India, 2026-12-14: R15 decode memory and R25 hardening flags after the review
# (research/experiments/20261214-review-followup-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B review_task.py
