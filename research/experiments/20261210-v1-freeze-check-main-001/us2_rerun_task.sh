#!/usr/bin/env bash
# v1 freeze check on us2, run 2: research.core_identity only. Run 1 failed that one test in 0.9 s
# because the source zip left out research/experiments/20261204-seed-r4-reference-main-001/
# (msvc-reference.json); every other test passed. Same commit c0ce437, same two builds as run 1:
# GCC 14 Release and Clang 20 ASan + UBSan (Debug). TSan passed in run 1 and is not repeated.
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
test -f source/research/experiments/20261204-seed-r4-reference-main-001/msvc-reference.json
set +e
common=(-G Ninja -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux -DSEEDARC_BUILD_RESEARCH_TOOLS=ON)
clang=(-DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20)
final=0
only='^research\.core_identity$'

echo "== gcc release build $(date -u +%T)"
cmake -S source -B release -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
  -DBUILD_TESTING=ON "${common[@]}" > "$R/release-configure.log" 2>&1
cmake --build release --parallel 3 > "$R/release-build.log" 2>&1 || { tail -30 "$R/release-build.log"; exit 1; }
w=$(grep -c 'warning:' "$R/release-build.log"); echo "release warnings: $w"; [ "$w" = 0 ] || final=1
code=0
ctest --test-dir release --output-on-failure -R "$only" > "$R/release-ctest.log" 2>&1 || code=$?
grep -E 'Test +#' "$R/release-ctest.log"; echo "release core_identity exit $code"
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
code=0
ctest --test-dir asan --output-on-failure -R "$only" > "$R/asan-ctest.log" 2>&1 || code=$?
grep -E 'Test +#' "$R/asan-ctest.log"; echo "asan core_identity exit $code"
[ "$code" = 0 ] || final=1
echo "sanitizer reports: $(grep -cE 'ERROR: AddressSanitizer|runtime error:|ERROR: LeakSanitizer' "$R/asan-ctest.log")"
rm -rf asan source
echo "== done $(date -u +%T) final=$final"
exit $final
