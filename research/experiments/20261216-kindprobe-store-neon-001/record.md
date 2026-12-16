# 20261216-kindprobe-store-neon-001：KindProbe 接入打包前的按格式“压 vs 存”测量（DEV-073）

状态：**已完成**（执行者报告，未经独立复现）
负责人：主 Agent（Gemini 4 Neon）；关联 STATUS 任务：`DEV-073`；起止时间（含时区）：2026-12-16 19:13+08:00 至 20:34+08:00（E4 扫描 23m43s，E1–E3 压缩校验 45m54s）。

## 问题、假设与相关工作

- 问题与设计来源：[kindprobe-store-r0](../../ideas/kindprobe-store-r0.md) §5。
- 背景证据：
  - DEV-056（[20261129-store-class-main-001](../20261129-store-class-main-001/record.md)）在用户 Downloads（102 GiB）上测得逐文件 LZMA-6 下 57% 字节省不到 2%；
  - DEV-072（`0016c81`）将 KindProbe `seedarc-r2`（`ruleset_id = sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c`）导入 `third_party/kindprobe/` 并实现 `core/kind/` 只读 C++23 匹配器（1386/1386 向量通过）；
  - DEV-071 Route A（已合入 `main` `fc86488`，[记录](../20261215-ops-route-a-neon-001/record.md)）显示混入 15% 不可压字节后低级 LZMA2 明显慢于 `zstd-15`，指向先接入 KindProbe 跳过已压缩文件。
- 用户已确认规则（2026-12-16）：
  1. `smallest` 档照旧全试压，不做“跳过”判定，仅记录数据；
  2. 其余四档（`smaller / medium / faster / fastest`）仅考虑跳过 `payload = compressed && limited = false` 的文件；
  3. `unknown / mixed / limited` 照旧压缩。

## 实验设计（预登记，开测前经用户确认，测后未修改）

用户于 2026-12-16 确认以下全部预登记规则（配置文件见 [config.json](config.json)）：

1. **判读阈值（§5.5）**：某格式在某档（`smaller / medium / faster / fastest`）判为“适合跳过” ⇔ **E1 按字节加权节省 < 1.0%** 且 **E2 将已压缩组单独存储不使整包变大超过 0.1%**。`smallest` 档不做跳过判定，仅记录数据。
2. **E4 全量分布扫描**：使用 C++23 只读工具 `seedarc_kind_scan`（直连 `libseedarc` 的 `builtin_ruleset()`）扫描用户授权的本机 `Music`、`Desktop`、`Downloads`（按 `research/local/kindprobe-store/sources.json` 排除私人/公司目录、`SeedArc*` 检出目录及受限后缀/子串，绝不跟随符号链接与重解析点）。
3. **E1 按格式单独压缩**：
   - 常规组（23 种拥有 `0 < size <= 64 MiB` 文件的 `compressed && !limited` 格式 + 7 个 `mixed / unknown / limited` 对照组）：每组总字节上限 **128 MiB**、单文件上限 **64 MiB**、文件数上限 **1,000**；按内容 SHA256 去重（确保 `alias_files == 0`，仅测编解码器压缩而非 `dedup` 别名）；先取最大最多 10 个文件（累计 ≤ 64 MiB），其余按 `sha256("dev073-kindprobe-store-r0:e1:<group>:<path>")` 确定性补足。
   - 两个超大单文件特例格式（本机无 `<= 64 MiB` 样本）：`mov`（892.86 MiB）跑全五档；`lz4`（6,079.40 MiB）跑前四档，另取前 128 MiB 切段 `lz4_head128m` 跑全五档（**明确标注为探索性非整文件切段**）。
   - 存储基准（Store baseline）：对每个常规组构造同名零字节参考树按同档打包，`store_est_bytes = raw_bytes + (zero_archive_bytes - zero_trailer_stored_bytes) + actual_trailer_stored_bytes + (max(1, actual_frames) - 1) * 32`。
4. **E2 混合固实树**：
   - 基准可压树 `T`：`research/local/dup-local-dev-r1/files/cargo`（14,888 文件，268,434,309 B = 256.00 MiB；`seedarc_kind_scan` 核对 `none` 98.37%、`unknown` 1.63%、`compressed` 1 文件 0.004%，去重后 `raw_bytes = 222.3 MiB`，`alias_files = 3,025`）。
   - 压缩文件集合 `C_p`：从 12 种主要 `compressed && !limited` 格式轮询抽取并嵌套（`C_5 ⊂ C_15 ⊂ C_40`），均匀交错硬链接进 `T` 的顶层目录内；实得比例为 **6.89% / 15.89% / 40.35%**（18.94 / 48.37 / 173.14 MiB）。
5. **正确性护栏**：E1、E2 全部 339 次压缩均执行 `seedarc verify` 验证（`compress_exit == 0` 且 `verify_exit == 0`）。
6. **计时口径**：本机 Windows 10 单次墙钟（`--jobs auto`），仅作相对趋势参考；正式计时须在印度主机单独进行。

## 代码、环境与输入

- 基线提交：`a958ca9`（运行期间合入 `param-search` 为 `fc86488`，产品代码 `core/`、`cli/` 零改动）。
- 关键可执行文件（MSVC VS 2026 / cl 14.51.36231，Release x64，vcpkg 静态依赖 zstd 1.5.7 / liblzma 5.8.4）：
  - `seedarc.exe` SHA256：`7070a745505838e09d4ebc62745d7eb79c2e917f48fad370218d3008953f2ed8`
  - `seedarc_kind_scan.exe` SHA256：`d1ac13589a23f0174f42aac9b09e7d967139567800c446fa1b222afe3066f6c8`
  - `seedarc_solid_core_probe.exe` SHA256：`da367dcb4ae51abe5b70e2aea61e9fe85b22b6dedd07fab6a75a184181084ee3`
- 硬件与系统：Windows 10（10.0.19045.0），AMD Ryzen 7 7840H（8C / 16T），32 GiB RAM。
- 产物与输入 SHA256（私有清单仅留被忽略目录 `research/local/kindprobe-store/`，提交文件不含本机路径与文件名）：
  - `sources.json`（本地）：`fa31fbb813d12c80fbe4a64dbd84d184105a6dda31e8ab7b3013e335b6b93dd7`
  - `scan.jsonl`（本地）：`fb711dc830d7ae155daa53f943abca47b0712d48a54fe2f7448b998d0258fbba`
  - [config.json](config.json)：`f22ecf97cb0cfe52be3d3a786012803d6aa334f345c260b1c1eaae20c200f3af`
  - [raw.jsonl](raw.jsonl)：`7c8b43911952568a0815e05c55eca6cd046646cb08ce5bfb6b62e7a0da205bf4`
  - [summary.json](summary.json)：`222ab05d8798f50fa6262d4b81884b3af728599b7bca2ecf2504a0514b6df0c2`

## 复现命令

```powershell
cmake --build build/msvc-sdk --config Release --target seedarc_kind_scan seedarc_cli seedarc_solid_core_probe seedarc_kind_probe_tests --parallel
ctest --test-dir build/msvc-sdk -C Release -R "^(research\.kind_scan|kind\.vectors)$" --output-on-failure -V

python -I -B research/scripts/kindprobe_store_scan.py `
  --scanner build/msvc-sdk/research/tools/Release/seedarc_kind_scan.exe `
  --sources research/local/kindprobe-store/sources.json `
  --out-dir research/local/kindprobe-store

python -I -B research/scripts/kindprobe_store_bench.py `
  --config research/experiments/20261216-kindprobe-store-neon-001/config.json `
  --scan research/local/kindprobe-store/scan.jsonl `
  --sources research/local/kindprobe-store/sources.json `
  --seedarc build/msvc-sdk/cli/Release/seedarc.exe `
  --probe build/msvc-sdk/research/tools/Release/seedarc_solid_core_probe.exe `
  --base-tree research/local/dup-local-dev-r1/files/cargo `
  --work-dir research/local/kindprobe-store `
  --out-dir research/experiments/20261216-kindprobe-store-neon-001

python -I -B research/scripts/kindprobe_store_analyze.py `
  --exp-dir research/experiments/20261216-kindprobe-store-neon-001 `
  --e4-summary research/local/kindprobe-store/e4-summary.json
```

## 执行与原始结果

- **完整性**：E4 扫描 0 错误；E1–E3 共 **339 次打包 + 339 次 `seedarc verify` 全部通过（0 失败）**；全部 E1 常规组 `alias_files == 0`。完整逐项明细见 [raw.jsonl](raw.jsonl)、[sample-summary.json](sample-summary.json) 与 [summary.md](summary.md)。

### 1. E4：本机全量 KindProbe 分布（425,907 文件，309.93 GiB，1,420.47 s，0 错误）

| 决策桶 | 文件数 | 体积 (MiB) | 占总字节 | 代表格式 |
| --- | ---: | ---: | ---: | --- |
| `skip_candidate (compressed & !limited)` | 52,044 | 129,035.4 | **40.66%** | `zip` 31.2G、`rar` 30.6G、`flac` 28.8G、`7z` 8.4G、`lz4` 6.1G、`gzip` 5.8G、`png` 4.8G、`jpeg` 3.4G、`xz` 2.8G、`mov` 2.8G、`mp3` 2.7G、`mp4` 1.2G 等 25 种 |
| `keep_unknown` | 32,701 | 79,743.0 | 25.13% | 未识别 48.1G、`psd` 16.8G、`vmdk` 13.0G、`pdf` 1.2G、`ico` 343M 等 |
| `keep_none` | 333,846 | 55,419.5 | 17.46% | `text` 18.9G、`ttf` 13.4G、`tar` 10.0G、`pe(无overlay)` 3.4G、`zip(stored)` 2.8G、`pak` 2.3G、`elf` 1.7G、`ar` 1.6G |
| `keep_mixed` | 7,268 | 51,543.4 | 16.24% | `iso` 23.8G、`pe(含overlay)` 23.8G、`zip(混合)` 4.0G |
| `keep_limited (unknown, limited)` | 48 | 1,630.2 | 0.51% | `zip` 24 个 1,079M、`cfb` 21 个 551M、`pe` 3 个 0.17M |

### 2. E1：按格式单独压 vs 直接存储摘要（详见 [summary.md](summary.md)）

- **对照组（验证保守保留规则 100% 正确）**：全部 7 个对照组均大幅可压，绝不能跳过：
  - `mixed:pe` **+61.8% ~ +71.4%**、`unknown:psd` **+46.8% ~ +69.9%**、`unknown:<unrecognized>` **+32.5% ~ +37.0%**、`mixed:zip` **+27.1% ~ +34.8%**、`limited:zip` **+13.2% ~ +29.9%**、`unknown:pdf` **+12.7% ~ +15.3%**、`limited:cfb` **+8.5% ~ +10.5%**。
- **`compressed && !limited` 中严格满足四档 `< 1.0%` 的 11 种格式**（占 E4 `compressed` 总字节的 **63.7% / 80.28 GiB**）：
  - `flac` (+0.03% ~ +0.05%)、`7z` (-0.00% ~ +0.16%)、`xz` (+0.06% ~ +0.07%)、`zstd` (-0.00% ~ +0.02%)、`lz4` 6.08 GiB (-0.00% ~ +0.01%，`smaller` 耗时 **239.3 s**，探索性前 128 MiB 切段五档全为 -0.00%)、`mov` 893 MiB (+0.02%，`smaller` **66.0 s** / `smallest` **190.6 s**)、`rar` (+0.48% ~ +0.62%)、`mp3` (+0.46% ~ +0.70%)、`cab` (+0.52% ~ +0.97%)、`woff2` (+0.10% ~ +0.53%)、`deb` (+0.36% ~ +0.55%)。
  - 注：`7z`、`zstd`、`lz4` 在 `fastest`/`faster`（及 `lz4` 在 `medium`）压后略大于 Store（-0.00%）。
- **`compressed && !limited` 中前四档节省 `>= 1.0%` 的 14 种格式（Q4 反例，探索性逐文件 `zstd-3` 归因）**：
  - **跨文件固实匹配主导（单文件本身极难压，同批多文件放同一固实流才省出字节）**：
    - `ogg`：逐文件 `zstd-3` 仅 **0.27%**，固实 `fastest` 跃升至 **6.88%**（`smaller` 7.46%，+6.61% 来自跨文件相似流/标签）；
    - `woff`：逐文件仅 **0.32%**，固实 `fastest` 跃升至 **11.19%**（`smaller` 13.59%，4.5 MiB 字体集跨文件共享）；
    - `png`：逐文件仅 **0.97%**（< 1%），固实随字典增大从 **1.33%**（`fastest`）升至 **5.47%**（`smaller` 128 MiB 字典，777 张 UI/图标 PNG 跨文件匹配）。
  - **单文件低压缩或未压缩段主导**：
    - `gzip`：逐文件即省 **7.32%**（`smaller` **9.63%**；86 文件中有 10 文件 26.5 MiB 单独可压 ≥ 10%，含低级别 deflate / 填充）；
    - `zip`：逐文件 **1.75%**（`smaller` **3.77%**；KindProbe 允许少量 stored 条目 + 未压缩中央目录仍判 `compressed`）；
    - `mp4`：14 文件中 12 个 < 2%，仅 2 个（17 MiB，13.1% / 6.2%）拉高全组至 **1.42% ~ 1.66%**；
    - 其余小幅或小样本反例：`jpeg` (+1.31% ~ +1.79%，多为小图 EXIF/元数据)、`webp` (+1.81% ~ +2.37%，34 MiB / 1000 张小图)、`gif` (+1.72% ~ +2.82%)、`heic` (+1.08% ~ +1.28%)、`chm` (+2.91% ~ +2.97%)、`crx` (+3.73% ~ +5.41%)、`bzip2` (+5.14% ~ +7.16%，0.9 MiB)、`bcfks` (+6.60% ~ +7.35%，1 个 1 KB 文件)。

### 3. E2 & E3：混合固实树与耗时分析

- **整包体积差（[summary.md](summary.md#L44-L62)）**：
  - 按预登记口径（将全部 12 种 `compressed` 混合池 `C` 跳过压缩），仅 `mix_15 fastest`（`+0.046%`）通过 `<= 0.1%` 门槛；其余格为 `+0.105%` ~ `+2.543%`。
  - **归因拆解（探索性验证）**：在 `mix_05`（18.9 MiB）与 `mix_15`（48.4 MiB）上，分离后的实际体积增幅（如 `mix_15 medium +0.50 MiB`）**小于** 按 E1 压缩率估算的 `C` 自身压缩节省（`+0.76 MiB`），说明把高熵文件移出固实帧确实减少了约 `0.2–0.5 MiB` 的窗口挤占损失；混合池最终变大 `0.7%–2.5%`，根因是 `C` 池本身包含了 `gzip`、`ogg`、`png`、`zip` 等反例格式。
- **耗时观察（本机非正式计时）**：
  - 纯/大体积已压缩文件跳过压缩收益极高：`lz4` 6.08 GiB 在 `medium`/`smaller` 耗时 **113.3 s / 239.3 s**、`mov` 893 MiB 在 `medium`/`smaller`/`smallest` 耗时 **18.5 s / 66.0 s / 190.6 s**，跳过可省下绝大多数编码耗时；
  - `cargo` 混合树中出现两个需注意的现象：① `smaller`（256 MiB 帧上限）下 `base` 恰好 1 帧（单线程 95.4 s），混入 `C` 后溢出成 2 帧触发 2 线程并行（67.0–70.5 s），属帧边界并发伪影；② `medium`（8 核并行）下可压帧远慢于不可压帧，因此 `base` 21.25 s 与 `mix_40` 21.55 s 接近，但高占比不可压或大单文件场景仍线性省时。
  - 另观察到对 `cargo`（14,888 文件）单独执行一次 `seedarc_kind_scan` 在本机 Windows 冷缓存下耗时 **42.3 s**，印证了接入时必须复用 `TreeFiles` 单次打开（对小文件一次读完探测+CRC+缓存），不可另起一遍遍历。

## 分析与结论

按 E4 全盘 309.93 GiB（其中 `compressed & !limited` 占 126.01 GiB = 40.66%）加权推算三种接入策略的体积代价与跳过比例（探索性推算，基于 E1 抽样压缩率外推至 E4 全盘）：

| 候选过滤口径 | 跳过体积 (GiB) | 占 `compressed` | 占全盘 310 GiB | `fastest` 体积代价（占跳过 / 占全盘） | `medium` 体积代价 | `smaller` 体积代价 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **策略 1：全部 `compressed && !limited`（25 种，零白名单）** | **126.01** | **100.0%** | **40.66%** | 1.39 GiB (1.10% / **0.45%**) | 2.17 GiB (1.72% / **0.70%**) | 2.28 GiB (1.81% / **0.74%**) |
| 策略 2：排除高节省离群格式（`gzip/woff/bzip2/crx/chm/bcfks`） | 120.37 | 95.5% | 38.84% | 0.97 GiB (0.80% / 0.31%) | 1.63 GiB (1.35% / 0.53%) | 1.74 GiB (1.44% / 0.56%) |
| 策略 3：仅严格 E1 `< 1%` 的 11 种格式 | 80.28 | 63.7% | 25.90% | 0.17 GiB (0.21% / 0.05%) | 0.23 GiB (0.29% / 0.07%) | 0.24 GiB (0.30% / 0.08%) |

**结论与建议（供 ADR-0022 决策）**：
1. **严格按预登记 `< 1.0%` 阈值**：25 种 `compressed && !limited` 格式中有 **11 种严格达标**（占已压缩字节 63.7%），其余 14 种存在 `1.1%–13.6%` 的固实压缩节省（其中 `ogg`/`woff`/`png` 主要源于跨文件固实匹配，`gzip`/`zip` 主要源于单文件内低压缩/未压缩部分）。
2. **全盘工程权衡**：即便直接采用最简洁的策略 1（完全信任 KindProbe 的 `payload == compressed && !limited`，不在 `core/` 硬编码格式黑/白名单），跳过 40.66% 的全盘字节也只带来 **0.45%–0.74%** 的全盘体积代价；且 `smallest` 档照旧全试压，追求极小体积的用户零损失。是否需要排除 `gzip`（占全部代价的 ~25%）或细分档位（如 `smaller` 更保守、`fastest/faster/medium` 跳过全部 `compressed`）交由用户在 [ADR-0022](../../../docs/decisions/0022-mapping-revision-6-kindprobe-store.md) 中拍板。
3. **限制**：仅单台 Windows 主机数据与单次本机计时；部分格式样本量小（`lz4` 1 文件、`mov` 2 文件、`bzip2` 0.9 MiB、`bcfks` 1 文件）；E4 外推假设未抽样文件压缩率与 128 MiB 样本一致。

## 独立验证与更正

尚未独立验证。
