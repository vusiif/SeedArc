#!/usr/bin/env bash
# India: tier-axis-r0 (research/experiments/20261223-tier-axis-main-001).
set -euo pipefail
cd "$TASK_WORK"
# Sent once already, with the task that stopped at the build warnings.
cp "$HOME/long-tasks/20261223T151410Z-cfdca5bc/work/source.zip" .
echo "153aecf51c23bc16141812a4729dc1e6beb8a51c3be1c8b9e8dacff197fd49e7  source.zip" | sha256sum -c
python3 -I -B axis_task.py in1
