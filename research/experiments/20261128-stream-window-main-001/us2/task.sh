#!/usr/bin/env bash
# DEV-052 (us2): Clang 20 ASan+UBSan full suite of the --stream-window research knob (wip commit
# 732ff458 on top of 46570bc), solid_recipe run directly with cmake -P (its CTest TIMEOUT property is
# shorter than an ASan run on 3 vCPU).
set -euo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"; ENV=/home/sc/seedarc-env
python3 -I -c 'import zipfile,pathlib
z=zipfile.ZipFile("source.zip")
for e in z.infolist():
    p=pathlib.PurePosixPath(e.filename)
    assert not p.is_absolute() and ".." not in p.parts and "\\" not in e.filename
z.extractall("source")'
{ g++-14 --version | head -1; clang++-20 --version | head -1; cmake --version | head -1; ninja --version;
  git -C $ENV/vcpkg rev-parse HEAD; grep -E '^(Package|Version|Port-Version|Architecture):' $ENV/installed/vcpkg/status; } > "$R/toolchain.txt"
cp /proc/cpuinfo "$R/cpuinfo.txt"; cp /proc/meminfo "$R/meminfo.txt"
common=(-G Ninja -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux -DSEEDARC_BUILD_RESEARCH_TOOLS=ON -DBUILD_TESTING=ON)

echo "== clang asan+ubsan $(date -u +%T)"
cmake -S source -B asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++-20 \
  -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20 \
  "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
  "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=undefined" \
  -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux -DSEEDARC_BUILD_RESEARCH_TOOLS=ON -DBUILD_TESTING=ON > "$R/asan-configure.log" 2>&1
cmake --build asan --parallel 2 > "$R/asan-build.log" 2>&1 || { tail -30 "$R/asan-build.log"; exit 1; }
echo "asan warnings: $(grep -ciE 'warning' "$R/asan-build.log" || true)"
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1:detect_stack_use_after_return=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
ctest --test-dir asan --output-on-failure --parallel 1 -E '^research\.solid_recipe$' > "$R/asan-ctest.log" 2>&1 || { tail -60 "$R/asan-ctest.log"; exit 1; }
tail -3 "$R/asan-ctest.log"
start=$(date +%s)
cmake -DTOOL="$TASK_WORK/asan/research/tools/seedarc_append4_study" -DWORK="$TASK_WORK/asan-solid-recipe" \
  -P source/research/tools/check_solid_recipe.cmake > "$R/asan-solid-recipe.log" 2>&1 || { tail -40 "$R/asan-solid-recipe.log"; exit 1; }
echo "asan solid_recipe (direct) passed in $(( $(date +%s) - start )) s"
echo "sanitizer reports: $(cat "$R/asan-ctest.log" "$R/asan-solid-recipe.log" | grep -cE 'ERROR: AddressSanitizer|runtime error:|ERROR: LeakSanitizer' || true)"
rm -rf asan asan-solid-recipe

echo "== done $(date -u +%T)"
