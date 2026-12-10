#!/usr/bin/env bash
# v1 freeze check on hk1 (ADR-0017 implementation step 5, part 2; the user moved the reader fuzz
# from us2 to hk1 on 2026-12-10 so both run at once): libFuzzer + ASan + UBSan on the frozen
# corpora, solid 7200 s then path 600 s (the P8 durations), then a corpus merge.
# Binaries built in WSL from the v1-freeze-prep branch (Clang 21, -static-libstdc++ -static-libgcc,
# newest glibc symbol 2.38; hk1 has 2.39), hashes in record.md. Seeds = fuzz/corpus of that commit.
# Safety limits as DEV-051: 30 s per input, 800 MB RSS, 600 MB malloc, 16 KiB inputs; hard limits.
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
sha256sum hk1-fuzz-pkg.tgz > "$R/received.sha256"
mkdir -p pkg art
tar -xzf hk1-fuzz-pkg.tgz -C pkg || exit 1
sha256sum pkg/bin/* >> "$R/received.sha256"
chmod 755 pkg/bin/*
for b in pkg/bin/*; do echo "== $b"; ldd "$b"; done > "$R/ldd.txt" 2>&1
{ uname -a; ldd --version | head -1; nproc; free -m; } > "$R/machine.txt"
final=0
for spec in solid:7200 path:600; do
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
