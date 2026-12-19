#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SLIM-003, Linux side: build the gcc-linux-release preset (CLI only) four times from one
# detached worktree, changing only the Release compile / link flags, and print one JSON line per
# configuration (sizes raw and stripped, CTest result, zstd legacy symbols present or not).
# Usage (in WSL): bash run_linux.sh <worktree> ; needs VCPKG_ROOT or ~/vcpkg.
set -u
wt=${1:?worktree}
export VCPKG_ROOT=${VCPKG_ROOT:-$HOME/vcpkg}
cd "$wt" || exit 1
base='-O3 -DNDEBUG'
for cfg in base gc lto gc-lto; do
  bin="build/slim-$cfg"
  cflags=$base; lflags=''
  case $cfg in *gc*) cflags="$base -ffunction-sections -fdata-sections"; lflags='-Wl,--gc-sections';; esac
  ipo=OFF; case $cfg in *lto*) ipo=ON;; esac
  t0=$(date +%s)
  cmake --preset gcc-linux-release -B "$bin" \
    -DCMAKE_CXX_FLAGS_RELEASE="$cflags" -DCMAKE_C_FLAGS_RELEASE="$cflags" \
    -DCMAKE_EXE_LINKER_FLAGS_RELEASE="$lflags" -DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=$ipo \
    > "/tmp/slim-configure-$cfg.log" 2>&1 || { echo "{\"config\":\"$cfg\",\"configure_exit\":1}"; continue; }
  cmake --build "$bin" --parallel > "/tmp/slim-build-$cfg.log" 2>&1
  bexit=$?
  t1=$(date +%s)
  warns=$(grep -c 'warning:' "/tmp/slim-build-$cfg.log")
  ctest --test-dir "$bin" -j 8 --output-on-failure > "/tmp/slim-ctest-$cfg.log" 2>&1
  cexit=$?
  t2=$(date +%s)
  summary=$(grep 'tests passed' "/tmp/slim-ctest-$cfg.log")
  exe="$bin/cli/seedarc"
  raw=$(stat -c %s "$exe"); cp "$exe" "/tmp/slim-$cfg-stripped"; strip "/tmp/slim-$cfg-stripped"
  stripped=$(stat -c %s "/tmp/slim-$cfg-stripped")
  sha=$(sha256sum "/tmp/slim-$cfg-stripped" | cut -c1-64)
  legacy=$(nm "$exe" | grep -c 'ZSTDv0[1-7]')
  text=$(size -A "$exe" | awk '$1==".text"{print $2}')
  printf '{"config":"%s","cflags":"%s","ldflags":"%s","ipo":"%s","build_exit":%d,"build_seconds":%d,"warning_lines":%d,"ctest_exit":%d,"ctest_seconds":%d,"ctest_summary":"%s","seedarc_raw_bytes":%d,"seedarc_stripped_bytes":%d,"stripped_sha256":"%s","text_bytes":%d,"zstd_legacy_symbols":%d,"compiler":"%s"}\n' \
    "$cfg" "$cflags" "$lflags" "$ipo" "$bexit" $((t1-t0)) "$warns" "$cexit" $((t2-t1)) "$summary" \
    "$raw" "$stripped" "$sha" "$text" "$legacy" "$(gcc --version | head -1)"
done
