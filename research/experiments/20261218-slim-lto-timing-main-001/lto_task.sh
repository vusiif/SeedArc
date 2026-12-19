#!/usr/bin/env bash
# India, 2026-12-18: the Linux CLI at 918dcd6 built without (old) and with (new) GCC LTO, all
# five tiers, ABBA (research/experiments/20261218-slim-lto-timing-main-001).
set -euo pipefail
cd "$TASK_WORK"
python3 -I -B lto_task.py
