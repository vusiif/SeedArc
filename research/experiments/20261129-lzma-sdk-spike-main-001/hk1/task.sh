#!/usr/bin/env bash
# DEV-054 hk1 (Zen 3, 1 vCPU, 961 MB): the us2-built probe binary, cross-machine byte checks.
set -euo pipefail
bash "$TASK_WORK/crosscheck.sh" prebuilt 96:16:1:1 96:16:2:1
