#!/usr/bin/env bash
# hk1 (1 vCPU, ~961 MB, shared-mode caps of the derived client): 1. every tier on a small synthetic
# tree (lowmem.py); 2. reader fuzz, solid 43200 s then path 3600 s, then a corpus merge.
# Run 2: run 1 was OOM-killed in the smaller tier (the CLI sized workers by physical memory and
# ignored the 600 MiB cgroup). Binaries built in WSL from 3420fbb plus the uncommitted tier-fix-r1
# change (cgroup-aware memory limit, refusal with exit 5, faster = zstd-15), tree b45f487
# (GCC 15 / Clang 21, -static-libstdc++ -static-libgcc; newest
# glibc symbol 2.38, hk1 has 2.39). Safety limits as DEV-051: 30 s per input, 800 MB RSS, 600 MB
# malloc, 16 KiB inputs; they are hard limits.
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
sha256sum hk1-pkg.tgz lowmem.py gen_mixed.py > "$R/received.sha256"
mkdir pkg art
tar -xzf hk1-pkg.tgz -C pkg || exit 1
sha256sum pkg/bin/* >> "$R/received.sha256"
chmod 755 pkg/bin/*
for b in pkg/bin/*; do echo "== $b"; ldd "$b"; done > "$R/ldd.txt" 2>&1
{ uname -a; ldd --version | head -1; nproc; free -m; } > "$R/machine.txt"
final=0

echo "== low memory $(date -u +%T)"
python3 -I -B lowmem.py pkg/bin/seedarc gen_mixed.py "$TASK_WORK" "$R/lowmem.jsonl" || { echo "lowmem exit $?"; final=1; }

for spec in solid:43200 path:3600; do
  name=${spec%%:*}; seconds=${spec##*:}
  echo "== fuzz $name ${seconds} s from $(date -u +%T)"
  rm -rf "corpus-$name" "min-$name"; mkdir "corpus-$name" "min-$name"
  cp pkg/seeds/$name/* "corpus-$name/"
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
