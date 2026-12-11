#!/usr/bin/env bash
# Per-tier verify and extract timing (DES-003 question: how much of extraction is decoding).
# DATA = dev040 dev-trees.tar.zst (SHA256 145b30a6...), OUT = result file. Run in WSL.
set -euo pipefail
W=~/verify-test; rm -rf $W; mkdir -p $W; cd $W
zstd -dc --long=27 "$DATA" | tar -x --no-same-owner --wildcards '*/cargo/*' '*/rustup/*'
CLI=~/SeedArc-tune/build/rel/cli/seedarc
echo "cli $(cd ~/SeedArc-tune && git rev-parse --short HEAD)+A $(sha256sum $CLI | cut -c1-12) nproc $(nproc)"
O="$OUT"; : > $O
for tree in cargo rustup; do
  T=$(find $W -maxdepth 3 -type d -name $tree | head -1)
  for tier in fastest faster medium smaller smallest; do
    a=$W/$tree-$tier.sarc
    $CLI compress $T -o $a --tier $tier > /dev/null
    frames=$($CLI describe $a | grep -o '"frames": *[0-9]*' | head -1 | grep -o '[0-9]*$')
    echo "pack $tree $tier bytes $(stat -c %s $a) frames $frames" | tee -a $O
    $CLI verify $a > /dev/null  # warm cache
    for i in 1 2 3 4 5; do /usr/bin/time -f "verify $tree $tier rep$i wall %e user %U sys %S maxrss_kb %M" $CLI verify $a > /dev/null; done 2>&1 | tee -a $O
    for i in 1 2 3; do rm -rf x; sync; /usr/bin/time -f "extract $tree $tier rep$i wall %e user %U sys %S maxrss_kb %M" $CLI extract $a -o x > /dev/null; done 2>&1 | tee -a $O
    rm -rf x $a
  done
done
cd ~; rm -rf $W