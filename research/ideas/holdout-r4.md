# holdout-r4：离线参数搜索学习式选种规则的一次性独立留出验收计划（盲选草案）

- 日期：2026-12-15
- 起草：搜索 Agent（Gemini 4 Neon），任务 DEV-071，分支 `param-search`
- 状态：**盲选草案（起草于 Route A `20261215-ops-route-a-neon-001` 运行期间、未查看任何 Route A 实测数据之前）**。尚未拉取语料、尚未建库、尚未运行任何压缩测量。待 Route A 产出候选规则、在已退役本地集完成零上传漂移核对并**冻结唯一规则表**后，再执行 `holdout_r4.py --build` 锁定精确 commit SHA 与清单，且**仅正式评估一次**。
- 上游依据：
  - 路线规划：[offline-param-search-r0.md](offline-param-search-r0.md) §5、[offline-param-search-r2-route-a.md](offline-param-search-r2-route-a.md) §5；
  - 历史留出范式：[holdout-r1.md](../datasets/holdout-r1.md)、[holdout-r2.md](../datasets/holdout-r2.md)、[holdout-r3.md](../datasets/holdout-r3.md)、[g5-holdout-r1.md](../datasets/g5-holdout-r1.md)（均已退役，本集必须与上述全部集合及开发集 100% 不相交）。

## 1. 为什么必须在看到 Route A 结果前盲选 `holdout-r4`

1. **避免信息泄漏**：Route A 正在 `vps-in1` 与 `vps-us2` 上对 30 棵研究树扫描 `faster` / `medium` / `smaller` 的时间–体积前沿与不可压反转边界 $p^*$。若等看完拟合树再挑留出集，容易无意偏向规则擅长的类型或体量。
2. **正式计时要求**：与 ADR-0019 的 [holdout-r3](../datasets/holdout-r3.md)（只看字节）不同，DEV-071 的核心目标是**“用较短时间打出较小包”**，因此最终验收必须包含与 Route A 同硬件（`vps-in1` 独占、`--jobs 4`）的**墙钟时间 + 完整归档字节**联合测量。
3. **带宽约束**：用户本机上传至海外服务器带宽受限（实测约 2 MB/s），因此 `holdout-r4` 主验收集采用**固定 commit / 固定发布包 SHA256 的公开开源语料**，直接在服务器端拉取并校验哈希（零家庭宽带上传、完全可复现）；同时保留可选的零上传本机中文/混合补充集（仅本机跑字节与相对耗时比），兼顾真实中文日常文档分布。

## 2. 严格不相交边界（禁止复用的上游与数据池）

建库脚本 `holdout_r4.py --build` 必须在建库阶段执行两重排重，且记录排重统计到 `research/datasets/holdout-r4/metadata.json`：

1. **上游项目/来源级排重（不得与以下任一来源同源）**：
   - `dev040` / `dup-local-dev-r1` / `append-r1`：`cargo`、`rustup`、`linux` 内核源码、`native-bin`、`silesia` 语料、`enwiki`（`wiki-text`）；
   - Route A / Route B 公开中文池：`python/python-docs-zh-cn`、`chinese-poetry/chinese-poetry`；
   - 历史开发与留出：`b2r5-corpus-r1/r2`、`g5-holdout-r1`（`django`、`vcpkg`）、`bin-local-dev-r1`、`holdout-r1`、`holdout-r2`、`holdout-r3`；
   - 合成不可压数据：禁止复用 Route A 的随机种子 `20261215` 与 `zlib` 切片参数，须使用全新独立种子与真实已压缩公开媒体文件混合。
2. **内容 SHA256 级排重**：
   - 加载 `research/datasets/` 下所有已有清单的 SHA256 集合，任何内容哈希碰撞的文件直接剔除并记录剔除数（预期接近 0）。

## 3. 主验收集：`holdout-r4-public`（12 棵公开可复现树，服务器端直拉与独占计时）

设计覆盖 8 个独立内容轴，涵盖中文文本、多语言源码、新鲜 x86-64 二进制、真实 Web 混合资源、多版本自然去重、真实媒体不可压与边界混合、以及小树/大树并行尺度边界。所有文件统一规范 `mtime = 0`，通过 `seedarc_path_check`（ADR-0005）与 `casefold()` 冲突检查，单文件上限 128 MiB。

| # | 树名 | 类别轴 | 目标体量 | 候选公开来源（建库时锁定精确 commit / release SHA256 与许可） | 检验重点 |
| --- | --- | --- | ---: | --- | --- |
| 1 | `r4-zh-docs` | 中文技术文档（Markdown/HTML） | ~64 MiB | 开源中文文档仓库（如 `vuejs/docs-zh-cn`、`rust-lang-cn` 或 `git-scm` 中文版，MIT/CC-BY，避开 `python-docs-zh-cn`） | 中文技术文本 + 英文代码混排 |
| 2 | `r4-zh-lexicon` | 中文词库 / 语料文本（UTF-8 YAML/TXT） | ~64 MiB | 开源中文输入法词库或语料（如 `iDvel/rime-ice` 等，GPL/MIT/Apache，避开 `chinese-poetry`） | 高 `utf8_cjk_share`、行结构化文本 |
| 3 | `r4-src-multi` | 多语言源码（C/Go/TS/Python） | ~128 MiB | 新鲜开源项目源码归档（如 `golang/go` `src/` 子集 + `TypeScript` 源码，BSD/Apache，避开 Rust/Linux/Django） | 非 Rust/非 Linux 源码泛化 |
| 4 | `r4-bin-elf` | 新鲜 x86-64 原生二进制 | ~96 MiB | 官方 Linux x86-64 发行包解压二进制（如 `zig` / `ripgrep` / `jq` / `sqlite3` / `pandoc` 等非 Rustup 静态/动态 ELF） | 高 `x86_magic_share` 泛化 |
| 5 | `r4-web-mixed` | 真实前端/资源混合目录 | ~96 MiB | 开源 Web 应用或游戏开源素材包（JS/CSS/SVG/JSON + PNG/WebP/WOFF2 天然混合） | 真实混合熵（非人工拼接） |
| 6 | `r4-dup-versions` | 多版本源码快照（自然高重复） | ~128 MiB | 同一小型开源项目连续 3 个小版本并排解包（含大量相同文件与近似文件） | Tier 1a 真实去重 + 固实跨版本冗余 |
| 7 | `r4-media-incomp` | 真实已压缩媒体/归档（~95–100% 不可压） | ~96 MiB | 开源 CC0/CC-BY 图片/音频/压缩包集合（PNG/JPG/WebP/WOFF2/ZIP，必要时补独立种子 `r4-hard-20261216` 伪随机块至目标体量） | **不可压安全底线**：绝不能误选慢速 LZMA2 |
| 8 | `r4-edge-mix15` | 轻度不可压混合（~15% 不可压 + 85% `r4-bin/src/zh`） | ~96 MiB | 由新鲜公开池 + `r4-media-incomp` 按固定盐 `holdout-r4:` 组装 | 低于 $p^*$ 区域稳定获益 |
| 9 | `r4-edge-mix40` | 临界不可压混合（~40% 不可压 + 60% `r4-bin/src/zh`） | ~96 MiB | 由新鲜公开池 + `r4-media-incomp` 按固定盐 `holdout-r4:` 组装 | 逼近 $p^*$ 边界无剧烈时间翻车 |
| 10 | `r4-edge-mix70` | 重度不可压混合（~70% 不可压 + 30% `r4-bin/src/zh`） | ~96 MiB | 由新鲜公开池 + `r4-media-incomp` 按固定盐 `holdout-r4:` 组装 | 高于 $p^*$ 区域及时切回快速 Zstd |
| 11 | `r4-small-32m` | 小树体量边界（32 MiB 混合） | 32 MiB | `r4-bin-elf` + `r4-src-multi` + `r4-zh-docs` 均衡抽取 | 验证小树并行帧策略泛化 |
| 12 | `r4-large-256m` | 大树体量边界（256 MiB 混合） | 256 MiB | `r4-src-multi` + `r4-bin-elf` + `r4-web-mixed` + `r4-dup-versions` 均衡抽取 | 验证大树大帧/多核扩展性 |

合计约 **1.25 GiB**，在 `vps-in1`（剩余磁盘 64+ GiB）上拉取、解压与独占评测空间充裕；若只评估“基线 3 档 vs 冻结规则 3 档 × 2 次重复”，共 `12 × 6 × 2 = 144` 次（命中同配方时可显式标注并复用或实跑对照，预计 1–2 小时内完成）。

## 4. 可选补充集：`holdout-r4-local`（零上传，仅本机复核）

若用户希望在真实个人中文文档（`.docx`/`.pdf`/`.md`/`.pptx`/项目目录）上补充验收：

- 来源排除与 `holdout-r3` 一致，**严禁**纳入 `Desktop/tt`、星闪 / NearLink、工艺库、保密标记文件及 `holdout-r1/r2/r3` / `bin-local-dev-r1` 用过的全部组。
- 严格**零上传**，仅在本机用同一套冻结规则与 Release `seedarc_cli` 核对：往返正确性、归档体积改善、以及 Windows 本地相对墙钟趋势（不替代印度服务器正式计时）。

## 5. 预先固定的验收判定（H1–H4，评估前不得修改）

在规则表冻结并启动唯一一次 `holdout-r4` 测量后，必须同时满足以下全部条件才算通过；任意一条不满足必须如实报告并停止合入，严禁对着 `holdout-r4` 回调阈值：

- **H1 正确性与确定性（硬门槛）**：
  - 全部打包、校验（`verify`）、解压（`extract`）退出码为 0，逐文件 SHA256 还原一致；
  - 两次重复运行中，特征提取输出与选定配方 100% 相同，同配方归档 SHA256 逐字节一致。
- **H2 净收益保留（泛化门槛）**：
  - 对每个被规则改动的档位 $T \in \{\text{faster}, \text{medium}, \text{smaller}\}$：冻结规则在 `holdout-r4-public` 12 棵树上的几何平均/算术平均收益（与 Route A 最终锁定目标口径一致：体积缩减与/或墙钟加速）必须保留 Route A 交叉验证平均收益的 **至少 50%**。
- **H3 最坏情况无显著退化（安全护栏）**：
  - 在 `holdout-r4-public` 全部 12 棵树上，单树归档体积相对现行基线增幅不得超过 **`+0.5%`**（即 `bytes_rule <= 1.005 * bytes_base`）；
  - 在 `vps-in1` 独占 `--jobs 4` 测量下（2 次重复取较小墙钟，剔除偶发抖动），单树墙钟相对现行基线增幅不得超过 **`+10%`**（即 `wall_rule <= 1.10 * wall_base`，留出约 3%–5% 系统测量噪声余量）；
  - 特别检查 `r4-media-incomp` 与 `r4-edge-mix70`：在高不可压树上不得出现因误选慢速 LZMA2 导致的墙钟显著劣化。
- **H4 廉价特征开销上限（产品护栏）**：
  - 冻结规则所需特征提取（Tier 0 / 1a / 1b）的墙钟耗时不得超过该树基线 `faster` 打包墙钟的 **`1.0%`**，且内容头部读取总量严格满足硬上限（`<= 2 MiB` / 树，与 `extract_tree_features.py` 一致）。

## 6. 执行顺序（防止提前消耗留出集）

1. 等待 Route A（`20261215-ops-route-a-neon-001`）双机完成并得出 Group K-Fold 交叉验证结论；
2. 若存在过关的浅层可读决策表，先在**已退役本地集**（`holdout-r1/r2/r3`、`g5-holdout-r1`）上跑一次零上传分布漂移核对（明确标注为退役开发复核）；
3. 冻结唯一版本化规则表（锁定版本号、特征口径与定点阈值），请用户确认来源清单与下载许可后，运行 `holdout_r4.py --build` 固化 `holdout-r4` 精确 commit SHA、文件清单与零重复证明；
4. 在 `vps-in1` 独占执行**唯一一次** `holdout-r4` 正式验收并归档至 `research/experiments/<run-id>/`。
