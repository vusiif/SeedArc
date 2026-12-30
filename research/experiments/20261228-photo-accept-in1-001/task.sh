#!/usr/bin/env bash
# V2-F6 acceptance on unseen photos (vps-in1, alone): GCC 14 Release of try/photo-egg 205b55f, then photo_accept.py. The user name in the paths is replaced here.
set -euo pipefail
cd "$TASK_WORK"; R=$TASK_RESULTS; PHOTOS=/home/USER/seedarc-data/photo-r1
P=/home/USER/long-tasks/20261123T123105Z-d5596074/work
export PATH="$P/toolchain/usr/bin:$PATH" LD_LIBRARY_PATH="$P/toolchain/usr/lib/x86_64-linux-gnu"
sha256sum -c input.sha256 | tee "$R/received.txt"
cc=$(ls "$P"/toolchain/usr/bin/{gcc-14,x86_64-linux-gnu-gcc-14} 2>/dev/null | head -1 || true); cxx=$(ls "$P"/toolchain/usr/bin/{g++-14,x86_64-linux-gnu-g++-14} 2>/dev/null | head -1 || true)
{ date -u; "$cxx" --version | head -1; cmake --version | head -1; uname -r; lscpu; free -m; } > "$R/machine.txt"
python3 -I -m zipfile -e source.zip source
mkdir sodium-src; tar -xzf jedisct1-libsodium-1.0.22-RELEASE.tar.gz -C sodium-src --strip-components=1; cp sodium.cmake sodium-src/CMakeLists.txt
{ cmake -S sodium-src -B sodium-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$cc" -DCMAKE_INSTALL_PREFIX="$PWD/sodium" -DCMAKE_INSTALL_LIBDIR=lib
  cmake --build sodium-build --parallel 4; cmake --install sodium-build; } > "$R/sodium.log" 2>&1 || { tail -20 "$R/sodium.log"; exit 1; }
{ cmake -S source -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx" "-DCMAKE_PREFIX_PATH=$P/build/vcpkg_installed/x64-linux;$PWD/sodium"
  cmake --build build --parallel 4 --target seedarc; } > "$R/build.log" 2>&1 || { grep -A6 -m5 error "$R/build.log" || tail -20 "$R/build.log"; exit 1; }
echo "built $(date -u +%T), warnings $(grep -c 'warning:' "$R/build.log" || true)"
sleep 20
python3 -I -B photo_accept.py build/cli/seedarc "$PHOTOS" accept "$R" 3 2>&1 | tee "$R/report.txt"
echo "== END"
