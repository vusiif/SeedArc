# 20261225-mixed-recipes-neon-001：按文件类型混用配方（含 PPMd7）的理论上限与固定规则评估

- 状态：**运行中（第 2 步印度独占任务 `20261225T121807Z-1c06c837` 正在执行，2026-12-25 12:18:51 UTC 启动）**
- 负责人：V2-F2 Agent（Gemini Neon）；关联 STATUS 任务：`V2-F2`；分支：`try/mixed-recipes`
- 计划来源：[mixed-recipes-r0.md](../../ideas/mixed-recipes-r0.md)
- 起止时间（含时区）：第 1 步本机冒烟 `2026-12-25 19:45 +08:00` 完成（本地提交 `7becfda`）；第 2 步印度任务 `2026-12-25 12:18:51 UTC` 启动，运行中。

## 1. 问题、假设与相关工作

### 1.1 研究问题
1. **Oracle 上限**：在格式 v2 基础容器（`--format sarc2 --front-tables off`）的固实大帧下，若每棵树按固定扩展名表分成五类，且每类都选到最优候选算法/级别，相比最好的单一配方，在时间–体积曲线上最多能好多少？
2. **固定规则**：一条简单的静态规则（“某类固定用某配方”），在留一棵树交叉验证（LOOCV）下能拿到上限的多少，最差一棵树的退化是否可控？
3. **拆类惩罚**：把文件按类拆开后，跨类相似内容被隔断、且拆出的每类各带一份容器头与索引，额外代价有多大？
4. **PPMd7 归因**：把路数不同的 PPMd7（来自仓库已有 `third_party/7zip/C/Ppmd7*`）纳入候选池后，收益究竟来自“多算法混用”，还是来自“单用 PPMd7 本身就更强”？

### 1.2 已有负面证据（背景）
- `DEV-012`（64 KiB 小块按内容选算法）：Oracle 仅比固定 LZMA2-6 小 0.025%。
- `G5`（分组 + 多字典，同算法）：合计小 0–1.5%。
- `DEV-071`（整包选单一配方）：`medium`/`smaller` 限时余量 0.00%，`faster` 仅 1.06% 且留出/交叉验证负收益。

## 2. 预登记实验设计与判定标准（开跑前锁定，运行后不改）

### 2.1 容器、线程与重复口径
- **SeedArc 格式**：全部测量统一使用 `--format sarc2 --front-tables off`，不改变任何产品代码。
  - `index_bytes = trailer_stored_bytes + 76`（32 B 头部 + 内容索引记录与附加记录 + 44 B 尾部）。
  - 报告同时给出两种体积口径：`raw_sum`（直接累加各类完整包大小）与 `adjusted_index`（扣去多出的 `(k - 1)` 份索引/头尾，换算单容器索引开销）。
- **线程与内存**：统一使用 `--jobs auto`。每次记录实际编码线程 `jobs`、`jobs_limited_by`，并显式标记因内存预算导致线程减少的情形（`jobs_reduced_by_memory`）。
- **重复与时间口径**：
  - 第 2 步每个 `(tree, class, method)` 在印度独占模式下至少跑 2 次重复，原始数组全部写入 `.jsonl`（`encode_s`、`decode_s`、`encode_cpu_s`、`decode_cpu_s`）；2 次取较小值、3 次及以上取中位数，并核对重复间归档字节逐字节一致。
  - **双时间曲线**：报告同时给出**墙钟时间**和 **CPU 时间**曲线（避免拆类后尾帧喂不满线程导致墙钟单方面吃亏）。
  - **主判定口径**：仍以**实跑的墙钟时间**为准；若墙钟时间与 CPU 时间的结论相反，须明确写明并交由用户决定。
- **PPMd7 特殊说明**：
  - 独立研究工具 `seedarc_ppmd7_probe` 复用 `third_party/7zip/C/Ppmd7*.c`，与产品保持相同的 32 MiB 固实分帧与整文件去重规则，分 `encode` 与 `verify` 两个独立进程计时并逐字节 `memcmp` 核对。
  - `encode` 过程不含产品 `seedarc compress` 内置的写入期解码自检（该自检由单独的 `verify` 进程完成），报告中明确披露这一口径差异，并将 PPMd7 的解压时间与压缩时间并列列出。
  - PPMd7 无 `.sarc` 容器头和索引，其 `index_bytes` 按同一棵树同一类的 `zstd-3` 归档的 `index_bytes` 估算，并在记录中标记 `index_bytes_estimated: true`。

### 2.2 五类固定划分（冻结于 [mixed_recipes_common.py](../../scripts/mixed_recipes_common.py)）
按相对路径小写扩展名（先匹配复合压缩后缀如 `.tar.gz`，再匹配单扩展名与常见无扩展名源码/文档名）确定性分为五类：
1. `source_text`：源码、脚本、构建文件、HTML/CSS/Markdown/RST/纯文本等。
2. `executable_lib`：可执行程序、动态库、静态库、目标文件、Rust `.rlib`/`.rmeta`、调试符号、字节码等。
3. `structured`：JSON/JSONL、XML、YAML、TOML、CSV/TSV、SQLite/数据库、Parquet/Arrow/Protobuf 等。
4. `other_compressible`：未落入其余四类的其他文件（如无扩展名语料文件）。
5. `compressed`：归档包、Office/EPUB/PDF、已压缩音视频/图像/字体。固定使用 `solid/zstd-3/g1-r0/frame-32MiB/dedup/x86/store` 直接存放，不参与算法竞争。

### 2.3 候选池（冻结）
- **10 个 SeedArc 候选配方**（全带 `/dedup/x86`，不带 `/store`；用于全部 4 个可压类及整树 `all`）：
  - `solid/zstd-3/g1-r0/frame-32MiB/dedup/x86`
  - `solid/zstd-9/g1-r0/frame-32MiB/dedup/x86`
  - `solid/zstd-15/g1-r0/frame-32MiB/dedup/x86`
  - `solid/zstd-19/g1-r0/frame-32MiB/dedup/x86`
  - `solid/zstd-19/g1-r0/frame-256MiB/dedup/x86`
  - `solid/lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86`
  - `solid/lzma2-3-sdk/g1-r0/frame-32MiB/dedup/x86`
  - `solid/lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86`
  - `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86`
  - `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86`
- **5 个现行档位对照**（仅用于整树 `all`，通过 `--tier` 调用）：`smallest`、`smaller`、`medium`、`faster`、`fastest`。
- **2 个 PPMd7 候选**（按类仅用于 `source_text`、`structured`、`other_compressible`；整树 `all` 亦跑一组用于核对单用 PPMd7 表现）：
  - `ppmd7-o6-64MiB/frame-32MiB`
  - `ppmd7-o16-192MiB/frame-32MiB`

### 2.4 停止与通过判定标准（开跑前锁定）
先画出单一配方在整树 `all` 上的 Pareto 曲线。对曲线上的每一点 `(T_single, S_single)`，若混用曲线存在点 `(T_mix, S_mix)` 满足：
- `T_mix <= T_single` 且 `S_mix <= 0.98 * S_single`（同时间小 **≥ 2%**），或
- `S_mix <= S_single` 且 `T_mix <= 0.80 * T_single`（不更大却快 **≥ 20%**），

则记该树达标。带 PPMd 与不带 PPMd 分别报告上限，并单独报告单用 PPMd 在 `all` 上能否赢过非 PPMd 单一配方。

| 判定结果 | 动作 |
| --- | --- |
| Oracle 上限在一半以上（`> 50%`）的树上达不到 | 结论为“**现有算法混用不值得**”：不改格式，F2 与 F7 暂止；数据保留供 F6 等新算法后续重算 |
| Oracle 上限过半达标，但固定规则 LOOCV 达不到 | 不急于改格式，数据交 F7 评估学习式分配 |
| 固定规则 LOOCV 在过半树上达标，且最差一棵树不比最佳单一配方差 > 1% | 进入第 4–5 步，请用户定 X1–X3 并起草 ADR-0036 |

### 2.5 通用记录格式（`schema = 1`）
按 [mixed-recipes-r0.md](../../ideas/mixed-recipes-r0.md#4-记录格式f5f6f7-共用) 逐行输出 `.jsonl`，供 F5、F6、F7 共用。

## 3. 代码、环境与输入

### 3.1 代码与脚本快照（第 1 步）
- Git 基线提交：`fe7021d`（分支 `try/mixed-recipes`，当前有第 1 步新增/修改的研究文件，尚未提交；产品代码 `core/`、`cli/` 零改动）。
- 关键文件与二进制 SHA-256：
  - `research/tools/ppmd7_probe.cpp`: `fb6906b89962d9883cea68ed1aea5c5a0f9006e105a1c1ed2fc4d69b8f569caf`
  - `research/scripts/mixed_recipes_common.py`: `70b1004c48401b7337885c68f13387b2999381c7cfcbe342af96c09a23af26ce`
  - `research/scripts/mixed_recipes_measure.py`: `8b399e2121ba344cba610c4df317f234b2dd20e1cc50d1996c4602973ba8c1d`
  - `research/scripts/mixed_recipes_analyze.py`: `1c9d228adcd5ec03115bf4addc40254ea9205bad557d646cc15cd22e49ca39ab`
  - 本机冒烟用 `seedarc.exe`（来自主目录 `v2` 构建，产品源码同 `b29bbf7`）: `eff9570cb7fdd78c1fdd3b16c476a9c12d079907f7e620fc7954d68de542c1f7`
  - 本机冒烟用 `seedarc_ppmd7_probe.exe`（本工作区 `build/ppmd7-local/`，MSVC Release `/W4 /WX`）: `00ba6b52b27cb21eb467c1dcfa1f0abfb1a463d6cbe6ce0df8dc2e11079cb575`
- 印度服务器 GCC 14 Release 构建（任务 `20261225T121807Z-1c06c837`，基线提交 `7becfda`，`source.zip` 3,375,501 B SHA-256 `2e204b3b8ffd5bec…`，总上传 5,742,944 B 用时 22.821 s）：
  - `seedarc`（GCC 14.2.0 Release + libsodium 1.0.22，1 条构建警告）：`8e6cb1824455f1b98ffb8f7c7057bf2d96a0bef4a2f52c40349788ba759248c4`
  - `seedarc_ppmd7_probe`（GCC 14.2.0 Release `-Wall -Wextra -Wpedantic -Werror`，0 警告）：`ff17b3cf63a86d8c525cf61350201ef38e669e04e180b8488e1eb2b75cc983a9`
  - 本机回执：`.in-tasks/20261225T121807Z-1c06c837.json`（不入库）。

### 3.2 印度服务器只读现状核查（2026-12-25）
- 主机简称：`vps-in1`（4 vCPU，5.8 GiB RAM，1.9 GiB Swap，空闲磁盘 64.74 GiB）。
- 任务占用：**0 个运行中任务**（仅 4 条历史 `unknown-or-not-started` 记录，含保留的工具链目录 `20261123T123105Z-d5596074`，均未触动）。
- 已有数据核对：
  - `dev040` 完整在位，且与 `ops-headroom` 历史哈希一致：
    - `dev-trees.tar.zst`（128 MiB）：`145b30a683de5e478de3a34a63541d2e1a84e3f869bd8779eb2bc9bcbb86e10e`
    - `dev-trees.tar.manifest.tsv`：`a9dbb0a580a75410baf4c171bd5011cf4465274b190faeacc0810205844e8f80`
  - 包含 7 个池：`cargo`（256.00 MiB / 14,888 文件）、`rustup`（245.42 MiB / 283 文件）、`silesia`（70.94 MiB / 5 文件）、`native-bin`（63.97 MiB / 63 文件）、`linux-src`（48.00 MiB / 3,625 文件）、`wiki-text`（47.68 MiB / 50 文件）、`npm`（18.09 MiB / 1,087 文件），可直接构造 **M1–M10**（7 纯池 + `mix-text`、`mix-bin`、`mix-all`）。
  - 服务器上除 `dev040`（及工具链目录中已重复的 `linux-src`/`wiki-text` 副本）外，**没有其他公开语料**。不碰任何 `holdout-*` / `g5-holdout-*`。

### 3.3 M11–M14 混合树与缺失公开数据提案（待用户批准，批准前不下载）
`dev040` 已覆盖源码（C/Rust/JS）、程序与库（PE/ELF/rlib/pdb）和少量 XML/化学库，但**缺少真实数据库/表格（SQLite/CSV/JSONL）、独立文档集（HTML/PDF/EPUB）和已压缩文件混入**。拟申请下载以下 3 份小型公开数据集（合计下载约 50 MiB，均许可清晰），与 `dev040` 已有公开池按不同比例拼出 4 棵 128 MiB 混合树（M11–M14）：

| 编号 | 拟补类别 | 建议公开来源 | 许可证 | 预计体积 | 用途 |
| --- | --- | --- | --- | --- | --- |
| P1 | 文档（HTML 纯文本）+ 已压缩文档（PDF / EPUB） | Python 3 官方文档发行包（`docs.python.org/3/download.html`，HTML zip + PDF/EPUB） | PSF License v2（代码示例 0BSD） | 下载约 30–35 MiB（HTML 解包约 60 MiB + PDF/EPUB 约 18 MiB） | 补充非源码类的 HTML 文档与真实 `.pdf`/`.epub` 已压缩文档 |
| P2 | 表格 / JSON 结构化数据 + 真实 SQLite 数据库 | Our World in Data `owid/energy-data`（GitHub `owid-energy-data.csv` + `owid-energy-data.json`），并确定性导入生成一份带索引的 `.sqlite` 库 | CC BY 4.0（原始第三方统计数据沿用各自来源条款） | 下载约 35–40 MiB（CSV ~8.5 MiB + JSON ~30 MiB，生成 SQLite ~20–30 MiB） | 补充 `structured` 类缺失的真实 CSV/JSON/SQLite B-tree 数据库文件 |
| P3 | 真实大型 TSV 地理表 + SQLite | GeoNames `cities500.zip`（`download.geonames.org/export/dump/cities500.zip`），同样导入生成带索引 `.sqlite` | CC BY 4.0 | 下载约 11 MiB（解包 TSV ~35 MiB，生成 SQLite ~30 MiB） | 补充高重复结构化 TSV 与多表 SQLite，与 P2 组合避免单一数据源偏差 |

拟拼装的 4 棵 128 MiB 混合树（每树文件按 `sha256("mixed-r0:" + 路径)` 确定性抽取，待 P1–P3 批准后写死清单哈希）：
- **M11（`mix-dev-docs`）**：源码 40%（`linux-src`+`cargo`）+ 文档 35%（P1 HTML）+ 结构化 15%（P2 CSV/JSON）+ 已压缩 10%（P1 PDF/EPUB）。
- **M12（`mix-db-heavy`）**：数据库与表格 50%（P2/P3 SQLite + CSV/TSV）+ 源码 20%（`npm`+`cargo`）+ 程序 20%（`native-bin`）+ 已压缩 10%（P1 PDF/EPUB）。
- **M13（`mix-app-bundle`）**：程序 45%（`rustup`+`native-bin`）+ 文档与文本 20%（P1 HTML + `wiki-text`）+ 结构化 15%（P2/P3）+ 已压缩 20%（P1 PDF/EPUB）。
- **M14（`mix-four-way`）**：源码 25% + 程序 25% + 结构化/数据库 25% + 文档与其他 15% + 已压缩 10%。

## 4. 第 1 步复现命令（本机校验与冒烟）

```powershell
# 1. 核对全部 16 个 SeedArc 配方/档位在 sarc2 --front-tables off 下的合法性
python research/scripts/mixed_recipes_measure.py `
  --seedarc ..\SeedArc-v2\build\msvc-vs2026-release\cli\Release\seedarc.exe `
  --check-recipes

# 2. 本机 3 棵合成 5 类树冒烟测试（2 重复）+ 全量分析脚本验证
python research/scripts/mixed_recipes_measure.py `
  --seedarc ..\SeedArc-v2\build\msvc-vs2026-release\cli\Release\seedarc.exe `
  --ppmd-probe build\ppmd7-local\seedarc_ppmd7_probe.exe `
  --smoke --output build\ppmd7-local\smoke.jsonl `
  --run-id 20261225-mixed-recipes-smoke --method-version fe7021d --machine local-win --reps 2

python research/scripts/mixed_recipes_analyze.py `
  build\ppmd7-local\smoke.jsonl `
  --json-out build\ppmd7-local\smoke_summary.json `
  --combos-out build\ppmd7-local\smoke_combos.json
```

## 5. 执行与原始结果

- **第 1 步本机冒烟（2026-12-25，合成小树，仅验证工具链与记录格式，不作性能结论）**：
  - `seedarc_ppmd7_probe.exe`：MSVC Release `/W4 /WX` 0 警告编译通过；`clang-format --dry-run --Werror` 通过；自测覆盖 `order=6/64M` 与 `order=16/192M`、32/1 MiB 分帧、整文件去重别名、单字节损坏拒绝及原文篡改拒绝，全部通过。
  - `--check-recipes`：**16/16** 全部通过（均确认为 `format_version=2`、`front_tables=false`、规范配方文本完全一致、`verify` 退出 0）。
  - `--smoke`：**3 棵树 / 111 行** 全部 `ok=true`（0 失败），经脚本自动核对全部 26 项必填/新增字段（含 `encode_cpu_s`、`decode_cpu_s`、`jobs`、`jobs_limited_by`、`jobs_reduced_by_memory`、`index_bytes`、`encode_peak_mib`、`decode_peak_mib`）无缺失；`mixed_recipes_analyze.py` 全部 8 组切片（`wall`/`cpu` × `raw_sum`/`adjusted_index` × `no_ppmd`/`with_ppmd`）与 `verify-combos` 实跑模式（2/2）均通过。
- **第 2 步印度正式测量（运行中）**：
  - 任务 ID：`20261225T121807Z-1c06c837`（`vps-in1`，独占模式，时限 24 h，磁盘预算 6 GiB，已用工作目录 1.1 GiB）。
  - 已核实进展（2026-12-25 12:24 UTC）：libsodium 1.0.22、`seedarc`、`seedarc_ppmd7_probe`（0 警告）均编译成功；全部 16/16 配方在 Linux 下通过 `describe` + `verify`；`dev040` 与批准的 P1–P3（Python 3.15 官方 HTML + EPUB 文档、OWID Energy CSV + JSON + SQLite、GeoNames `cities500` TSV + SQLite）已准备完毕并建成全部 14 棵树（M1–M14）；已进入 `npm`（第 1/14 棵树），已产出 15 行 `raw.jsonl`，0 失败。待运行完成后征得下载许可取回分析。

## 6. 分析与结论

尚无结论。待第 2 步与第 3 步印度实测完成后，使用 [mixed_recipes_analyze.py](../../scripts/mixed_recipes_analyze.py) 基于原始 `.jsonl` 生成正式报告。

## 7. 独立验证与更正

尚未独立验证。未验证项：Linux GCC 14 编译 `seedarc_ppmd7_probe`、真实大树上内存预算触发线程降级的实测行为、M1–M14 正式测量与第 3 步实跑校验。
