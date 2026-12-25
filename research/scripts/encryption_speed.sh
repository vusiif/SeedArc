#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Rough speed of the algorithms ADR-0034 considers, with the OpenSSL found on PATH, not libsodium.
# bash encryption_speed.sh > results.txt
set -eu
openssl version
for round in 1 2 3; do
  echo "== round $round"
  for a in chacha20-poly1305 aes-256-gcm; do
    openssl speed -seconds 2 -bytes 65536 -evp "$a" 2>/dev/null | tail -1
  done
  for p in "65536 3 4" "65536 3 1" "262144 3 1" "1048576 3 1"; do
    read -r m t lanes <<< "$p"
    from=$(date +%s%N)
    openssl kdf -keylen 32 -kdfopt pass:test -kdfopt salt:0123456789abcdef -kdfopt "memcost:$m" \
      -kdfopt "iter:$t" -kdfopt "lanes:$lanes" ARGON2ID > /dev/null
    echo "argon2id m=${m}KiB t=$t p=$lanes $((($(date +%s%N) - from) / 1000000)) ms"
  done
done
