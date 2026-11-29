#!/usr/bin/env bash
# DEV-054 spike in WSL: build lzma_sdk_probe against the LZMA SDK 26.06 C sources (~/lzma-sdk,
# not in the repository) and the pinned liblzma 5.8.4 (vcpkg, the same static library SeedArc
# links), then run each mode as its own process under /usr/bin/time -v for the peak RSS.
#   run.sh SDK_DIR LIBLZMA_PREFIX TREE OUT_DIR
set -euo pipefail
SDK=$1; PREFIX=$2; TREE=$3; OUT=$4
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
B=$OUT/build; rm -rf "$B"; mkdir -p "$B"
C="$SDK/C"
CFLAGS=(-O2 -DNDEBUG -D_REENTRANT -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE -pthread)
for f in Alloc CpuArch LzFind LzFindMt LzFindOpt LzmaEnc Lzma2Enc MtCoder MtDec 7zStream Threads Sha256 Sha256Opt; do
  gcc "${CFLAGS[@]}" -c "$C/$f.c" -o "$B/$f.o"
done
g++ -std=c++23 -O2 -DNDEBUG -pthread -I"$C" -I"$PREFIX/include" -c "$HERE/lzma_sdk_probe.cpp" -o "$B/probe.o"
g++ -pthread "$B"/*.o "$PREFIX/lib/liblzma.a" -o "$B/lzma_sdk_probe"
set +o pipefail  # head closes the pipe early
{ gcc --version | head -1; g++ --version | head -1; grep -m1 'MY_VERSION ' "$C/7zVersion.h";
  grep -m1 'define LZMA_VERSION_STRING\|LZMA_VERSION_MAJOR' "$PREFIX/include/lzma/version.h"; nproc; free -b | head -2;
  sha256sum "$B/lzma_sdk_probe"; } > "$OUT/environment.txt" 2>&1
set -o pipefail

# The frame stand-in: every regular file of TREE in byte order of its relative path, each distinct
# content once (as a dedup recipe keeps the first copy).
python3 -I - "$TREE" "$OUT/list.txt" <<'PY'
import hashlib, sys
from pathlib import Path
root = Path(sys.argv[1])
seen, names = set(), []
for p in sorted((p for p in root.rglob('*') if p.is_file() and not p.is_symlink()),
                key=lambda p: p.relative_to(root).as_posix().encode()):
    digest = hashlib.sha256(p.read_bytes()).digest()
    if digest not in seen:
        seen.add(digest)
        names.append(str(p))
Path(sys.argv[2]).write_text('\n'.join(names) + '\n')
print(f'{len(names)} distinct files')
PY

D=$((256 << 20))
run() {
  local tag=$1; shift
  echo "== $tag $(date -u +%T)"
  /usr/bin/time -v "$B/lzma_sdk_probe" "$OUT/list.txt" "$@" > "$OUT/$tag.json" 2> "$OUT/$tag.time" || { cat "$OUT/$tag.time"; exit 1; }
  cat "$OUT/$tag.json"
  grep 'Maximum resident' "$OUT/$tag.time"
}
# 1. Baseline: SeedArc's lzma2-9e-dict256MiB on liblzma.
run xz-9e xz 9 1 $D
# 2. LZMA SDK with the 9e search settings of liblzma (BT4, nice 273, depth 512), one solid stream.
run sdk-9e-mf1 sdk 9 273 512 $D 1 0 1
run sdk-9e-mf2 sdk 9 273 512 $D 2 0 1
run sdk-9e-mf2-again sdk 9 273 512 $D 2 0 1
# 3. 7-Zip's own -mx9 search settings (fb 64, mc 16 + fb/2), for where 7z's speed comes from.
run sdk-mx9-mf1 sdk 9 64 48 $D 1 0 1
run sdk-mx9-mf2 sdk 9 64 48 $D 2 0 1
# 4. Block mode: LZMA2 restarts every 256 MiB; are the bytes independent of the block threads?
run sdk-9e-b256-x1 sdk 9 273 512 $D 2 $D 1
run sdk-9e-b256-x2 sdk 9 273 512 $D 2 $D 2
run sdk-9e-b256-x3 sdk 9 273 512 $D 2 $D 3
echo "== done $(date -u +%T)"
