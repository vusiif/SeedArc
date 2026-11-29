#!/usr/bin/env bash
# DEV-057 cross-machine bytes: the SDK cells of the India task, written in WSL (Zen 4, gcc 15).
set -euo pipefail
T=~/SeedArc-append/build/ap-gcc-sdk/research/tools/seedarc_append4_study
O=~/dev057-wsl; rm -rf $O; mkdir -p $O
sha256sum $T > $O/tool.sha256
for tree in "append-r1-dev=$HOME/dev050/data/append-r1-dev" "all=$HOME/dev050/data/dup-local-dev-r1"; do
  name=${tree%%=*}; dir=${tree#*=}
  for cell in "sdk-mf2|auto|solid/lzma2-9e/g1-r0/frame-64MiB/dedup" \
              "sdk-mf2|1|solid/lzma2-9e-dict256MiB/g1-r0/frame-whole/dedup" \
              "sdk-mf2-block128MiB-x2|1|solid/lzma2-9e-dict128MiB/g1-r0/frame-whole/dedup"; do
    IFS='|' read -r enc jobs recipe <<< "$cell"
    /usr/bin/time -f '%e s %M KiB' $T --jobs $jobs --lzma2-encoder $enc recipe-pack seed $recipe "$dir" $O/a.sadx > $O/pack.json 2> $O/pack.err
    $T verify $O/a.sadx "$dir" > $O/verify.json
    printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$name" "$enc" "$recipe" "$(stat -c %s $O/a.sadx)" "$(sha256sum $O/a.sadx | cut -d' ' -f1)" "$(tail -1 $O/pack.err)" | tee -a $O/cells.tsv
    rm $O/a.sadx
  done
done
echo done
