48 runs

### all, 32MiB frames (18), 4 workers — archives identical: yes

| variant | window | wall s per round | median s | vs mem | peak MiB | window wait s (median) |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| mem | — | 87.1 / 89.1 / 89.1 | 89.1 | +0.0% | 2,199 | — |
| w-jobs | 4 | 112.2 / 113.3 / 113.4 | 113.3 | +27.2% | 1,395 | 69.6 |
| w-2x | 8 | 90.5 / 85.7 / 88.8 | 88.8 | -0.3% | 1,398 | 0.0 |
| w-all | 18 | 88.8 / 89.5 / 88.2 | 88.8 | -0.3% | 1,415 | 0.0 |

### cargo, 32MiB frames (9), 4 workers — archives identical: yes

| variant | window | wall s per round | median s | vs mem | peak MiB | window wait s (median) |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| mem | — | 48.2 / 48.4 / 47.2 | 48.2 | +0.0% | 1,665 | — |
| w-jobs | 4 | 52.1 / 54.8 / 55.5 | 54.8 | +13.5% | 1,382 | 52.1 |
| w-2x | 8 | 46.3 / 47.4 / 46.8 | 46.8 | -2.9% | 1,387 | 0.0 |
| w-all | 9 | 49.7 / 47.1 / 44.6 | 47.1 | -2.3% | 1,391 | 0.0 |

### all, 64MiB frames (9), 3 workers — archives identical: yes

| variant | window | wall s per round | median s | vs mem | peak MiB | window wait s (median) |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| mem | — | 122.4 / 117.1 / 122.0 | 122.0 | +0.0% | 2,608 | — |
| w-jobs | 3 | 120.4 / 116.7 / 123.9 | 120.4 | -1.3% | 1,861 | 0.4 |
| w-2x | 6 | 116.1 / 117.7 / 123.3 | 117.7 | -3.6% | 1,878 | 0.0 |
| w-all | 9 | 117.3 / 116.9 / 119.6 | 117.3 | -3.9% | 1,870 | 0.0 |

### append-r1-dev, 64MiB frames (4), 3 workers — archives identical: yes

| variant | window | wall s per round | median s | vs mem | peak MiB | window wait s (median) |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| mem | — | 114.7 / 114.8 / 109.1 | 114.7 | +0.0% | 2,049 | — |
| w-jobs | 3 | 141.7 / 138.8 / 136.4 | 138.8 | +21.0% | 1,369 | 24.6 |
| w-2x | 4 | 125.0 / 110.9 / 114.4 | 114.4 | -0.2% | 1,817 | 0.0 |
| w-all | 4 | 126.4 / 112.9 / 123.1 | 123.1 | +7.4% | 1,818 | 0.0 |

