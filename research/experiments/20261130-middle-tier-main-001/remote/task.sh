#!/usr/bin/env bash
set -euo pipefail
cd "$TASK_WORK"
python3 -B middle_tier_task.py
