# DEV-073 汇总分析（20261216-kindprobe-store-neon-001）

- 运行总数：339，失败/校验未通过：0
- 预登记阈值：E1 字节加权节省 `< 1.0%` 且 E2 混合整包增幅 `<= 0.1%`（`smallest` 仅记录）

## E1：按格式单独压 vs 直接存储（saving% = (store_est - archive) / store_est，负值表示压后变大）

| 分组 | 样本文件 | 样本 MiB | fastest | faster | medium | smaller | smallest | 四档均满足跳过(<1%) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| `compressed:png` | 777 | 128.00 | +1.33% (0.5s) | +2.43% (3.3s) | +3.80% (4.2s) | +5.47% (20.2s) | +5.47% (20.2s) | 否 |
| `compressed:jpeg` | 74 | 128.00 | +1.31% (0.4s) | +1.59% (3.5s) | +1.77% (5.3s) | +1.79% (16.3s) | +1.79% (16.2s) | 否 |
| `compressed:zip` | 74 | 128.00 | +2.18% (0.4s) | +3.25% (3.5s) | +3.69% (4.4s) | +3.77% (18.8s) | +3.77% (22.9s) | 否 |
| `compressed:gzip` | 86 | 128.00 | +7.41% (0.3s) | +8.26% (3.0s) | +9.59% (3.8s) | +9.63% (17.3s) | +9.63% (18.0s) | 否 |
| `compressed:xz` | 40 | 128.00 | +0.06% (0.4s) | +0.06% (1.0s) | +0.07% (3.2s) | +0.07% (14.1s) | +0.07% (13.9s) | 是 |
| `compressed:7z` | 47 | 127.89 | -0.00% (0.4s) | -0.00% (1.1s) | +0.16% (3.7s) | +0.16% (18.9s) | +0.16% (19.9s) | 是 |
| `compressed:mp4` | 14 | 126.83 | +1.42% (0.4s) | +1.60% (1.6s) | +1.63% (3.3s) | +1.66% (14.3s) | +1.66% (14.2s) | 否 |
| `compressed:mp3` | 17 | 126.82 | +0.46% (0.4s) | +0.55% (3.1s) | +0.68% (3.4s) | +0.70% (16.2s) | +0.70% (15.5s) | 是 |
| `compressed:flac` | 3 | 123.62 | +0.03% (0.4s) | +0.05% (1.2s) | +0.05% (3.7s) | +0.05% (15.3s) | +0.05% (14.6s) | 是 |
| `compressed:rar` | 27 | 112.26 | +0.48% (0.4s) | +0.54% (1.5s) | +0.61% (3.5s) | +0.62% (16.5s) | +0.62% (16.4s) | 是 |
| `compressed:ogg` | 47 | 103.19 | +6.88% (0.4s) | +6.98% (4.0s) | +7.48% (4.3s) | +7.46% (13.2s) | +7.46% (13.1s) | 否 |
| `compressed:cab` | 21 | 46.16 | +0.52% (0.2s) | +0.77% (0.9s) | +0.95% (2.4s) | +0.97% (4.1s) | +0.97% (4.1s) | 是 |
| `compressed:gif` | 47 | 40.42 | +1.72% (0.2s) | +2.22% (2.1s) | +2.79% (3.0s) | +2.82% (4.1s) | +2.82% (4.1s) | 否 |
| `compressed:webp` | 1000 | 33.99 | +1.95% (0.3s) | +2.37% (2.3s) | +1.81% (2.8s) | +1.82% (3.1s) | +1.82% (3.1s) | 否 |
| `compressed:woff2` | 69 | 8.15 | +0.10% (0.1s) | +0.27% (0.3s) | +0.53% (0.5s) | +0.53% (0.5s) | +0.53% (0.5s) | 是 |
| `compressed:deb` | 3 | 7.88 | +0.36% (0.1s) | +0.54% (0.2s) | +0.55% (0.5s) | +0.55% (0.5s) | +0.55% (0.5s) | 是 |
| `compressed:zstd` | 14 | 6.02 | -0.00% (0.0s) | -0.00% (0.1s) | +0.02% (0.3s) | +0.02% (0.3s) | +0.02% (0.3s) | 是 |
| `compressed:woff` | 29 | 4.47 | +11.20% (0.0s) | +12.90% (0.3s) | +13.59% (0.3s) | +13.59% (0.3s) | +13.59% (0.3s) | 否 |
| `compressed:crx` | 8 | 4.47 | +3.73% (0.0s) | +4.68% (0.2s) | +5.41% (0.3s) | +5.41% (0.3s) | +5.41% (0.3s) | 否 |
| `compressed:heic` | 3 | 2.88 | +1.08% (0.0s) | +1.12% (0.1s) | +1.28% (0.2s) | +1.28% (0.2s) | +1.28% (0.2s) | 否 |
| `compressed:chm` | 7 | 2.07 | +2.97% (0.0s) | +2.96% (0.1s) | +2.91% (0.1s) | +2.91% (0.1s) | +2.91% (0.1s) | 否 |
| `compressed:bzip2` | 15 | 0.90 | +5.14% (0.0s) | +5.92% (0.1s) | +7.16% (0.1s) | +7.16% (0.1s) | +7.16% (0.1s) | 否 |
| `compressed:bcfks` | 1 | 0.00 | +7.35% (0.0s) | +7.28% (0.0s) | +6.84% (0.0s) | +6.60% (0.0s) | +6.60% (0.0s) | 否 |
| `special:lz4` | 1 | 6079.40 | -0.00% (12.0s) | -0.00% (35.0s) | -0.00% (113.3s) | +0.01% (239.3s) | — | 是 |
| `special:mov` | 1 | 892.86 | +0.02% (2.0s) | +0.02% (5.5s) | +0.02% (18.5s) | +0.02% (66.0s) | +0.02% (190.6s) | 是 |
| `exploratory:lz4_head128m [探索]` | 1 | 128.00 | -0.00% (0.4s) | -0.00% (1.4s) | -0.00% (4.5s) | -0.00% (13.3s) | -0.00% (14.8s) | 是 |
| `control:unknown:<unrecognized>` | 362 | 128.00 | +32.53% (0.6s) | +34.40% (4.3s) | +36.47% (8.6s) | +36.98% (21.8s) | +36.98% (23.8s) | 否 |
| `control:mixed:pe` | 81 | 128.00 | +61.76% (0.4s) | +65.06% (6.6s) | +70.59% (11.0s) | +71.39% (35.7s) | +71.39% (34.3s) | 否 |
| `control:mixed:zip` | 36 | 128.00 | +27.07% (0.5s) | +29.86% (4.9s) | +33.69% (7.2s) | +34.77% (19.8s) | +34.77% (23.6s) | 否 |
| `control:unknown:pdf` | 54 | 128.00 | +12.73% (1.2s) | +13.86% (4.9s) | +14.90% (5.6s) | +15.27% (25.7s) | +15.27% (26.5s) | 否 |
| `control:unknown:psd` | 83 | 127.35 | +46.81% (0.5s) | +61.11% (6.8s) | +66.02% (16.0s) | +69.88% (51.0s) | +69.88% (42.4s) | 否 |
| `control:limited:cfb` | 12 | 121.52 | +8.49% (0.5s) | +9.22% (2.7s) | +10.08% (4.0s) | +10.45% (16.5s) | +10.45% (18.7s) | 否 |
| `control:limited:zip` | 13 | 121.14 | +13.15% (0.6s) | +15.49% (3.8s) | +15.81% (6.6s) | +29.92% (31.8s) | +29.92% (30.8s) | 否 |

## E2：混合固实树（cargo 256 MiB + 交错已压缩文件 C）

| 混合比例 | 档位 | C (MiB) | 混压整包 (MiB) | 分离估算 (MiB) | 体积差 | 满足 <=0.1% | 混压耗时(s) | 仅压T耗时(s) | 省时占比 |
| --- | --- | ---: | ---: | ---: | ---: | :---: | ---: | ---: | ---: |
| mix_05 (6.89%) | `fastest` | 18.9 | 48.04 | 48.10 | +0.105% | 否 | 1.72 | 1.61 | 6.6% |
| mix_05 (6.89%) | `faster` | 18.9 | 42.08 | 42.16 | +0.200% | 否 | 10.94 | 9.23 | 15.6% |
| mix_05 (6.89%) | `medium` | 18.9 | 38.69 | 38.98 | +0.733% | 否 | 22.46 | 21.25 | 5.4% |
| mix_05 (6.89%) | `smaller` | 18.9 | 36.09 | 36.62 | +1.469% | 否 | 93.84 | 95.44 | -1.7% |
| mix_05 (6.89%) | `smallest` | 18.9 | 36.02 | 36.61 | +1.632% | 仅记录 | 98.60 | 92.34 | 6.3% |
| mix_15 (15.89%) | `fastest` | 48.4 | 77.50 | 77.53 | +0.046% | 是 | 1.68 | 1.61 | 4.0% |
| mix_15 (15.89%) | `faster` | 48.4 | 71.39 | 71.60 | +0.298% | 否 | 15.10 | 9.23 | 38.9% |
| mix_15 (15.89%) | `medium` | 48.4 | 67.91 | 68.41 | +0.733% | 否 | 22.79 | 21.25 | 6.7% |
| mix_15 (15.89%) | `smaller` | 48.4 | 65.48 | 66.06 | +0.887% | 否 | 70.45 | 95.44 | -35.5% |
| mix_15 (15.89%) | `smallest` | 48.4 | 65.26 | 66.05 | +1.205% | 仅记录 | 84.58 | 92.34 | -9.2% |
| mix_40 (40.35%) | `fastest` | 173.1 | 198.83 | 202.30 | +1.746% | 否 | 2.18 | 1.61 | 26.3% |
| mix_40 (40.35%) | `faster` | 173.1 | 192.36 | 196.37 | +2.082% | 否 | 12.96 | 9.23 | 28.8% |
| mix_40 (40.35%) | `medium` | 173.1 | 188.52 | 193.18 | +2.472% | 否 | 21.55 | 21.25 | 1.4% |
| mix_40 (40.35%) | `smaller` | 173.1 | 186.09 | 190.82 | +2.543% | 否 | 67.03 | 95.44 | -42.4% |
| mix_40 (40.35%) | `smallest` | 173.1 | 185.77 | 190.81 | +2.716% | 仅记录 | 96.81 | 92.34 | 4.6% |

## Q4 反例（compressed & !limited 在前四档节省 >= 1.0%）

- `compressed:zip` (fastest): 节省 **2.18%** (raw=128.00 MiB)
- `compressed:zip` (faster): 节省 **3.25%** (raw=128.00 MiB)
- `compressed:zip` (medium): 节省 **3.69%** (raw=128.00 MiB)
- `compressed:zip` (smaller): 节省 **3.77%** (raw=128.00 MiB)
- `compressed:gzip` (fastest): 节省 **7.41%** (raw=128.00 MiB)
- `compressed:gzip` (faster): 节省 **8.26%** (raw=128.00 MiB)
- `compressed:gzip` (medium): 节省 **9.59%** (raw=128.00 MiB)
- `compressed:gzip` (smaller): 节省 **9.63%** (raw=128.00 MiB)
- `compressed:png` (fastest): 节省 **1.33%** (raw=128.00 MiB)
- `compressed:png` (faster): 节省 **2.43%** (raw=128.00 MiB)
- `compressed:png` (medium): 节省 **3.80%** (raw=128.00 MiB)
- `compressed:png` (smaller): 节省 **5.47%** (raw=128.00 MiB)
- `compressed:jpeg` (fastest): 节省 **1.31%** (raw=128.00 MiB)
- `compressed:jpeg` (faster): 节省 **1.59%** (raw=128.00 MiB)
- `compressed:jpeg` (medium): 节省 **1.77%** (raw=128.00 MiB)
- `compressed:jpeg` (smaller): 节省 **1.79%** (raw=128.00 MiB)
- `compressed:mp4` (fastest): 节省 **1.42%** (raw=126.83 MiB)
- `compressed:mp4` (faster): 节省 **1.60%** (raw=126.83 MiB)
- `compressed:mp4` (medium): 节省 **1.63%** (raw=126.83 MiB)
- `compressed:mp4` (smaller): 节省 **1.66%** (raw=126.83 MiB)
- `compressed:webp` (fastest): 节省 **1.95%** (raw=33.99 MiB)
- `compressed:webp` (faster): 节省 **2.37%** (raw=33.99 MiB)
- `compressed:webp` (medium): 节省 **1.81%** (raw=33.99 MiB)
- `compressed:webp` (smaller): 节省 **1.82%** (raw=33.99 MiB)
- `compressed:ogg` (fastest): 节省 **6.88%** (raw=103.19 MiB)
- `compressed:ogg` (faster): 节省 **6.98%** (raw=103.19 MiB)
- `compressed:ogg` (medium): 节省 **7.48%** (raw=103.19 MiB)
- `compressed:ogg` (smaller): 节省 **7.46%** (raw=103.19 MiB)
- `compressed:gif` (fastest): 节省 **1.72%** (raw=40.42 MiB)
- `compressed:gif` (faster): 节省 **2.22%** (raw=40.42 MiB)
- `compressed:gif` (medium): 节省 **2.79%** (raw=40.42 MiB)
- `compressed:gif` (smaller): 节省 **2.82%** (raw=40.42 MiB)
- `compressed:woff` (fastest): 节省 **11.20%** (raw=4.47 MiB)
- `compressed:woff` (faster): 节省 **12.90%** (raw=4.47 MiB)
- `compressed:woff` (medium): 节省 **13.59%** (raw=4.47 MiB)
- `compressed:woff` (smaller): 节省 **13.59%** (raw=4.47 MiB)
- `compressed:crx` (fastest): 节省 **3.73%** (raw=4.47 MiB)
- `compressed:crx` (faster): 节省 **4.68%** (raw=4.47 MiB)
- `compressed:crx` (medium): 节省 **5.41%** (raw=4.47 MiB)
- `compressed:crx` (smaller): 节省 **5.41%** (raw=4.47 MiB)
- `compressed:heic` (fastest): 节省 **1.08%** (raw=2.88 MiB)
- `compressed:heic` (faster): 节省 **1.12%** (raw=2.88 MiB)
- `compressed:heic` (medium): 节省 **1.28%** (raw=2.88 MiB)
- `compressed:heic` (smaller): 节省 **1.28%** (raw=2.88 MiB)
- `compressed:chm` (fastest): 节省 **2.97%** (raw=2.07 MiB)
- `compressed:chm` (faster): 节省 **2.96%** (raw=2.07 MiB)
- `compressed:chm` (medium): 节省 **2.91%** (raw=2.07 MiB)
- `compressed:chm` (smaller): 节省 **2.91%** (raw=2.07 MiB)
- `compressed:bzip2` (fastest): 节省 **5.14%** (raw=0.90 MiB)
- `compressed:bzip2` (faster): 节省 **5.92%** (raw=0.90 MiB)
- `compressed:bzip2` (medium): 节省 **7.16%** (raw=0.90 MiB)
- `compressed:bzip2` (smaller): 节省 **7.16%** (raw=0.90 MiB)
- `compressed:bcfks` (fastest): 节省 **7.35%** (raw=0.00 MiB)
- `compressed:bcfks` (faster): 节省 **7.28%** (raw=0.00 MiB)
- `compressed:bcfks` (medium): 节省 **6.84%** (raw=0.00 MiB)
- `compressed:bcfks` (smaller): 节省 **6.60%** (raw=0.00 MiB)
