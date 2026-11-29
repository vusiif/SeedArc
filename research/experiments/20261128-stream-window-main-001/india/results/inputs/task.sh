#!/usr/bin/env bash
set -euo pipefail
cd "$TASK_WORK"
python3 -B window_ab_task.py
