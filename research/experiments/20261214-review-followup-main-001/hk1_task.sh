#!/usr/bin/env bash
# hk1, 2026-12-15 (research/experiments/20261214-review-followup-main-001, part 6): the R29 fuzz
# targets x86 and recipe on a server. Programs built in WSL from a clean git archive of main
# 338cb97: Clang 21, libFuzzer + ASan + UBSan, RelWithDebInfo, -static-libstdc++ -static-libgcc,
# debug info stripped. Seeds: repo corpus plus the minimized corpus of the 2.5 h WSL run.
# x86 then recipe, FUZZ_SECONDS each (1 vCPU, so one after the other), each followed by a corpus
# merge. Safety limits, all hard: 30 s per input, 800 MB RSS, 600 MB malloc, max_len as in WSL.
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
SECONDS_EACH=${FUZZ_SECONDS:-18000}
echo "$(cat pkg.sha256)  hk1-pkg.tgz" | sha256sum -c - > "$R/received.sha256" 2>&1 || { cat "$R/received.sha256"; exit 1; }
mkdir -p pkg art
tar -xzf hk1-pkg.tgz -C pkg || exit 1
sha256sum pkg/bin/* >> "$R/received.sha256"
chmod 755 pkg/bin/*
for b in pkg/bin/*; do echo "== $b"; ldd "$b"; done > "$R/ldd.txt" 2>&1
{ uname -a; ldd --version | head -1; nproc; free -m; } > "$R/machine.txt"
final=0

for spec in x86:16384 recipe:256; do
  name=${spec%%:*}; len=${spec##*:}
  echo "== fuzz $name ${SECONDS_EACH} s from $(date -u +%T)"
  rm -rf "corpus-$name" "min-$name"; mkdir "corpus-$name" "min-$name"
  cp pkg/seeds/$name/* "corpus-$name/"
  echo "seeds $name: $(ls "corpus-$name" | wc -l)"
  code=0
  pkg/bin/seedarc_fuzz_$name -max_total_time=$SECONDS_EACH -rss_limit_mb=800 -malloc_limit_mb=600 -max_len=$len \
    -timeout=30 -print_final_stats=1 -seed=20261215 -artifact_prefix="$TASK_WORK/art/$name-" "corpus-$name" \
    > "$R/fuzz-$name.log" 2>&1 || code=$?
  echo "fuzz $name exit $code"; [ "$code" = 0 ] || final=1
  grep -E '^#[0-9]+ +(DONE|pulse)' "$R/fuzz-$name.log" | tail -1
  grep -E 'stat::(number_of_executed_units|peak_rss_mb)|ERROR:|runtime error:' "$R/fuzz-$name.log" | head -6
  pkg/bin/seedarc_fuzz_$name -merge=1 -max_len=$len -rss_limit_mb=800 -malloc_limit_mb=600 "min-$name" "corpus-$name" \
    > "$R/merge-$name.log" 2>&1 || echo "merge $name exit $?"
  echo "corpus $name $(ls "corpus-$name" | wc -l), minimized $(ls "min-$name" | wc -l)"
  tar -czf "$R/corpus-min-$name.tar.gz" -C "min-$name" .
  gzip -9 "$R/fuzz-$name.log"
  rm -rf "corpus-$name" "min-$name"
done
echo "fuzz artifacts: $(ls art | wc -l)"; cp -r art "$R/fuzz-art"
[ "$(ls art | wc -l)" = 0 ] || final=1
rm -rf pkg art
echo "== done $(date -u +%T) final=$final"
exit $final
