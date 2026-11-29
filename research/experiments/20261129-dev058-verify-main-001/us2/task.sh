#!/usr/bin/env bash
# DEV-059 (us2): verification of 4627f6b (DEV-058, ADR-0012 recipe encoder field with the vendored
# LZMA SDK). GCC 14 Release full CTest; writer bytes against the MSVC reference (check_bounded_solid
# and sdk_cross.py: SDK recipes, liblzma controls, frame workers, recipe-append); libFuzzer build of
# seedarc_fuzz_append4 (now linked with the SDK) + 3600 s run on the committed corpus, the DEV-051
# minimised corpus and three small SDK-recipe archives.
set -euo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"; ENV=/home/sc/seedarc-env
sha256sum source.zip corpus-min.tar.gz sdk_cross.py msvc-reference.json bounded-reference.json extra-seeds/* > "$R/received.sha256"
python3 -I -c 'import zipfile,pathlib
z=zipfile.ZipFile("source.zip")
for e in z.infolist():
    p=pathlib.PurePosixPath(e.filename)
    assert not p.is_absolute() and ".." not in p.parts and "\\" not in e.filename
z.extractall("source")'
{ g++-14 --version | head -1; gcc-14 --version | head -1; clang++-20 --version | head -1; clang-20 --version | head -1
  cmake --version | head -1; ninja --version; python3 --version
  git -C $ENV/vcpkg rev-parse HEAD; grep -E '^(Package|Version|Port-Version|Architecture):' $ENV/installed/vcpkg/status; } > "$R/toolchain.txt"
grep -m1 'model name' /proc/cpuinfo > "$R/cpu.txt"; nproc >> "$R/cpu.txt"; grep -E 'MemTotal|SwapTotal' /proc/meminfo >> "$R/cpu.txt"
common=(-G Ninja -DCMAKE_PREFIX_PATH=$ENV/installed/x64-linux -DSEEDARC_BUILD_RESEARCH_TOOLS=ON)

echo "== gcc release $(date -u +%T)"
cmake -S source -B release -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
  -DBUILD_TESTING=ON "${common[@]}" > "$R/release-configure.log" 2>&1
cmake --build release --parallel 3 > "$R/release-build.log" 2>&1 || { tail -30 "$R/release-build.log"; exit 1; }
echo "release warnings: $(grep -ciE 'warning' "$R/release-build.log" || true)"
start=$(date +%s)
ctest --test-dir release --output-on-failure --parallel 1 > "$R/release-ctest.log" 2>&1 || { tail -40 "$R/release-ctest.log"; exit 1; }
tail -3 "$R/release-ctest.log"; echo "release ctest $(( $(date +%s) - start )) s"
T=release/research/tools/seedarc_append4_study
cmake -DTOOL="$T" -DWORK="$TASK_WORK/bounded-cross" -DREPORT="$R/linux-bounded-hashes.json" \
  -P source/research/tools/check_bounded_solid.cmake > "$R/bounded-cross.log" 2>&1
python3 -I -B sdk_cross.py "$T" source/research/tools "$TASK_WORK/sdk-cross" "$R/linux-sdk-hashes.json" > "$R/sdk-cross.log" 2>&1 \
  || { cat "$R/sdk-cross.log"; exit 1; }
python3 -I -c 'import json,sys
ok=True
for mine,ref in ((sys.argv[1],sys.argv[2]),(sys.argv[3],sys.argv[4])):
    a,b=json.load(open(mine)),json.load(open(ref))
    print(mine.rsplit("/",1)[-1], len(a), "entries:", "match MSVC reference" if a==b else "DIFFER")
    ok&=a==b
sys.exit(not ok)' "$R/linux-bounded-hashes.json" bounded-reference.json "$R/linux-sdk-hashes.json" msvc-reference.json
sha256sum "$T" > "$R/release-tool.sha256"
rm -rf release bounded-cross sdk-cross

echo "== fuzz build $(date -u +%T)"
cmake -S source -B fuzz -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
  -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20 -DBUILD_TESTING=OFF \
  -DSEEDARC_BUILD_FUZZERS=ON "${common[@]}" > "$R/fuzz-configure.log" 2>&1
cmake --build fuzz --parallel 3 --target seedarc_fuzz_append4 > "$R/fuzz-build.log" 2>&1 || { tail -30 "$R/fuzz-build.log"; exit 1; }
echo "fuzz warnings: $(grep -c 'warning:' "$R/fuzz-build.log" || true)"
F=fuzz/research/tools/seedarc_fuzz_append4
sha256sum "$F" > "$R/fuzz-binary.sha256"; ldd "$F" > "$R/fuzz-ldd.txt"
mkdir corpus art min-seeds
cp source/research/tools/fuzz-corpus/append4/* corpus/
tar -xzf corpus-min.tar.gz -C min-seeds
find min-seeds -type f -exec cp {} corpus/ \;
cp extra-seeds/* corpus/
echo "seeds: $(ls corpus | wc -l)" | tee "$R/seed-count.txt"
"$F" -max_total_time=3600 -rss_limit_mb=1024 -malloc_limit_mb=800 -max_len=16384 -timeout=30 -print_final_stats=1 \
  -artifact_prefix="$TASK_WORK/art/" corpus > "$R/fuzz.log" 2>&1 || echo "fuzz exit $?"
grep -E '^#[0-9]+ +(DONE|pulse)' "$R/fuzz.log" | tail -2 || true
grep -E 'stat::|ERROR:|runtime error:' "$R/fuzz.log" | head -20 || true
echo "fuzz artifacts: $(ls art | wc -l)"; cp -r art "$R/fuzz-art"
gzip -9 "$R/fuzz.log"
echo "== done $(date -u +%T)"
