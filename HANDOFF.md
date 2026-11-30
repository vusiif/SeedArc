# SeedArc 交接快照

更新：2026-11-29（DEV-061 完成并推送后）；2026-11-30 补记 DEV-062、偏好档的决定和它在研究工具里的实现 DEV-063（§2.4、§2.4a、§4.2、§7），其余各节仍是 11-29 的内容。供下一位 Agent 在新会话中接续开发。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**，顶部"当前基线"一节是最新状态。本文件只是交接快照，不另建任务台账：领取任务、记录结果和阻塞，仍然写进 STATUS。上一版快照（DEV-058 之后，提交 `4627f6b`）在 Git 历史里。

## 0. 一句话现状

- 研究工具 `seedarc_append4_study` 的固实配方在五棵 dev 树上的完整归档，都比 7-Zip 26 和 tar|xz -9e 小（DEV-040 / 043）。
- 主线仍是**速度**。用户的标准是"体积、速度、资源三项里，两项强就够了"。
  - DEV-045 到 DEV-053：测速度矩阵，做解码提速（slice-by-8 CRC）、流式读入，调整在途窗口。
  - DEV-054 到 DEV-058：引入 LZMA SDK 的编码器（ADR-0012，已接受并已实现）。完整归档上每格小 0.18–0.50%，1–2 个 worker 时快 1.40–1.61×。
  - **本次会话**：
    - DEV-059：在 DEV-058 的代码上补验证，全部通过；
    - DEV-060 / 061：测 SDK mf2 的 worker 数；
    - 把 SDK 配方的 `--jobs auto` 核数改为 round(核数 ÷ 1.4)，用户选定；
    - `-fno-strict-aliasing` 确认没有速度代价，保留。
- **所有改动都已提交并推送**，HEAD 是 `ea18810`。工作区里只剩永远不提交的文件。
- KindProbe 由另一个 Agent 在用户的仓库里独立改造，见第 2.6 节，还没有交付。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)、[STATUS.md](STATUS.md) 顶部的若干条，以及 `git status --short`。
2. 用户的方向：
   - [用户思想汇总](docs/user-vision.md)；
   - 本文件第 2 节。
3. 最近的 ADR：
   - [0009 并行内存预算](docs/decisions/0009-solid-encode-worker-budget.md)，含 DEV-048 / 052 / **061** 三次补记；
   - [0010 压缩 trailer](docs/decisions/0010-compressed-trailer.md)；
   - [0011 LZMA2 字典](docs/decisions/0011-recipe-lzma2-dictionary.md)；
   - [0012 LZMA SDK 编码器](docs/decisions/0012-lzma-sdk-encoder.md)，已接受并已实现。
4. 最近的实验记录（都在 `research/experiments/`），较早的见上一版快照：
   - DEV-054 LZMA SDK spike 与收尾 `20261129-lzma-sdk-spike-main-001`；
   - DEV-055 Zstd 长窗口 / 多线程 `20261129-zstd-long-mt-main-001`；
   - DEV-056 不值得压的文件 `20261129-store-class-main-001`；
   - DEV-057 SDK 完整归档矩阵 `20261129-lzma-sdk-matrix-main-001`；
   - DEV-058：没有单独的实验目录，见 STATUS 和 ADR-0012 的"实现"一节；
   - **DEV-059** us2 补验证 `20261129-dev058-verify-main-001`；
   - **DEV-060** 印度 worker 数与别名选项 `20261129-mf2-workers-main-001`；
   - **DEV-061** 笔记本 WSL 16 线程 worker 扫描 `20261129-mf2-workers-wsl-main-001`。
5. 做研究之前，先读 [research/README.md](research/README.md)。
6. `docs/users_idea/` 里两份原稿的 git blob 哈希，2026-11-29 交接时复核仍是 `0cd267f5…` 和 `0c909c91…`，没有变化。原稿不许改；做关键设计之前和交接时都要再核对。

## 2. 用户已明确的决定（2026-11-28 至 11-29）

### 2.1 工作方式（沿用，仍然有效）

- 只在用户要求时才提交或推送。`.in-tasks/`、`.sandbox-test/`、`docs/debug.log` 永远不提交。
- 提交的内容里**不能有服务器 IP 和本机用户路径**，日志和脚本也不行。
  - 本次的做法：WSL 运行脚本把仓库路径作为参数传入，不写死在脚本里；取回的 bundle 和回执留在 git 忽略的 `research/local/` 下，因为里面有服务器地址。
  - 远端日志里的 `/home/sc/long-tasks/…` 是服务器上的路径，前几次都照原样提交了。
- 本阶段不做 CLion 检查。CLion 的 MCP 也连不上。
- 全局超时规则（全局 CLAUDE.md 和 `~/.claude/skills/soft-timeout`）：
  - 到软超时只提醒；硬超时取 max(3 × 软超时, 软超时 + 30 min)；
  - 被截停时报成"被硬超时截停"；
  - 安全阀不放宽。
- 本机和 WSL 的测试：2026-11-29 已解除限制，本次 DEV-061 就在本机上跑的（用户："可以在我本机上做"）。**用户说自己有事、忙的时候，就停下本机的测试**，只用服务器（见 memory `no-wsl-runs.md`）。
- 印度：
  - 用独占模式；
  - 每次 prepare 之后先跑监控补丁（`research/experiments/20261126-codec-capabilities-main-001/task-monitor-patch.py TASK_ID`），再 `git checkout --` 恢复同目录的 `monitor-patch.json`；补丁记录要另存到本次实验目录。
  - 留出集只评估一次；不得修改 `g5_study.cpp`。
- 每一次上传数据、每一次下载文件，都要用户单独同意；下载时要说明文件名、来源和大小。本次 DEV-059 / 060 两次都得到了同意。

### 2.2 种子系统（2026-11-29，想法稿，没有实现；改变 Seed 表示属于 C 级）

- **小种子就是策略种子**。初次压缩时，策略就是第 0 代的小种子；每次追加带一个新的小种子。
- **`.seed`** 取代了原来的"大种子"。它能从包算出来，也要能完整描述这个包。用户的结论是它目前没有研究价值，先搁置；以后如果做，就做成人类可读的规范文本。
- **严格版原则**："线程也写进种子里面"；"作为基线的严格版就应该严格一些，后面可以衍生出各种不严格的版本"。
  - 严格版锁定所有会改变字节的因素：编码器及版本、mf 模式、分块、jobSize 等；
  - 不改变字节的运行参数（块线程数、`--jobs`、窗口、预算）不进种子。本次 `--jobs auto` 的改动就属于这一类。
- 种子定长，但各算法有自己的专用段（codec-tree §3.4）。一代里可以按类用多种算法，但每帧只用一种（policy-layers §3.1）。
- **拼包**：把两个包当成两代拼成一个包，见 [archive-splice-r0](research/ideas/archive-splice-r0.md)，未实现。
- 文档：[policy-layers-r0](research/ideas/seed-policy-layers-r0.md) §0 / §3.1，[codec-tree-r0](research/ideas/seed-codec-tree-r0.md) §3.4 / §5。

### 2.3 GUI（很久以后，只有计划）

[docs/gui-feature-plan.md](docs/gui-feature-plan.md)：
- 基础的压缩和解压；拆包、拼包；种子相关的功能；
- 导出文件树；像资源管理器一样浏览包内文件；
- 其他格式靠移植 7-Zip 的代码来压缩和解压；RAR 放到最后，只做解压。

### 2.4 LZMA SDK（ADR-0012，已接受并已实现）

- 采用的范围：
  - 配方的编码器字段取 liblzma 5.8.4 或 SDK 26.06 mf2 单流；
  - mf1 和块模式不进配方；
  - 帧格式和解码器（liblzma）不变。
- **2026-11-29 新定**：SDK 配方的 `--jobs auto` 按 round(核数 ÷ 1.4) 计核（用户在"round(核数÷1.4)"和"核数 − 1"之间选了前者）。
- **2026-11-29 新定**：保留 `-fno-strict-aliasing`。DEV-060 测出它的速度影响在噪声范围内，字节相同。
- **2026-11-30 了结**：已有配方的含义不改，不带 `-sdk` 的仍是 liblzma；偏好档的三档都选 `-sdk` 配方（ADR-0013）。

### 2.4a 偏好档（ADR-0013，2026-11-30 已接受，已在研究工具中实现：`recipe-pack tier`，DEV-063）

- 用户对提案 [preference-tiers-r0](research/ideas/preference-tiers-r0.md) 的回复是"按推荐定"。依据是 DEV-062 的中间档对比，见 `research/experiments/20261130-middle-tier-main-001`。
- 快档：`solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup`。
- 中档：`solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup`，运行方式默认 75% 预算。印度上 2 个 worker 时比 7z 多线程小 2.61%、快 1.74×；只有 1 个 worker 时会比小档还慢。
- 小档：`solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup`。
- 快档不用 Zstd；"快解码档"另行再定。

### 2.5 Zstd（DEV-055）

- Zstd 补不了中间档：最好的一格也比 liblzma 9e 大 10.9%。它的位置是"快档 + 快解码"：zstd 19、16 个 worker 时 +15.5% / 30 s，解码 0.27 s（LZMA 系 2.3 s）。
- 要不要设"快解码档"，用户还没定。

### 2.6 KindProbe（用户自己的 Rust 项目，GPL-3.0-or-later）

- 位置：用户本机上的 KindProbe 仓库，与 SeedArc 是同级的独立仓库，不在本仓库内；需要时问用户路径。main 冻结在 `v0.2.1`。专为 SeedArc 改造的分支是 `seedarc`，由**另一个 Agent 独立完成**（用户："独立于我们这个项目"）。
- 任务书是 `seedarc/BRIEF.md`，分支上有三个提交 `dd9e62a`、`2af9a75`、`87b1eb3`，上次交接时都**没有推送**。这次会话没有去看那个仓库。
  - SeedArc 里的副本是 [kindprobe-requirements-r0](research/ideas/kindprobe-requirements-r0.md)，已随 `4627f6b` 提交。两边内容逐字相同；KindProbe 那边是 LF。
  - 写进任务书的答复：ZIP 中央目录一次专用读取 `zip_directory_bytes`（1 MiB）；非掩码检测器只用整数规则的命名检查；`text` 单一格式，APK / JAR / DOCX 报告为 `zip`；PE、ZIP、ISO 的 `payload` 规则；SHA-256 手写，删掉 `tar.gz` 等嵌套判别和 `flate2`；`cfb_cab_streams` 读取规则；`binary_not_ascii`；`payload_from` 字段。
  - fuzz 要不要联网装 nightly 和 `cargo-fuzz`，**由用户决定**，用户已经亲自把这个问题转给了那个 Agent。
- 我们一方要做的：等它交付 `seedarc-r1` 标签后，核对 `rules.json`、`vectors.jsonl` 和它的报告是否满足任务书。
- 往那个分支写东西之前，先看它的工作树是否干净；只提交 `seedarc/BRIEF.md` 一个文件，用 `git commit -- path`。

### 2.7 其他

- "很多东西都没有压缩的必要"（DEV-056）："省多少才压"应该进入偏好档。存储还是压缩，决定权留在 SeedArc。
- 7-Zip 的思路可以抄，但比较的依据仍然是完整归档的字节数。

## 3. 仓库与工作区状态

- 分支 `main`，HEAD 是 `ea18810`（DEV-061），**已推送**，和 origin/main 一致。这次会话的提交：
  - `5a8d3c8`：DEV-059 / 060 的记录、`sdk_cross.py`、`mf2_workers_task.py`，以及 STATUS；
  - `ea18810`：DEV-061，包括 `--jobs auto` 的 SDK 上限、测试、`mf2_workers_sweep.py`、记录、ADR-0009 补记和 STATUS。
- 工作区里只有永远不提交的 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`。
- **不入库的本地物品**（`research/local/`，git 忽略）：
  - `lzma-sdk/`：DEV-054 的原始下载和打包，见上一版快照；
  - `dev057-input/`、`dev057-artifacts/`；
  - **`dev059-input/`、`dev059-task.sh`**：us2 任务的输入（`source.zip`，`c7984624…`，即 `4627f6b` 构建要用的部分）；
  - **`us2-task/artifacts/20261129T145945Z-12607e2d.*`** 和 `us2-task/extract-20261129T145945Z-12607e2d/`：DEV-059 的 bundle（`4bd063c5…`）、回执和解包；
  - **`dev060-input/`、`dev060-task.sh`、`dev060-artifacts/`**：印度任务的输入、bundle（`6c39811f…`）、回执和解包。
- **构建目录**：
  - 本机：`build/msvc-sdk`，研究工具已打开，已在 `ea18810` 的源码上构建并跑过全量 CTest；
  - WSL：`~/SeedArc-append/build/ad-gcc` 和 `build/ad-asan`，见第 6 节。

## 4. 已实现的能力（研究工具，不是正式格式）

### 4.1 配方：映射修订 3，ADR-0006 之后已扩充五次，已有值的含义都没变

| 位（Seed 形式） | 字段 | 说明 |
| --- | --- | --- |
| 0–4 | 分组 rule（2 位）和 k−1（3 位） | k 取 1–8 |
| 5–7 | 帧档 | 0 表示整体（上限 1 GiB），其余是 16、32、64、128、256 MiB |
| 8–9 | 算法 | 0 Zstd（级别 1–19），1 LZMA2（预设 0–9） |
| 10–14 | 级别 | |
| 15 | extreme（ADR-0007） | 只用于 LZMA2 |
| 16 | dedup（ADR-0008） | 同一代、同一组内，内容完全相同的文件做成别名 |
| 17–19 | dict 码（ADR-0011） | 只用于 LZMA2：0 表示预设，1–4 依次是 128、256、512、1024 MiB |
| 20–21 | encoder 码（ADR-0012） | 只用于 LZMA2：0 表示 liblzma 5.8.4，1 表示 SDK 26.06 mf2 单流，2–3 保留；预设 0 不带 extreme 时不能用 1 |
| 22–31 | 保留 | 必须为 0 |

- **显式形式**：第二个字的 bit 16 是 extreme，17 是 dedup，18–20 是 dict，21–22 是 encoder，23 及以上保留。
- **文本形式**：`solid/<codec>-<lvl>[e][-dict<N>MiB][-sdk]/g<k>-r<rule>/frame-<whole|NMiB>[/dedup]`，必须是规范拼写。
- 目前体积最小的配方：`solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup`。"全部"树上 64 058 342 B，比 liblzma 版小 0.50%，快 1.49×（印度，DEV-057）。

### 4.2 容器（修订 5）与研究工具

- 容器修订 5 不变：头部标志 seed / solid / zstd trailer，见 ADR-0010。
- 命令：

```text
seedarc_append4_study [--jobs N|auto [--memory-budget B]] [--stream-window jobs|all|N] [--trailer raw|zstd] COMMAND ...
  recipe-pack seed|explicit RECIPE DIR OUT（流式，DEV-048）  recipe-append OLD NEW_DIR OUT [RECIPE]
  recipe-pack tier fast|middle|small DIR OUT（ADR-0013，DEV-063：档展开成配方；不写 --jobs 时用 auto 和该档的预算）
  consolidate[-check] ARCHIVE [OUT] [RECIPE]   describe ARCHIVE   verify ARCHIVE DIR
  extract ARCHIVE PATH OUT_DIR NAME   memory-estimate RECIPE   payload-compare A B
  trailer-recode / trailer-fault（测试用）   codec-probe / dup-probe / cut-probe（只测量）
```

- `--jobs auto`（ADR-0009）：
  - 按"物理内存 50% − 常驻 − 预留"去除以"最大帧 + 编码器估计"，得出 worker 数，上限是 min(16, 核数, 帧数)；
  - **DEV-061 起**，SDK 配方的"核数"取 `max(1, (核数 × 5 + 3) / 7)`，即 round(核数 ÷ 1.4)：4 核得 3，16 核得 11。liblzma 和 Zstd 仍按全部核数。
  - 流式时在途窗口默认是 2 × worker，多出来的帧只从剩余的预算里出（DEV-052）；
  - 结果以 `{"jobs_auto":…}` 输出到 stderr，字段有 `chosen`、`limited_by`、`budget_bytes`、`resident_bytes`、`reserve_bytes`、`per_worker_bytes`、`frames`，DEV-061 新增的 `hardware_cores`、`cores`，以及 `stream_window`。
- `recipe-pack` 是流式的：只列路径和大小，帧编码时才读入成员，写到 `OUT.partial`，逐帧读回比对后才改名。其余命令仍然一次读进内存。
- 解码用 slice-by-8 CRC32C（DEV-046），"全部"树解码 4.2–5.2 s。

## 5. 关键结果（dev 数据，没有碰留出集）

- **速度矩阵**（印度 4 vCPU，DEV-045 / 047 / 053，liblzma）：
  - 小档：整体 dict256 单线程约 391–457 s，比 xz dict256 小 0.13%；
  - 快档：32 MiB 帧 4 个 worker 约 80–94 s，大 14.6%；
  - 中间档被 7z 多线程占着。
- **WSL 16 线程**（DEV-050）：32 MiB × 16 是 34.7 s / +14.6%；7z 多线程 +4.25% / 62 s。并行度受帧数限制。
- **LZMA SDK**：
  - DEV-054：单帧上小 0.50%；
  - DEV-057：完整归档上每格小 0.18–0.50%，1–2 个 worker 时快 1.40–1.61×，峰值内存多数低 3.6–10.4%；
  - 块模式没有比 SeedArc 自己的分帧更好；
  - 字节在机器之间相同：DEV-054 / 057 的 4 台机器；DEV-059 的 MSVC 对 us2 GCC 14（没有 AVX2）；DEV-060 / 061 的印度 GCC 14 对 WSL GCC 15。
- **DEV-059（us2，`4627f6b`）**：
  - GCC 14 Release 全量 CTest 52/52；
  - 写包哈希 13 项、SDK 跨工具链哈希 11 项，都与 MSVC 相同；
  - 链接了 SDK 的 libFuzzer 跑 3 600 s：457.7 万次，0 个产物，cov 2 414。
- **DEV-060（印度 4 vCPU，SDK 9e dedup，"全部"树）**：
  - 32 / 64 MiB 帧的墙钟：1 个 worker 205 / 217 s，2 个 98 / 108 s，**3 个 81 / 88 s**，4 个 85 / 94 s；
  - 每个 worker 约占 1.5 个 CPU；
  - 1 → 2 个 worker 快了 2.0–2.1 倍，超过线性，原因不明；
  - 去掉 `-fno-strict-aliasing` 后墙钟比的几何均值是 0.986，在噪声内。
- **DEV-061（笔记本 WSL 16 线程）**：
  - 16 MiB 帧：10–14 个 worker 是平台区（19.2–19.9 s），16 个是 21.0 s，峰值内存多约 30%；
  - 32 MiB 帧：噪声达 40%，16 个 worker 反而最好，**没有复测**。
- **SDK 的质量问题，都已经由本地补丁修掉**：TSan 报出的 `stopWriting` 数据竞争；UBSan 报出的 3 个位置（不对齐的读写宏、负数左移）。修复后字节不变。
- **mf1 和 mf2 为什么字节不同**：两种匹配查找的候选列表规则不同，与调度无关。
- **DEV-056**：Downloads 里有 57% 的字节不值得压。只靠 KindProbe 的格式名单，就能以 83 MiB 的损失跳过 49 GiB。混合型的大文件（ISO、安装程序、APK）需要更细的事实，这就是 KindProbe 任务书的来由。
- **限制**：每格一般只测一到两次；只用了 dev 数据；宿主机的波动在几个百分点，笔记本上更大。

## 6. 构建、测试与环境

- **本机 MSVC**（VS 2026 生成器）：
  ```powershell
  $env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
  cmake --preset msvc-vs2026-release -B build/msvc-sdk -DSEEDARC_BUILD_RESEARCH_TOOLS=ON
  cmake --build build/msvc-sdk --config Release --parallel
  ctest --test-dir build/msvc-sdk -C Release --output-on-failure --parallel 4
  ```
  - 共 51 项，solid_recipe 约 7.5–8 min。
  - 本 shell 默认没有 `VCPKG_ROOT`，preset 会因此找不到 toolchain。
  - `build/msvc-vs2026-release` 没有打开研究工具。
- **WSL**：
  - 原生克隆 `~/SeedArc-append`：detached 在 `5a8d3c8`，再用 `sed 's/\r$//'` 盖上了 DEV-061 的两个文件（`append4_study.cpp`、`check_lzma_sdk.cmake`）。内容等于 `ea18810`。
    - 下次接着用：先 `git checkout -- .` 丢掉这两个盖上的文件，或者 `git stash`；再 `git fetch origin && git checkout --detach origin/main`。
    - `stash@{0}`（`dev058-overlay-before-5a8d3c8`）是 DEV-058 时 cp 盖上的旧文件，内容已经进了 `0bef7e5`，可以丢掉。要丢就问用户。
  - 数据：`~/dev050/data/`，即 DEV-040 的 `append-r1-dev` 和 `dup-local-dev-r1`；工具：`~/dev050/bin/`。DEV-061 的结果在 `~/dev061/results/`，已复制进仓库。
  - 同步时**只复制需要的文件**。
  - vcpkg：`-DVCPKG_INSTALLED_DIR=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed -DVCPKG_MANIFEST_INSTALL=OFF`。
  - ASan 构建要同时设 `CMAKE_C_FLAGS`，SDK 的 C 源码才会带上检查。`build/ad-asan` 已经这样配置。
  - WSL 的 GCC Release 全量 CTest 约 7 min；ASan+UBSan 约 21 min（`--parallel 4`）。
  - WSL 内存 15.3 GiB；16 个 SDK worker 跑 32 MiB 帧时峰值约 4.9 GiB。
- **印度**（`in-long-task` skill，`in_task.py` 的 preflight / prepare / start / status / fetch / clean）：
  - 输入目录上限 16 MiB。`source.zip` 用 `git archive --format=zip HEAD -- .clang-format .clang-tidy .gitattributes CMakeLists.txt CMakePresets.json LICENSE cli core fuzz research/scripts research/tools tests third_party vcpkg-configuration.json vcpkg.json`，约 1.8 MiB。zip 里是 CRLF，因为 git archive 会做换行转换；在 Linux 上构建没有问题。
  - 固定工具链借用 `/home/sc/long-tasks/20261123T123105Z-d5596074/work`，**这个目录不能清理**。preflight 会把它和另外 3 个老任务列成 `unknown-or-not-started`，这是正常的。
  - 数据副本 `/home/sc/seedarc-data/dev040` 仍在服务器上，删不删由用户决定。
  - DEV-060 的任务 `20261129T151754Z-19cca9ef` 已经 fetch 并 clean，服务器上没有运行中的任务。
  - `mf2_workers_task.py` 可以当新印度任务的模板：固定工具链、安全解 zip、数据核对、`wait4` 计时。
- **us2**（客户端 `research/local/us2-task/us2_task.py`，命令与 `in_task.py` 相同；走 Tailscale）：
  - 3 vCPU Sandy Bridge，2 GiB 内存，`/home/sc/seedarc-env` 里有 g++ / gcc 14、clang / clang++ 20 和 vcpkg。
  - DEV-059 的 `research/local/dev059-task.sh` 可以当模板：GCC 全量 CTest、跨工具链哈希、libFuzzer 构建和运行，一个任务做完。
  - DEV-059 的任务 `20261129T145945Z-12607e2d` 已经 fetch 并 clean。
- **hk1**：见 `remote-servers` skill；客户端在 `research/local/hk1-task/`。这次没用。
- **跨工具链字节核对**：`research/experiments/20261129-dev058-verify-main-001/sdk_cross.py TOOL TOOLS_DIR WORK OUT` 打 11 个固定包；参考值是同目录的 `msvc-reference.json`（`4627f6b`）。只要写包的字节没有被故意改变，就可以拿这份参考值去对。
- **工具版本**：本机 Python 3.15（自带 `compression.zstd`），印度和 us2 是 Python 3.12，WSL 是 3.14。SDK 26.06；liblzma 5.8.4；zstd 1.5.7。

## 7. 下一步（建议顺序；开始前都要先和用户确认）

1. **向上游 `ip7z/7zip` 报告两个 SDK 问题**（TSan 报的 `stopWriting` 数据竞争；UBSan 报的不对齐读写宏和负数左移）。这属于对外发布，要用户同意。可以先在本地起草，材料在 DEV-054 记录的 `sdk-patch/` 里。
2. **偏好档**：已定（ADR-0013，见 §2.4a），研究工具里已实现：
   - 命令 `recipe-pack tier fast|middle|small DIR OUT`；映射表在 `research/tools/preference_tiers.hpp`；测试是 `research.preference_tier`。
   - 正式 CLI 和 GUI 以后读同一张表。
3. 等 KindProbe 交付 `seedarc-r1` 后核对，再设计 SeedArc 一侧的"存还是压"分类器（见任务书附录）。
4. 可选的测量：
   - 32 MiB 帧在 11 个和 16 个 worker 之间到底哪个快：要找稳定的多核机器，交替各跑 5 次以上；
   - jobs 1 → 2 为什么超线性：猜测是单 worker 时读文件和编码不能重叠，没有验证。
5. 其他待定的：
   - 现有配方的默认编码器要不要改成 SDK；
   - 种子字段候选表和位预算（codec-tree / policy-layers）；
   - Zstd 快解码档；
   - 留出集的一次性评估；
   - CLion 的阶段检查，等 IDE 可用时再做。

## 8. 坑与经验（新增的在前）

- **PowerShell 里不能用 `git commit -F -` 加 here-string**：here-string 会被当成路径参数（报 "pathspec did not match"）。先用 Write 把提交信息写进 scratchpad 的文件，再 `git commit -F 文件`。
- **`wslpath` 收到的 Windows 路径会丢掉反斜杠**。直接写 `/mnt/c/...` 的路径。
- **us2 偶尔 SSH 连接超时**（Tailscale）。查状态失败时重试一次就好，**不要重新 start**。
- **把 `--verbose` 的编译日志当证据用时要过滤**：`lzma_sdk.cpp` 的编译命令里也有 `-I…/lzma-sdk`。要认 SDK 的 C 文件，就找命令行以 `.c` 结尾、带 ` -c ` 的行。
- **笔记本的计时噪声可达 40%**（DEV-061 中 jobs 1：104 s 对 148 s），正式计时只认印度上交替跑的结果。
- **Bash 工具会把命令里的 `\\n` 变成真的换行**，带引号的 heredoc 也不能幸免。含 `\n` 的 Python 或 C++ 补丁，先用 Write 写成临时文件再执行。
- **`wsl.exe bash -c` 会经过 zsh**，命令里的 `$变量` 会被提前展开。做法：把脚本写到 scratchpad，用 `sed 's/\r$//'` 复制到 WSL 的 ~ 下，再运行它。
- **`pkill -f 模式`** 会连同执行它的那条命令一起杀掉。
- **`set -o pipefail` 加上 `head`** 会得到 SIGPIPE，退出码 141。`grep -m1` 也一样；要么后面加 `|| true`，要么不用管道。
- SDK 的源码文件是只读的（来自 7z 解包），打补丁前要 `chmod -R u+w`；它们还是 CRLF，补丁脚本先把换行规范成 LF，比对完再写回原来的换行。
- `py_compile` 会在 `research/scripts/` 下生成 `__pycache__`，提交前要删掉，或者运行时加 `-B`。
- UBSan 在 `-fno-sanitize-recover` 下遇到第一处就停。要做位置普查，用 `halt_on_error=0`，构建时不加 `-fno-sanitize-recover`。
- 上一版快照第 8 节里的旧坑仍然有效：MSYS 路径改写、7z 的 `@` 参数、`retag` 需要 raw trailer、Sanitizer 比 Release 慢 2–4 倍、zstd 估计内存时除零、印度 apt 会选中 ESM 版本。

## 9. 本次交接时的核对

- 本文件写于 DEV-061 推送之后（HEAD `ea18810`，与 origin/main 一致）。
- DEV-061 的验证：MSVC 51/51；WSL GCC 15 52/52；WSL ASan+UBSan 52/52，sanitizer 报告为 0。fuzz 和远端没有在 DEV-061 的代码上重跑，因为这次改动只涉及写入一侧选多少个 worker。CLion 没有检查。
- 印度和 us2：本次会话启动的两个任务都已经 fetch 并 clean，没有运行中的任务。hk1 没用。本机没有挂着的后台进程。
- `docs/users_idea/` 两份原稿的哈希没有变化。
- 写交接时只改了本文件和 STATUS 顶部的指向，没有新的构建、测试或远端操作。
