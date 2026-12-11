#!/usr/bin/env bash
# DES-003 P2 timing on Linux (WSL): extract with decoding x writing threads.
# DATA = dev040 dev-trees.tar.zst, OUT = result file; run after building build/rel.
set -euo pipefail
W=~/p2-test; rm -rf $W; mkdir -p $W; cd $W
zstd -dc --long=27 "$DATA" | tar -x --no-same-owner --wildcards '*/cargo/*' '*/rustup/*'
CLI=~/SeedArc-tune/build/rel/cli/seedarc; B=~/SeedArc-tune/build/rel/research/tools/seedarc_decode_bench
O="$OUT"; : > $O
for tree in cargo rustup; do
  T=$(find $W -maxdepth 3 -type d -name $tree | head -1)
  for tier in fastest medium; do
    a=$W/$tree-$tier.sarc; $CLI compress $T -o $a --tier $tier > /dev/null
    for rep in 1 2 3; do for c in "1 1" "4 1" "1 4" "4 4" "8 8"; do set -- $c
      rm -rf $W/out; mkdir $W/out
      $B extract $a $W/out $1 $2 1 | sed "s/^{/{\"tree\": \"$tree\", \"tier\": \"$tier\", \"round\": $rep, /" >> $O
    done; done
  done
done
cd ~; rm -rf $W; wc -l < $O
