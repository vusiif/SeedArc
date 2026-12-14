#!/usr/bin/env bash
# hk1, 2026-12-14 (research/experiments/20261214-splice-servers-main-001). Fuzz programs built in
# WSL from main 218a6eb (splice and split, ADR-0020), Clang 21, libFuzzer + ASan + UBSan,
# RelWithDebInfo, -static-libstdc++ -static-libgcc, 0 warnings. The solid target now also splits
# every accepted archive in memory and requires the reader to accept the result with exactly the
# planned index. Seeds: fuzz/corpus/solid, tests/golden/v1-bad, 7 small multi-generation archives
# (append, splice, split, all < 4 KiB) and the minimized rev5 hk1 corpus. solid 36000 s only
# (frame unchanged; path runs on us2). Safety limits as before: 30 s per input, 800 MB RSS,
# 600 MB malloc, 16 KiB inputs; all hard limits.set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
cat "$HOME"/seedarc-data/hk1-pkg-218a6eb/part-* > hk1-pkg.tgz
echo "$(cat pkg.sha256)  hk1-pkg.tgz" | sha256sum -c - > "$R/received.sha256" 2>&1 || { cat "$R/received.sha256"; exit 1; }
mkdir -p pkg art
tar -xzf hk1-pkg.tgz -C pkg || exit 1
sha256sum pkg/bin/* >> "$R/received.sha256"
chmod 755 pkg/bin/*
for b in pkg/bin/*; do echo "== $b"; ldd "$b"; done > "$R/ldd.txt" 2>&1
{ uname -a; ldd --version | head -1; nproc; free -m; } > "$R/machine.txt"
final=0

for spec in solid:36000; do
  name=${spec%%:*}; seconds=${spec##*:}
  echo "== fuzz $name ${seconds} s from $(date -u +%T)"
  rm -rf "corpus-$name" "min-$name"; mkdir "corpus-$name" "min-$name"
  cp pkg/seeds/$name/* "corpus-$name/"
  echo "seeds $name: $(ls "corpus-$name" | wc -l)"
  code=0
  pkg/bin/seedarc_fuzz_$name -max_total_time=$seconds -rss_limit_mb=800 -malloc_limit_mb=600 -max_len=16384 \
    -timeout=30 -print_final_stats=1 -artifact_prefix="$TASK_WORK/art/" "corpus-$name" > "$R/fuzz-$name.log" 2>&1 || code=$?
  echo "fuzz $name exit $code"; [ "$code" = 0 ] || final=1
  grep -E '^#[0-9]+ +(DONE|pulse)' "$R/fuzz-$name.log" | tail -1
  grep -E 'stat::(number_of_executed_units|peak_rss_mb)|ERROR:|runtime error:' "$R/fuzz-$name.log" | head -6
  pkg/bin/seedarc_fuzz_$name -merge=1 -rss_limit_mb=800 -malloc_limit_mb=600 "min-$name" "corpus-$name" \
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
