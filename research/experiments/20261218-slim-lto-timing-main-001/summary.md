- {"exit": 0, "kind": "build", "lto_serial_notes": 0, "name": "old", "warnings": 0}
- {"bytes": 4739520, "kind": "binary", "name": "old", "sha256": "d2a6a8ff743696639e2ae1df8153b44d3fe10d4800aecd7bb57313802319483a", "stripped_bytes": 4070656}
  flags: CMAKE_CXX_COMPILER_AR:FILEPATH=/home/sc/long-tasks/20261123T123105Z-d5596074/work/toolchain/usr/bin/gcc-ar-14 | CMAKE_CXX_FLAGS_RELEASE:STRING=-O3 -DNDEBUG | CMAKE_CXX_COMPILER_AR-ADVANCED:INTERNAL=1 | CMAKE_CXX_FLAGS_RELEASE-ADVANCED:INTERNAL=1 |
- {"exit": 0, "kind": "build", "lto_serial_notes": 1, "name": "new", "warnings": 0}
- {"bytes": 4276904, "kind": "binary", "name": "new", "sha256": "87cf995b1b36c39584464aed5015ff55674bd918ef460e4136cde290aae027c1", "stripped_bytes": 3636480}
  flags: CMAKE_CXX_COMPILER_AR:FILEPATH=/home/sc/long-tasks/20261123T123105Z-d5596074/work/toolchain/usr/bin/gcc-ar-14 | CMAKE_CXX_FLAGS_RELEASE:STRING=-O3 -DNDEBUG | CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE:UNINITIALIZED=ON | CMAKE_CXX_COMPILER_AR-ADVANCED:INTERNAL=1 | CMAKE_CXX_FLAGS_RELEASE-ADVANCED:INTERNAL=1 |
- checks: 230/230 passed

| tier | op | old mean (min-max) | new mean (min-max) | diff | peak MB old / new |
| --- | --- | --- | --- | --- | --- |
| smallest | compress | 254.98 (245.29-274.10) | 246.26 (244.42-249.51) | -3.4% | 2700 / 2699 |
| smallest | extract | 6.44 (5.83-7.17) | 6.30 (6.08-6.43) | -2.3% | 531 / 531 |
| smallest | verify | 4.45 (4.21-4.89) | 4.30 (4.20-4.35) | -3.4% | 530 / 530 |
| smaller | compress | 252.73 (237.32-278.42) | 243.49 (242.38-245.36) | -3.7% | 1772 / 1771 |
| smaller | extract | 6.35 (5.90-6.63) | 6.01 (5.84-6.17) | -5.4% | 531 / 531 |
| smaller | verify | 4.23 (4.11-4.38) | 4.23 (4.19-4.32) | +0.1% | 531 / 531 |
| medium | compress | 75.02 (71.31-79.55) | 71.73 (71.11-72.85) | -4.4% | 1515 / 1543 |
| medium | extract | 3.08 (2.96-3.14) | 3.23 (3.07-3.45) | +4.9% | 287 / 318 |
| medium | verify | 1.50 (1.39-1.59) | 1.55 (1.49-1.65) | +3.3% | 268 / 270 |
| faster | compress | 26.91 (25.26-28.86) | 26.46 (26.24-26.66) | -1.7% | 598 / 598 |
| faster | extract | 2.17 (2.07-2.23) | 2.12 (2.04-2.23) | -2.4% | 228 / 230 |
| faster | verify | 0.52 (0.51-0.54) | 0.53 (0.50-0.56) | +2.8% | 164 / 164 |
| fastest | compress | 2.15 (2.02-2.31) | 2.08 (2.00-2.14) | -3.7% | 356 / 357 |
| fastest | extract | 2.07 (2.02-2.11) | 1.99 (1.94-2.05) | -3.8% | 238 / 240 |
| fastest | verify | 0.51 (0.48-0.53) | 0.54 (0.51-0.59) | +6.8% | 171 / 170 |

| tier | cargo bytes | rustup bytes |
| --- | --- | --- |
| smallest | 18481258 | 43651815 |
| smaller | 18503107 | 44218555 |
| medium | 20952020 | 50446882 |
| faster | 24303810 | 62684956 |
| fastest | 30516311 | 72839481 |
