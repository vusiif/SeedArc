#!/usr/bin/env bash
# DES-003 P1 timing: decode-only (seedarc_decode_bench) with 1, 2, 4, 8 threads.
# DATA = dev040 dev-trees.tar.zst (SHA256 145b30a6...), OUT = result file. Run in WSL after building build/rel.
set -euo pipefail
W=~/p1-test; rm -rf $W; mkdir -p $W; cd $W
zstd -dc --long=27 "$DATA" | tar -x --no-same-owner --wildcards '*/cargo/*' '*/rustup/*'
CLI=~/SeedArc-tune/build/rel/cli/seedarc; B=~/SeedArc-tune/build/rel/research/tools/seedarc_decode_bench
O="$OUT"; : > $O
for tree in rustup cargo; do
  T=$(find $W -maxdepth 3 -type d -name $tree | head -1)
  for tier in fastest medium smallest; do
    a=$W/$tree-$tier.sarc; $CLI compress $T -o $a --tier $tier > /dev/null
    $B $a 1 1 > /dev/null
    for rep in 1 2 3; do for j in 1 2 4 8; do $B $a $j 1 | sed "s/^{/{\"tree\": \"$tree\", \"tier\": \"$tier\", \"round\": $rep, /" >> $O; done; done
    rm -f $a
  done
done
cd ~; rm -rf $W; wc -l < $O