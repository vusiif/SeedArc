#!/usr/bin/env bash
# DEV-051 long fuzz on hk1 (1 vCPU, 961 MB): seedarc_fuzz_append4 built on us2 from 634c7a3
# (task 20261128T141746Z-1dfb9a56), seeded with the repository corpus plus the DEV-032 minimized
# corpus. Safety limits as DEV-032: 30 s per input, 800 MB RSS, 600 MB malloc, 16 KiB inputs.
set -euo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
sha256sum fuzz-pkg.tgz corpus-min-dev032.tar.gz > "$R/received.sha256"
mkdir pkg corpus art min
tar -xzf fuzz-pkg.tgz -C pkg
sha256sum pkg/seedarc_fuzz_append4 >> "$R/received.sha256"
chmod 755 pkg/seedarc_fuzz_append4
ldd pkg/seedarc_fuzz_append4 > "$R/ldd.txt"
cp pkg/seeds/* corpus/
tar -xzf corpus-min-dev032.tar.gz -C corpus
ls corpus | wc -l > "$R/seed-count.txt"
code=0
pkg/seedarc_fuzz_append4 -max_total_time=36000 -rss_limit_mb=800 -malloc_limit_mb=600 -max_len=16384 -timeout=30 \
  -print_final_stats=1 -artifact_prefix="$TASK_WORK/art/" corpus > "$R/fuzz.log" 2>&1 || code=$?
echo "fuzz exit $code"
cp -r art "$R/"
pkg/seedarc_fuzz_append4 -merge=1 -rss_limit_mb=800 -malloc_limit_mb=600 min corpus > "$R/merge.log" 2>&1 || echo "merge exit $?"
tar -czf "$R/corpus-min.tar.gz" -C min .
echo "corpus $(ls corpus | wc -l) minimized $(ls min | wc -l) artifacts $(ls art | wc -l)"
tail -2 "$R/fuzz.log"
