#!/usr/bin/env bash
set -euo pipefail
cd "$TASK_WORK"
python3 -B lzma_sdk_matrix_task.py
