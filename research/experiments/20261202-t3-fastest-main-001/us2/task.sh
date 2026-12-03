#!/usr/bin/env bash
# DEV-069 check (us2): the research tool now reports per-frame stored bytes, first file and phase
# timings (only output; archive bytes unchanged). Source = 8ea3656's tree plus the DEV-069 diff
# (git stash create, not committed).
# 1. GCC 14 Release, full CTest; writer bytes against the MSVC reference (check_bounded_solid,
#    sdk_cross.py).
# 2. Clang 20 ASan + UBSan (C flags too, for the SDK), full CTest except research.solid_recipe,
#    which is run directly with cmake -P: under ASan it needs ~2 400-2 600 s here, past its CTest
#    TIMEOUT property (REF-001-V).
# 3. Clang 20 TSan build of seedarc_append4_study only; recipe-pack --jobs 3 (zstd and LZMA2 SDK,
#    16 MiB frames, several frames, so several workers fill SolidTiming at once) and verify, on a
#    synthetic tree generated here (no user data).
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"; ENV=~/seedarc-env
set -e
sha256sum source.zip sdk_cross.py msvc-reference.json bounded-reference.json > "$R/received.sha256"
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
san_env() {
  ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1:detect_stack_use_after_return=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 "$@"
}
final=0

echo "== gcc release $(date -u +%T)"
cmake -S source -B release -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
  -DBUILD_TESTING=ON "${common[@]}" > "$R/release-configure.log" 2>&1
cmake --build release --parallel 3 > "$R/release-build.log" 2>&1 || { tail -30 "$R/release-build.log"; exit 1; }
echo "release warnings: $(grep -c 'warning:' "$R/release-build.log" || true)"
start=$(date +%s); code=0
ctest --test-dir release --output-on-failure --parallel 1 > "$R/release-ctest.log" 2>&1 || code=$?
tail -3 "$R/release-ctest.log"; echo "release ctest exit $code, $(( $(date +%s) - start )) s"
[ "$code" = 0 ] || final=1
T=release/research/tools/seedarc_append4_study
cmake -DTOOL="$T" -DWORK="$TASK_WORK/bounded-cross" -DREPORT="$R/linux-bounded-hashes.json" \
  -P source/research/tools/check_bounded_solid.cmake > "$R/bounded-cross.log" 2>&1 || final=1
python3 -I -B sdk_cross.py "$T" source/research/tools "$TASK_WORK/sdk-cross" "$R/linux-sdk-hashes.json" > "$R/sdk-cross.log" 2>&1 \
  || { cat "$R/sdk-cross.log"; final=1; }
python3 -I -c 'import json,sys
ok=True
for mine,ref in ((sys.argv[1],sys.argv[2]),(sys.argv[3],sys.argv[4])):
    try:
        a,b=json.load(open(mine)),json.load(open(ref))
    except OSError as e:
        print(e); ok=False; continue
    print(mine.rsplit("/",1)[-1], len(a), "entries:", "match MSVC reference" if a==b else "DIFFER")
    ok&=a==b
sys.exit(not ok)' "$R/linux-bounded-hashes.json" bounded-reference.json "$R/linux-sdk-hashes.json" msvc-reference.json \
  || final=1
sha256sum "$T" > "$R/release-tool.sha256"
rm -rf release bounded-cross sdk-cross

echo "== asan+ubsan $(date -u +%T)"
san='-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer'
cmake -S source -B asan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
  -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20 -DBUILD_TESTING=ON \
  "-DCMAKE_CXX_FLAGS=$san" "-DCMAKE_C_FLAGS=$san" \
  "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=undefined" \
  "${common[@]}" > "$R/asan-configure.log" 2>&1
cmake --build asan --parallel 2 > "$R/asan-build.log" 2>&1 || { tail -30 "$R/asan-build.log"; exit 1; }
echo "asan warnings: $(grep -c 'warning:' "$R/asan-build.log" || true)"
start=$(date +%s); code=0
san_env ctest --test-dir asan --output-on-failure --parallel 1 -E '^research\.solid_recipe$' > "$R/asan-ctest.log" 2>&1 || code=$?
tail -6 "$R/asan-ctest.log"; echo "asan ctest (without solid_recipe) exit $code, $(( $(date +%s) - start )) s"
[ "$code" = 0 ] || final=1
start=$(date +%s); code=0
san_env cmake "-DTOOL=$TASK_WORK/asan/research/tools/seedarc_append4_study" "-DWORK=$TASK_WORK/solid-recipe-check" \
  -P source/research/tools/check_solid_recipe.cmake > "$R/asan-solid-recipe.log" 2>&1 || code=$?
tail -3 "$R/asan-solid-recipe.log"; echo "asan solid_recipe exit $code, $(( $(date +%s) - start )) s"
[ "$code" = 0 ] || final=1
echo "sanitizer reports: $(cat "$R/asan-ctest.log" "$R/asan-solid-recipe.log" | grep -cE 'ERROR: AddressSanitizer|runtime error:|ERROR: LeakSanitizer' || true)"
gzip -9 "$R/asan-ctest.log" "$R/asan-solid-recipe.log"
rm -rf asan solid-recipe-check

echo "== tsan $(date -u +%T)"
tsan='-fsanitize=thread -fno-omit-frame-pointer -g'
cmake -S source -B tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 \
  -DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS=/usr/bin/clang-scan-deps-20 -DBUILD_TESTING=OFF \
  "-DCMAKE_CXX_FLAGS=$tsan" "-DCMAKE_C_FLAGS=$tsan" "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread" \
  "${common[@]}" > "$R/tsan-configure.log" 2>&1
cmake --build tsan --parallel 2 --target seedarc_append4_study > "$R/tsan-build.log" 2>&1 || { tail -30 "$R/tsan-build.log"; exit 1; }
echo "tsan warnings: $(grep -c 'warning:' "$R/tsan-build.log" || true)"
python3 -I - "$TASK_WORK/tree" <<'EOF'
# Synthetic tree: ~70 MB, 600 files of 4 KiB - 512 KiB of word-like text and random bytes, plus
# 60 exact copies (dedup aliases). Deterministic (fixed seed).
import random, sys
from pathlib import Path
rng = random.Random(69)
root = Path(sys.argv[1])
words = [''.join(rng.choice('abcdefghijklmnopqrstuvwxyz') for _ in range(rng.randint(2, 9))) for _ in range(3000)]
made = []
for i in range(600):
    d = root / f'd{i % 23:02d}' / f's{i % 7}'
    d.mkdir(parents=True, exist_ok=True)
    n = rng.randint(4096, 512 * 1024)
    if i % 5 == 0:
        data = rng.randbytes(n)
    else:
        data = ' '.join(rng.choice(words) for _ in range(n // 5)).encode()[:n]
    p = d / f'f{i:04d}.{["txt", "bin", "log", "dat"][i % 4]}'
    p.write_bytes(data)
    made.append(p)
for k in range(60):
    src = made[rng.randrange(len(made))]
    (root / 'copies').mkdir(exist_ok=True)
    (root / 'copies' / f'c{k:02d}_{src.name}').write_bytes(src.read_bytes())
print(sum(p.stat().st_size for p in root.rglob('*') if p.is_file()), 'bytes')
EOF
TT=tsan/research/tools/seedarc_append4_study
code=0
for recipe in solid/zstd-3/g1-r0/frame-16MiB/dedup solid/lzma2-3-sdk/g1-r0/frame-16MiB/dedup; do
  name=$(echo "$recipe" | tr / _)
  TSAN_OPTIONS=halt_on_error=0:second_deadlock_stack=1 "$TT" --jobs 3 recipe-pack seed "$recipe" tree "$name.sadx" \
    > "$R/tsan-$name.out" 2> "$R/tsan-$name.err" || code=$?
  TSAN_OPTIONS=halt_on_error=0 "$TT" verify "$name.sadx" tree >> "$R/tsan-$name.out" 2>> "$R/tsan-$name.err" || code=$?
  python3 -I -c 'import json,sys; r=json.loads(open(sys.argv[1]).readline()); print(sys.argv[2], r["frame_count"], "frames", r["phases"])' \
    "$R/tsan-$name.out" "$recipe" || code=1
  rm -f "$name.sadx"
done
echo "tsan exit $code; reports: $(cat "$R"/tsan-*.err | grep -c 'WARNING: ThreadSanitizer' || true)"
[ "$code" = 0 ] || final=1
rm -rf tsan tree source
echo "== done $(date -u +%T)"
exit $final
