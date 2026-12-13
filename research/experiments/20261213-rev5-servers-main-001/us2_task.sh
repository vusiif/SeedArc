#!/usr/bin/env bash
# Server check on us2, 2026-12-13 (research/experiments/20261213-rev5-servers-main-001).
# Source = git archive of main fdd0591: seed mapping revision 5, the per-file x86 filter
# (ADR-0019), plus aa4a416 (re-read before extraction) and a3fa647 (block split research switch),
# which no sanitizer run has covered yet. Same steps as servers-1213 us2_task.sh.
# us2: Intel, 2 vCPU, no AVX2, native GCC 14 and Clang 20, ~1.9 GiB RAM.
# 1. GCC 14 Release: 0 warnings; full CTest.
# 2. Clang 20 ASan + UBSan: every product test, the golden tests and research.core_identity.
# 3. Clang 20 TSan: solid.archive, solid.many_files, filesystem.safe_output and the CLI cases that
#    run extract / verify with --jobs (round_trip, tiers, generations, constraints).
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"; ENV="${HOME:?}/seedarc-env"
set -e
sha256sum source.zip > "$R/received.sha256"
python3 -I -c 'import zipfile,pathlib
z=zipfile.ZipFile("source.zip")
for e in z.infolist():
    p=pathlib.PurePosixPath(e.filename)
    assert not p.is_absolute() and ".." not in p.parts and "\\" not in e.filename
z.extractall("source")'
{ g++-14 --version | head -1; clang++-20 --version | head -1; cmake --version | head -1; python3 --version; uname -r;
  grep -m1 'model name' /proc/cpuinfo; grep -c '^processor' /proc/cpuinfo; grep -m1 -o 'avx2' /proc/cpuinfo || echo 'no avx2';
  free -m | head -2; } > "$R/toolchain.txt"
set +e
common=(-G Ninja -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux -DSEEDARC_BUILD_RESEARCH_TOOLS=ON)
clang=(-DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20)
final=0
product='^(core\.|crc32c\.|path\.|codec\.boundary|solid\.|filesystem\.|cli\.|fuzz\.|unicode\.|golden\.)'

echo "== gcc release build $(date -u +%T)"
cmake -S source -B release -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
  -DBUILD_TESTING=ON "${common[@]}" > "$R/release-configure.log" 2>&1
cmake --build release --parallel 3 > "$R/release-build.log" 2>&1 || { tail -30 "$R/release-build.log"; exit 1; }
w=$(grep -c 'warning:' "$R/release-build.log"); echo "release warnings: $w"; [ "$w" = 0 ] || final=1
start=$(date +%s); code=0
ctest --test-dir release --output-on-failure > "$R/release-ctest.log" 2>&1 || code=$?
tail -3 "$R/release-ctest.log"; echo "release full ctest exit $code, $(( $(date +%s) - start )) s"
grep -E 'Test +#' "$R/release-ctest.log" | grep -E 'Failed|Timeout|\*\*\*' || true
[ "$code" = 0 ] || final=1
rm -rf release

echo "== asan+ubsan $(date -u +%T)"
san='-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer'
cmake -S source -B asan -DCMAKE_BUILD_TYPE=Debug "${clang[@]}" -DBUILD_TESTING=ON \
  "-DCMAKE_CXX_FLAGS=$san" "-DCMAKE_C_FLAGS=$san" \
  "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=undefined" \
  "${common[@]}" > "$R/asan-configure.log" 2>&1
cmake --build asan --parallel 2 > "$R/asan-build.log" 2>&1 || { tail -30 "$R/asan-build.log"; exit 1; }
echo "asan warnings: $(grep -c 'warning:' "$R/asan-build.log")"
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1:detect_stack_use_after_return=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
start=$(date +%s); code=0
ctest --test-dir asan --output-on-failure --parallel 1 -R "$product|^research\.core_identity\$" > "$R/asan-ctest.log" 2>&1 || code=$?
tail -3 "$R/asan-ctest.log"; echo "asan ctest exit $code, $(( $(date +%s) - start )) s"
grep -E 'Test +#' "$R/asan-ctest.log" | grep -E 'Failed|Timeout|\*\*\*' || true
[ "$code" = 0 ] || final=1
unset ASAN_OPTIONS UBSAN_OPTIONS
echo "sanitizer reports: $(grep -cE 'ERROR: AddressSanitizer|runtime error:|ERROR: LeakSanitizer' "$R/asan-ctest.log")"
gzip -9 "$R/asan-ctest.log"
rm -rf asan

echo "== tsan $(date -u +%T)"
tsan='-fsanitize=thread -fno-omit-frame-pointer'
cmake -S source -B tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo "${clang[@]}" -DBUILD_TESTING=ON \
  "-DCMAKE_CXX_FLAGS=$tsan" "-DCMAKE_C_FLAGS=$tsan" "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread" \
  "${common[@]}" > "$R/tsan-configure.log" 2>&1
cmake --build tsan --parallel 2 --target seedarc_solid_tests seedarc_safe_output_tests seedarc_cli \
  > "$R/tsan-build.log" 2>&1 || { tail -30 "$R/tsan-build.log"; exit 1; }
echo "tsan warnings: $(grep -c 'warning:' "$R/tsan-build.log")"
code=0
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
  ctest --test-dir tsan --output-on-failure \
  -R '^(solid\.archive|solid\.many_files|filesystem\.safe_output|cli\.round_trip|cli\.tiers|cli\.generations|cli\.constraints)$' \
  > "$R/tsan-ctest.log" 2>&1 || code=$?
grep -E 'Test +#' "$R/tsan-ctest.log"; echo "tsan ctest exit $code"
[ "$code" = 0 ] || final=1
echo "tsan reports: $(grep -c 'WARNING: ThreadSanitizer' "$R/tsan-ctest.log")"
rm -rf tsan source
echo "== done $(date -u +%T) final=$final"
exit $final
