#!/usr/bin/env bash
# DEV-054 us2 (Sandy Bridge, no AVX2, 3 vCPU): build the LZMA SDK probe, then cross-machine byte checks.
set -euo pipefail
export LIBLZMA=/home/sc/seedarc-env/installed/x64-linux
bash "$TASK_WORK/crosscheck.sh" build 96:16:1:1 96:16:2:1 96:64:1:1 96:64:2:1 96:16:2:3
