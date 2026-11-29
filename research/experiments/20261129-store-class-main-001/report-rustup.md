283 files, 257,342,222 B; 244 files of at least 4096 B used for the rules

### By KindProbe format

| category | format | files | MiB | LZMA-6 ratio (bytes-weighted) | sample ratio (weighted) | not worth compressing (files) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| unknown | None | 44 | 104.0 | 0.207 | 0.402 | 0 |
| archive | ar | 70 | 91.7 | 0.232 | 0.272 | 0 |
| executable | pe | 16 | 33.6 | 0.294 | 0.496 | 0 |
| executable | macho | 5 | 12.5 | 0.173 | 0.363 | 0 |
| text | txt | 78 | 2.9 | 0.142 | 0.191 | 0 |
| text | yaml | 4 | 0.3 | 0.078 | 0.096 | 0 |
| text | py | 8 | 0.1 | 0.205 | 0.244 | 0 |
| text | xml | 8 | 0.1 | 0.128 | 0.141 | 0 |
| text | jsonnet | 2 | 0.0 | 0.207 | 0.237 | 0 |
| text | sql | 2 | 0.0 | 0.307 | 0.349 | 0 |
| text | md | 4 | 0.0 | 0.400 | 0.417 | 0 |
| data | jsonschema | 1 | 0.0 | 0.151 | 0.179 | 0 |
| text | kdl | 1 | 0.0 | 0.337 | 0.372 | 0 |
| text | cuelang | 1 | 0.0 | 0.333 | 0.367 | 0 |

### Rules (files >= 4 KiB)

Not worth compressing by the ground truth: 0.0 MiB of 245.4 MiB.

| rule | stored MiB | correct (truth) MiB | wrongly stored MiB | bytes lost by storing MiB | LZMA-6 time saved s | incompressible still compressed MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| category | 91.7 | 0.0 | 91.7 | 70.41 | 31.3 | 0.0 |
| sample>=0.95 | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| sample>=0.97 | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| sample>=0.99 | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| formats+sample | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| interior>=0.95 | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| interior>=0.97 | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| interior>=0.99 | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| formats+interior | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| formats only | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |
| formats+interior, not mixed | 0.0 | 0.0 | 0.0 | 0.00 | 0.0 | 0.0 |

LZMA-6 time is single-threaded Python lzma on the measuring machine, scaled to the whole file when only its first FULL_MAX_MIB was compressed; SeedArc's LZMA2-9e is slower still.
