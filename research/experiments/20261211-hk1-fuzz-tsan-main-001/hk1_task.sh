#!/usr/bin/env bash
# hk1, 2026-12-11 (user: "跑 fuzz 加 TSan"): the reader changes of FIX-001, FIX-002 and DES-001
# under libFuzzer + ASan + UBSan, and REF-003 / FIX-001 under ThreadSanitizer.
# Programs built in WSL from 914bc33 (Clang 21, -static-libstdc++ -static-libgcc), hashes in
# record.md. 1. TSan: filesystem.safe_output, solid.archive, solid.many_files (the CTest commands,
# run directly), each with a hard 3600 s limit. 2. Fuzz: solid 7200 s, then path 1800 s, then a
# corpus merge. Fuzz safety limits as the v1 freeze check: 30 s per input, 800 MB RSS, 600 MB
# malloc, 16 KiB inputs; all hard limits.
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
# The package came up as pieces over parallel streams (user, 2026-12-11: try multi-stream first)
# into ~/seedarc-data/hk1-pkg-20261211; join them and check the hash pinned at launch.
cat "$HOME"/seedarc-data/hk1-pkg-20261211/part-* > hk1-pkg.tgz
echo "$(cat pkg.sha256)  hk1-pkg.tgz" | sha256sum -c - > "$R/received.sha256" 2>&1 || { cat "$R/received.sha256"; exit 1; }
mkdir -p pkg art
tar -xzf hk1-pkg.tgz -C pkg || exit 1
sha256sum pkg/bin/* >> "$R/received.sha256"
chmod 755 pkg/bin/*
for b in pkg/bin/*; do echo "== $b"; ldd "$b"; done > "$R/ldd.txt" 2>&1
{ uname -a; ldd --version | head -1; nproc; free -m; } > "$R/machine.txt"
final=0

export TSAN_OPTIONS="halt_on_error=1 second_deadlock_stack=1"
for spec in "safe_output:seedarc_safe_output_tests sandbox" "solid_archive:seedarc_solid_tests solid-work" \
            "solid_many_files:seedarc_solid_tests solid-many many"; do
  name=${spec%%:*}; set -- ${spec#*:}
  bin=$1; dir=$2; shift 2
  mkdir -p "$dir"
  echo "== tsan $name from $(date -u +%T)"
  code=0
  timeout 3600 "pkg/bin/$bin" "$TASK_WORK/$dir" "$@" > "$R/tsan-$name.log" 2>&1 || code=$?
  echo "tsan $name exit $code, reports $(grep -c 'WARNING: ThreadSanitizer' "$R/tsan-$name.log")"
  [ "$code" = 0 ] || final=1
  rm -rf "$dir"
done

for spec in solid:7200 path:1800; do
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
