#!/usr/bin/env bash
# us2, 2026-12-14 (research/experiments/20261214-review-followup-main-001). Source = git archive of
# main efdf2fb (all four batches of the 2026-12-14 review). The last live fuzz runs (us2 and hk1,
# 20261214-splice-servers-main-001) were on 218a6eb, before the review changed the readers
# (C1-C3, R1 zstd frame headers, R10-R19).
# 1. Clang 20 Release, full CTest: 0 warnings; golden.v1.reproduce on Clang after the review.
# 2. Native Clang 20 libFuzzer + ASan + UBSan (fuzz targets only), two lanes side by side for
#    28800 s each: solid (inputs up to 128 KiB) and frame (16 KiB; R1 changed the zstd frame
#    header checks). Hard limits: 30 s per input; solid 900 MB RSS / 700 MB malloc, frame
#    400 MB RSS / 300 MB malloc (us2 has 1.9 GiB RAM + 2 GiB swap). path is left out: its rules
#    did not change.
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"; ENV="${HOME:?}/seedarc-env"
set -e
sha256sum source.zip seeds.tgz > "$R/received.sha256"
python3 -I -c 'import zipfile,pathlib
z=zipfile.ZipFile("source.zip")
for e in z.infolist():
    p=pathlib.PurePosixPath(e.filename)
    assert not p.is_absolute() and ".." not in p.parts and "\\" not in e.filename
z.extractall("source")'
mkdir seeds-in; tar -xzf seeds.tgz -C seeds-in
{ clang++-20 --version | head -1; cmake --version | head -1; uname -r; grep -m1 'model name' /proc/cpuinfo;
  grep -c '^processor' /proc/cpuinfo; grep -m1 -o 'avx2' /proc/cpuinfo || echo 'no avx2'; free -m | head -2; } > "$R/toolchain.txt"
set +e
common=(-G Ninja -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux)
clang=(-DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20)
final=0

echo "== clang release build $(date -u +%T)"
cmake -S source -B release -DCMAKE_BUILD_TYPE=Release "${clang[@]}" -DBUILD_TESTING=ON \
  -DSEEDARC_BUILD_RESEARCH_TOOLS=ON "${common[@]}" > "$R/release-configure.log" 2>&1
cmake --build release --parallel 3 > "$R/release-build.log" 2>&1 || { tail -30 "$R/release-build.log"; exit 1; }
w=$(grep -c 'warning:' "$R/release-build.log"); echo "release warnings: $w"; [ "$w" = 0 ] || final=1
start=$(date +%s); code=0
ctest --test-dir release --output-on-failure > "$R/release-ctest.log" 2>&1 || code=$?
tail -3 "$R/release-ctest.log"; echo "release full ctest exit $code, $(( $(date +%s) - start )) s"
grep -E 'Test +#' "$R/release-ctest.log" | grep -E 'Failed|Timeout|\*\*\*' || true
grep -E 'golden\.v1\.' "$R/release-ctest.log" || true
[ "$code" = 0 ] || final=1
gzip -9 "$R/release-ctest.log"
rm -rf release

echo "== fuzz build $(date -u +%T)"
cmake -S source -B fz -DCMAKE_BUILD_TYPE=RelWithDebInfo "${clang[@]}" -DBUILD_TESTING=OFF \
  -DSEEDARC_BUILD_FUZZERS=ON -DSEEDARC_BUILD_RESEARCH_TOOLS=OFF "${common[@]}" > "$R/fuzz-configure.log" 2>&1
cmake --build fz --parallel 3 --target seedarc_fuzz_solid seedarc_fuzz_frame > "$R/fuzz-build.log" 2>&1 \
  || { tail -30 "$R/fuzz-build.log"; exit 1; }
echo "fuzz warnings: $(grep -c 'warning:' "$R/fuzz-build.log")"
rm -rf source

mkdir -p art
run_lane() { # name seconds max_len rss malloc
  local name=$1 seconds=$2 len=$3 rss=$4 mal=$5
  rm -rf "corpus-$name" "min-$name"; mkdir "corpus-$name" "min-$name"
  cp seeds-in/seeds/$name/* "corpus-$name/"
  echo "seeds $name: $(ls "corpus-$name" | wc -l)"
  local code=0
  fz/fuzz/seedarc_fuzz_$name -max_total_time=$seconds -rss_limit_mb=$rss -malloc_limit_mb=$mal -max_len=$len \
    -timeout=30 -print_final_stats=1 -seed=20261215 -artifact_prefix="$TASK_WORK/art/$name-" "corpus-$name" \
    > "$R/fuzz-$name.log" 2>&1 || code=$?
  echo "fuzz $name exit $code"
  grep -E '^#[0-9]+ +(DONE|pulse)' "$R/fuzz-$name.log" | tail -1
  grep -E 'stat::(number_of_executed_units|peak_rss_mb)|ERROR:|runtime error:' "$R/fuzz-$name.log" | head -6
  fz/fuzz/seedarc_fuzz_$name -merge=1 -rss_limit_mb=$rss -malloc_limit_mb=$mal -max_len=$len "min-$name" "corpus-$name" \
    > "$R/merge-$name.log" 2>&1 || echo "merge $name exit $?"
  echo "corpus $name $(ls "corpus-$name" | wc -l), minimized $(ls "min-$name" | wc -l)"
  tar -czf "$R/corpus-min-$name.tar.gz" -C "min-$name" .
  gzip -9 "$R/fuzz-$name.log"
  rm -rf "corpus-$name" "min-$name"
  return $code
}
echo "== fuzz lanes 28800 s from $(date -u +%T)"
run_lane solid 28800 131072 900 700 > "$R/lane-solid.txt" 2>&1 & ps=$!
run_lane frame 28800 16384 400 300 > "$R/lane-frame.txt" 2>&1 & pf=$!
wait $ps || final=1; wait $pf || final=1
cat "$R/lane-solid.txt" "$R/lane-frame.txt"
echo "fuzz artifacts: $(ls art | wc -l)"; cp -r art "$R/fuzz-art"
[ "$(ls art | wc -l)" = 0 ] || final=1
rm -rf fz art seeds-in
echo "== done $(date -u +%T) final=$final"
exit $final
