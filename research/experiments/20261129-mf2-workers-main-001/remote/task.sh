#!/usr/bin/env bash
set -euo pipefail
cd "$TASK_WORK"
python3 -B mf2_workers_task.py
