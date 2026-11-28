#!/usr/bin/env bash
# DEV-051 (us2, Intel Sandy Bridge, no AVX2): native checks of 634c7a3 (DEV-046 slice-by-8 CRC32C,
# DEV-048 streamed recipe-pack): GCC 14 Release full CTest + writer fixture hashes against the
# MSVC/GCC reference; Clang 20 ASan+UBSan full suite (solid_recipe run directly with cmake -P:
# on 3 vCPU it may exceed its 2400 s CTest TIMEOUT property, which --timeout cannot override);
# libFuzzer build of seedarc_fuzz_append4 + 300 s smoke, packaged for the hk1 long run.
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

echo "== gcc release $(date -u +%T)"
cmake -S source -B release -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-14 "${common[@]}" > "$R/release-configure.log" 2>&1
cmake --build release --parallel 2 > "$R/release-build.log" 2>&1 || { tail -30 "$R/release-build.log"; exit 1; }
echo "release warnings: $(grep -ciE 'warning' "$R/release-build.log" || true)"
ctest --test-dir release --output-on-failure --parallel 1 > "$R/release-ctest.log" 2>&1 || { tail -40 "$R/release-ctest.log"; exit 1; }
tail -3 "$R/release-ctest.log"
cmake -DTOOL=release/research/tools/seedarc_append4_study -DWORK="$TASK_WORK/bounded-cross" -DREPORT="$R/linux-cross-hashes.json" \
  -P source/research/tools/check_bounded_solid.cmake > "$R/bounded-cross.log" 2>&1
python3 -I -c 'import json,sys; a,b=(json.load(open(p)) for p in sys.argv[1:]); print("writer fixture hashes", "match reference" if a==b else "DIFFER"); sys.exit(a!=b)' "$R/linux-cross-hashes.json" cross-reference.json
sha256sum release/research/tools/seedarc_append4_study > "$R/release-tool.sha256"
rm -rf release bounded-cross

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

echo "== fuzz build $(date -u +%T)"
cmake -S source -B fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=clang++-20 \
  -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20 -DBUILD_TESTING=OFF \
  -DSEEDARC_BUILD_FUZZERS=ON -DSEEDARC_BUILD_RESEARCH_TOOLS=ON -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux > "$R/fuzz-configure.log" 2>&1
cmake --build fuzz --parallel 2 --target seedarc_fuzz_append4 > "$R/fuzz-build.log" 2>&1 || { tail -30 "$R/fuzz-build.log"; exit 1; }
echo "fuzz warnings: $(grep -c 'warning:' "$R/fuzz-build.log" || true)"
mkdir -p pkg/seeds
cp fuzz/research/tools/seedarc_fuzz_append4 pkg/
cp source/research/tools/fuzz-corpus/append4/* pkg/seeds/
ldd pkg/seedarc_fuzz_append4 > "$R/fuzz-ldd.txt"
mkdir smoke-corpus art; cp pkg/seeds/* smoke-corpus/
pkg/seedarc_fuzz_append4 -max_total_time=300 -rss_limit_mb=800 -malloc_limit_mb=600 -max_len=16384 -timeout=30 \
  -artifact_prefix="$TASK_WORK/art/" smoke-corpus > "$R/fuzz-smoke.log" 2>&1 || echo "smoke exit $?"
tail -1 "$R/fuzz-smoke.log"; echo "smoke artifacts: $(ls art | wc -l)"; cp -r art "$R/fuzz-smoke-art"
tar -czf "$R/fuzz-pkg.tgz" -C pkg .
sha256sum pkg/seedarc_fuzz_append4 "$R/fuzz-pkg.tgz" > "$R/fuzz-pkg.sha256"
echo "== done $(date -u +%T)"
