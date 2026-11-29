#!/usr/bin/env bash
# DEV-054 timing recheck: the first run put liblzma 9e at 380 s where DEV-050 measured 217 s for
# the same recipe on this laptop. Alternate the three solid modes in a different order, twice,
# with the probe and list built by run.sh, and check that the two-thread mode keeps its bytes.
#   recheck.sh OUT_DIR   (the OUT_DIR of run.sh)
set -euo pipefail
OUT=$1
P=$OUT/build/lzma_sdk_probe
D=$((256 << 20))
for round in 1 2; do
  for mode in "sdk-9e-mf2:sdk 9 273 512 $D 2 0 1" "xz-9e:xz 9 1 $D" "sdk-9e-mf1:sdk 9 273 512 $D 1 0 1"; do
    tag="recheck$round-${mode%%:*}"
    echo "== $tag $(date -u +%T)"
    # shellcheck disable=SC2086
    /usr/bin/time -v "$P" "$OUT/list.txt" ${mode#*:} > "$OUT/$tag.json" 2> "$OUT/$tag.time"
    cat "$OUT/$tag.json"
    grep 'Maximum resident' "$OUT/$tag.time"
  done
done
echo "== done $(date -u +%T)"
