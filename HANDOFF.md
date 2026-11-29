# SeedArc 交接快照

更新：2026-11-29（DEV-058 完成后）。供下一位 Agent 在新会话中接续开发。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**，顶部"当前基线"一节是最新状态。本文件只是交接快照，不另建任务台账：领取任务、记录结果和阻塞，仍然写进 STATUS。上一版快照（2026-11-28）在 Git 历史里。

## 0. 一句话现状

- 研究工具 `seedarc_append4_study` 的固实配方在五棵 dev 树上的完整归档，都比 7-Zip 26 和 tar|xz -9e 小（DEV-040 / 043）。
- 这次的主线是**速度**。用户的标准是"体积、速度、资源三项里，两项强就够了"。
  - DEV-045 到 DEV-053：测速度矩阵，把解码提速（slice-by-8 CRC），做流式读入，调整在途窗口。
  - DEV-054 到 DEV-058：引入 LZMA SDK 的编码器。完整归档上每格小 0.18–0.50%，1–2 个 worker 时快 1.40–1.61×。用户已接受 ADR-0012，并已在研究工具里实现。
- **DEV-054 收尾、DEV-057、DEV-058 都还没提交**，见第 3 节。提交和推送都要等用户开口。
- KindProbe 由另一个 Agent 在用户的仓库里独立改造（第 2.6 节）。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)、[STATUS.md](STATUS.md) 顶部的若干条，以及 `git status --short`。
2. 用户的方向：
   - [用户思想汇总](docs/user-vision.md)，已经并入 2026-11-29 的种子系统、严格版原则和 ADR-0012 的决定；
   - 本文件第 2 节。
3. 最近的 ADR：
   - [0009 并行内存预算](docs/decisions/0009-solid-encode-worker-budget.md)，含 DEV-048 / 052 两次补记；
   - [0010 压缩 trailer](docs/decisions/0010-compressed-trailer.md)；
   - [0011 LZMA2 字典](docs/decisions/0011-recipe-lzma2-dictionary.md)；
   - [**0012 LZMA SDK 编码器**](docs/decisions/0012-lzma-sdk-encoder.md)，已接受并已实现。
4. 最近的实验记录，按时间顺序（都在 `research/experiments/`）：
   - DEV-045 速度矩阵 `20261128-speed-matrix-main-001`；
   - DEV-046 解码剖析 `20261128-decode-profile-main-001`；
   - DEV-047 CRC 复测 `20261128-speed-retest-main-001`；
   - DEV-048 流式读入 `20261128-stream-pack-main-001`；
   - DEV-049 流式复测 `20261128-stream-retest-main-001`；
   - DEV-050 WSL 大机器矩阵 `20261128-wsl-speed-matrix-main-001`；
   - DEV-051 原生 Sanitizer 与 fuzz `20261128-native-fuzz-main-001`；
   - DEV-052 在途窗口 `20261128-stream-window-main-001`；
   - DEV-053 窗口复测 `20261129-window-retest-main-001`；
   - DEV-054 LZMA SDK spike 与收尾 `20261129-lzma-sdk-spike-main-001`（收尾见第 1b 节和"收尾"一节）；
   - DEV-055 Zstd 长窗口 / 多线程 `20261129-zstd-long-mt-main-001`；
   - DEV-056 不值得压的文件 `20261129-store-class-main-001`；
   - DEV-057 SDK 完整归档矩阵 `20261129-lzma-sdk-matrix-main-001`；
   - DEV-058 只记在 STATUS 和 ADR-0012 的"实现"一节里，没有单独的实验目录。
5. 做研究之前，先读 [research/README.md](research/README.md)。
6. `docs/users_idea/` 里两份原稿的 git blob 哈希，2026-11-29 交接时复核仍是 `0cd267f5…` 和 `0c909c91…`，没有变化。原稿不许改；做关键设计之前和交接时都要再核对。

## 2. 用户已明确的决定（2026-11-28 至 11-29）

### 2.1 工作方式（沿用，仍然有效）

- 只在用户要求时才提交或推送。`.in-tasks/`、`.sandbox-test/`、`docs/debug.log` 永远不提交。
- 提交的内容里**不能有服务器 IP 和本机用户路径**，日志和脚本也不行。2026-11-29 刚为此清理过一次，见 STATUS 中 DEV-058 一条。
- 本阶段不做 CLion 检查。CLion 的 MCP 也连不上。
- 全局超时规则（全局 CLAUDE.md 和 `~/.claude/skills/soft-timeout`）：
  - 到软超时只提醒；硬超时取 max(3 × 软超时, 软超时 + 30 min)；
  - 被截停时报成"被硬超时截停"；
  - 安全阀不放宽。
- 本机和 WSL 的测试：2026-11-28 暂停过，2026-11-29 用户已解除（"现在解除对wsl和本机的限制"）。**用户说自己有事、忙的时候，就停下本机的测试**，只用服务器（见 memory `no-wsl-runs.md`）。
- 印度：用独占模式；每次 prepare 之后先跑监控补丁，再 `git checkout --` 恢复 `research/experiments/20261126-codec-capabilities-main-001/monitor-patch.json`。留出集只评估一次；不得修改 `g5_study.cpp`。
- 每一次上传数据、每一次下载文件，都要用户单独同意；下载时要说明文件名、来源和大小。

### 2.2 种子系统（2026-11-29，想法稿，没有实现；改变 Seed 表示属于 C 级）

- **小种子就是策略种子**。初次压缩时，策略就是第 0 代的小种子；每次追加带一个新的小种子。用户不会把一次压缩拆成两部分分别设计策略。
- **`.seed`** 取代了原来的"大种子"。它能从包算出来，也要能完整描述这个包。
  - 用户的结论是：它目前没有研究价值，先搁置。
  - 以后如果做，就做成人类可读的规范文本，相当于扩展的 describe。
- **严格版原则**："线程也写进种子里面"；"作为基线的严格版就应该严格一些，后面可以衍生出各种不严格的版本"。
  - 严格版锁定所有会改变字节的因素：编码器及版本、mf 模式、分块、jobSize 等；
  - 不改变字节的运行参数（块线程数、`--jobs`、窗口、预算）不进种子。
- 种子定长，但各算法有自己的专用段（codec-tree §3.4）。一代里可以按类用多种算法，但每帧只用一种（policy-layers §3.1）。
- **拼包**是新想法：把两个包当成两代拼成一个包，见 [archive-splice-r0](research/ideas/archive-splice-r0.md)，未实现。
- 文档：[policy-layers-r0](research/ideas/seed-policy-layers-r0.md) §0 / §3.1，[codec-tree-r0](research/ideas/seed-codec-tree-r0.md) §3.4 / §5。

### 2.3 GUI（很久以后，只有计划）

[docs/gui-feature-plan.md](docs/gui-feature-plan.md)：
- 基础的压缩和解压；拆包、拼包；种子相关的功能；
- 导出文件树；像资源管理器一样浏览包内文件；
- 其他格式靠移植 7-Zip 的代码来压缩和解压；
- RAR 放到最后，只做解压。

### 2.4 LZMA SDK（ADR-0012，已接受并已实现）

- 用户的原话依次是："先在印度复测速度矩阵，与此同时，就可以开始LZMA SDK了"、"开始LZMA SDK的收尾吧"、"Accept B"、"Implement now"。
- 采用的范围：
  - 配方的编码器字段取 liblzma 5.8.4 或 SDK 26.06 mf2 单流；
  - mf1 和块模式不进配方；
  - 帧格式和解码器（liblzma）不变。
- **仍未决**：现有配方的默认编码器要不要改成 SDK。现在不带 `-sdk` 的配方一律还是 liblzma。

### 2.5 Zstd（DEV-055）

- Zstd 补不了中间档：最好的一格也比 liblzma 9e 大 10.9%。它的位置是"快档 + 快解码"：zstd 19、16 个 worker 时 +15.5% / 30 s，解码 0.27 s（LZMA 系 2.3 s）。
- 要不要设"快解码档"，用户还没定。

### 2.6 KindProbe（用户自己的 Rust 项目，GPL-3.0-or-later）

- 位置：用户本机上的 KindProbe 仓库，与 SeedArc 是同级的独立仓库，不在本仓库内；需要时问用户路径。main 冻结在 `v0.2.1`。专为 SeedArc 改造的分支是 `seedarc`，由**另一个 Agent 独立完成**（用户："独立于我们这个项目"）。
- 任务书是 `seedarc/BRIEF.md`，在分支上已有三个提交，都**没有推送**：`dd9e62a`（初版）、`2af9a75`（第一轮答复）、`87b1eb3`（第二轮答复）。
  - SeedArc 里的副本是 [kindprobe-requirements-r0](research/ideas/kindprobe-requirements-r0.md)，**还没提交**。两边内容逐字相同；KindProbe 那边是 LF。
  - 写进任务书的答复包括：
    - ZIP 中央目录有一次专用读取 `zip_directory_bytes`（1 MiB）；
    - 非掩码检测器写成命名检查，并且只能用整数规则；
    - `text` 合并为单一格式；APK、JAR、DOCX 一律报告为 `zip`；
    - PE、ZIP、ISO 的 `payload` 规则；
    - SHA-256 手写；删掉 `tar.gz` 等嵌套判别和 `flate2`；
    - `cfb_cab_streams` 的读取规则；
    - `binary_not_ascii`；
    - `payload_from` 字段。
  - fuzz 要不要联网安装 nightly 和 `cargo-fuzz`，**由用户决定**，用户已经亲自把这个问题转给了那个 Agent。
- 我们一方要做的：等它交付 `seedarc-r1` 标签后，核对 `rules.json`、`vectors.jsonl` 和它的报告是否满足任务书。
- 往那个分支写东西之前，先看它的工作树是否干净。这几次我都只提交了 `seedarc/BRIEF.md` 一个文件，用的是 `git commit -- path`。

### 2.7 其他

- "很多东西都没有压缩的必要"（DEV-056）："省多少才压"应该进入偏好档。存储还是压缩，决定权留在 SeedArc。
- 7-Zip 的思路可以抄，但比较的依据仍然是完整归档的字节数。

## 3. 仓库与工作区状态

- 分支 `main`，HEAD 是 `8398e12`（DEV-056），**已推送**，和 origin/main 一致。
- **未提交的改动**（DEV-054 收尾、DEV-057、DEV-058，以及 KindProbe 任务书的副本）：
  - 代码：
    - `core/CMakeLists.txt`：构建 `seedarc_lzma_sdk_c` 和 `seedarc_codec_lzma_sdk`；
    - `core/codec/lzma_sdk.{hpp,cpp}`（新文件）；
    - `research/tools/{CMakeLists.txt, append4_study.cpp, solid_plan.hpp, recipe_commands.hpp, check_solid_recipe.cmake, check_lzma_sdk.cmake（新）}`。
  - 第三方：`third_party/lzma-sdk/`（新）、`third_party/README.md`、`.gitattributes`（新增 `/third_party/lzma-sdk/** -text`）。
  - 脚本：`research/scripts/speed_matrix.py`（`--lzma2-encoder liblzma|sdk`、`--recipe`），`research/scripts/lzma_sdk_matrix_task.py`（新文件，DEV-057 的历史记录）。
  - 实验：
    - `research/experiments/20261129-lzma-sdk-spike-main-001/`：`record.md` 新增"收尾"一节，另有新目录 `sdk-patch/`；
    - `research/experiments/20261129-lzma-sdk-matrix-main-001/`（新）：`record.md`、`wsl.sh`、`wsl/`、`remote/`。
  - 文档：`docs/decisions/0012-lzma-sdk-encoder.md`（新）、`docs/user-vision.md`、`STATUS.md`、`research/ideas/kindprobe-requirements-r0.md`，以及本文件。
- 这些改动的验证结果：
  - MSVC 2026 Release：0 warning，51/51；
  - WSL GCC Release：0 warning，52/52；
  - WSL clang ASan+UBSan（SDK 的 C 源码也加了检查）：0 warning，52/52。
  - **libFuzzer 没有重跑**，只跑了 replay；印度和 us2 没有在 DEV-058 的代码上跑过。
- **不入库的本地物品**（`research/local/`，git-ignored）：
  - `lzma-sdk/download/lzma2606.7z`：原始下载，`1d9da340…`；
  - `lzma-sdk/sdk-c.tgz`：DEV-054 上传用的 `C/` 打包，`6df8a2f9…`；
  - `lzma-sdk/sdk-win/`：打过两个补丁的 Windows 副本，现在已经用不上；
  - `dev057-input/`：DEV-057 的任务输入和 `source-manifest.json`；
  - `dev057-artifacts/`：DEV-057 的 bundle 和回执。回执里有服务器地址，所以不入库；
  - 还有 DEV-056 的逐文件明细（路径经过哈希）。
- **构建目录**：
  - 本机：`build/msvc-sdk`，研究工具已打开，是这次的 MSVC 验证目录；
  - WSL：`~/SeedArc-append/build/ad-gcc` 和 `build/ad-asan`。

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
| **20–21** | **encoder 码（ADR-0012）** | 只用于 LZMA2：0 表示 liblzma 5.8.4，1 表示 SDK 26.06 mf2 单流，2–3 保留；预设 0 不带 extreme 时不能用 1 |
| 22–31 | 保留 | 必须为 0 |

- **显式形式**：第二个字的 bit 16 是 extreme，17 是 dedup，18–20 是 dict，21–22 是 encoder，23 及以上保留。
- **文本形式**：`solid/<codec>-<lvl>[e][-dict<N>MiB][-sdk]/g<k>-r<rule>/frame-<whole|NMiB>[/dedup]`，必须是规范拼写。
- 目前体积最小的配方：`solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup`。"全部"树上 64 058 342 B，比 liblzma 版小 0.50%，快 1.49×（印度，DEV-057）。

### 4.2 容器（修订 5）与研究工具

- 容器修订 5 不变：头部标志 seed / solid / zstd trailer，见上一版快照和 ADR-0010。
- 命令：

```text
seedarc_append4_study [--jobs N|auto [--memory-budget B]] [--stream-window jobs|all|N] [--trailer raw|zstd] COMMAND ...
  recipe-pack seed|explicit RECIPE DIR OUT（流式，DEV-048）  recipe-append OLD NEW_DIR OUT [RECIPE]
  consolidate[-check] ARCHIVE [OUT] [RECIPE]   describe ARCHIVE   verify ARCHIVE DIR
  extract ARCHIVE PATH OUT_DIR NAME   memory-estimate RECIPE   payload-compare A B
  trailer-recode / trailer-fault（测试用）   codec-probe / dup-probe / cut-probe（只测量）
```

- `--jobs auto`（ADR-0009）：
  - 按"物理内存 50% − 常驻 − 预留"去除以"最大帧 + 编码器估计"，得出 worker 数，上限是 min(16, 核数, 帧数)；
  - 流式时在途窗口默认是 2 × worker，多出来的帧只从剩余的预算里出（DEV-052）；
  - 结果以 `{"jobs_auto":…}` 输出到 stderr，其中含 `stream_window`。
  - **已知缺口**：它不知道 SDK mf2 每个 worker 约占 1.4 核。4 vCPU 上开 3–4 个 worker 会超订，提速只有 1.09–1.45×（DEV-057）。
- `recipe-pack` 是流式的：只列路径和大小，帧编码时才读入成员，写到 `OUT.partial`，逐帧读回比对后才改名。其余命令仍然一次读进内存。
- 解码已经改用 slice-by-8 CRC32C（DEV-046），"全部"树解码 4.2–5.2 s。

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
  - 4 台机器之间逐字节相同。
- **SDK 的质量问题，都已经由本地补丁修掉**：
  - TSan 报出 `stopWriting` 的数据竞争；
  - UBSan 报出 3 个位置（不对齐的读写宏、负数左移）。
  - 修复后字节不变；补丁 2 不改变 x86 上的机器码。
  - `-fno-strict-aliasing` 改变了 5 个文件的机器码，对速度的影响还没测。
- **mf1 和 mf2 为什么字节不同**：两种匹配查找的候选列表规则不同，与调度无关。
- **DEV-056**：Downloads 里有 57% 的字节不值得压。只靠 KindProbe 的格式名单，就能以 83 MiB 的损失跳过 49 GiB。混合型的大文件（ISO、安装程序、APK）需要更细的事实，这就是 KindProbe 任务书的来由。
- **限制**：每格一般只测一次；只用了 dev 数据；宿主机的波动在几个百分点。

## 6. 构建、测试与环境

- **本机 MSVC**（VS 2026 生成器）：
  ```powershell
  $env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
  cmake --preset msvc-vs2026-release -B build/msvc-sdk -DSEEDARC_BUILD_RESEARCH_TOOLS=ON
  cmake --build build/msvc-sdk --config Release --parallel
  ctest --test-dir build/msvc-sdk -C Release --output-on-failure --parallel 4
  ```
  - 共 51 项，solid_recipe 约 7.5 min。
  - 本 shell 默认没有 `VCPKG_ROOT`，preset 会因此找不到 toolchain。
  - `build/msvc-vs2026-release` 没有打开研究工具。
  - SDK 的 C 源码在 `BUILD_TESTING` 或研究工具打开时就会编译（`enable_language(C)`）。
- **WSL**：
  - 原生克隆是 `~/SeedArc-append`，现在处于 detached 状态，基于 `8398e12`，再用 cp 盖上了本次未提交的文件。Windows 签出的文件是 CRLF，所以 `git status` 会把很多文件标成 M；用 `git diff --ignore-cr-at-eol --stat` 看真实差异。
  - 同步时**只复制需要的文件**。这次的脚本 `~/wsl-adopt.sh` 误删过克隆里的 README.md，已经恢复。
  - 也可以沿用上一版快照的做法：临时 `GIT_INDEX_FILE` 加 `commit-tree`，再在 WSL 里 fetch。
  - vcpkg：`-DVCPKG_INSTALLED_DIR=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed -DVCPKG_MANIFEST_INSTALL=OFF`。
  - ASan 构建要同时设 `CMAKE_C_FLAGS`，SDK 的 C 源码才会带上检查。
  - TSan 和 UBSan 的位置普查脚本在 DEV-054 的 `sdk-patch/` 里。
- **印度**（`in-long-task` skill，`in_task.py` 的 preflight / prepare / start / status / fetch / clean）：
  - 输入目录上限 16 MiB。source.zip 只打包构建要用的部分，命令见上一版快照的第 10 节；有未提交改动时，用临时 index 加 `git write-tree` 再 `git archive TREE -- …`。
  - 固定工具链借用 `/home/sc/long-tasks/20261123T123105Z-d5596074/work`，**这个目录不能清理**。
  - 数据副本 `/home/sc/seedarc-data/dev040` 仍在服务器上，删不删由用户决定。
  - `clean` 要求本地 bundle 还在回执里记的原路径上。DEV-057 是先挪回原处、清理完再挪走的。
  - 服务器上现在没有运行中的任务；DEV-057 的任务 `20261129T110130Z-396a0a17` 已经 fetch 并 clean。
- **us2 / hk1**：见 `remote-servers` skill；客户端在 `research/local/{us2,hk1}-task/`。
- **工具版本**：本机 Python 3.15（自带 `compression.zstd`），印度 Python 3.12（没有）。SDK 26.06；liblzma 5.8.4；zstd 1.5.7。

## 7. 下一步（建议顺序；除了第 1 步，开始前都要先和用户确认）

1. **问用户是否提交 / 推送**第 3 节的改动。可以分成两三个提交：DEV-054 收尾加 DEV-057；DEV-058（ADR-0012 的实现加 third_party）；KindProbe 任务书的副本。
2. **在 DEV-058 的代码上补验证**：
   - libFuzzer：重跑 `seedarc_fuzz_append4`，因为它现在链接了 SDK；
   - 在印度或 us2 用 GCC 14 跑全量 CTest，并做跨机器的字节核对，例如固定的 `-sdk` 小包，GCC 和 MSVC 的 SHA 应该相同。
3. **`--jobs auto` 要知道 mf2 的 CPU 占用**：例如核数上限改为 ⌊核数 / 1.4⌋。改之前先在印度测一下 3–4 个 worker 时的最优值。属于 B 级。
4. **测 `-fno-strict-aliasing` 对速度的影响**：在印度交替跑有无这个选项的两份构建，字节必须相同。
5. **向上游 `ip7z/7zip` 报告两个 SDK 问题**：属于对外发布，要用户同意。
6. **偏好档**：快档、小档以及中间档各自的强默认。现在 SDK mf2 的分帧有可能补上中间档，要和 7z 多线程比。属于 C 级，等用户定。
7. 等 KindProbe 交付 `seedarc-r1` 后核对，再设计 SeedArc 一侧的"存还是压"分类器（见任务书附录）。
8. 其他待定的：
   - 现有配方的默认编码器要不要改成 SDK；
   - 种子字段候选表和位预算（codec-tree / policy-layers）；
   - Zstd 快解码档；
   - 留出集的一次性评估；
   - CLion 的阶段检查，等 IDE 可用时再做。

## 8. 坑与经验（新增的在前）

- **Bash 工具会把命令里的 `\\n` 变成真的换行**，带引号的 heredoc 也不能幸免。含 `\n` 的 Python 或 C++ 补丁，先用 Write 写成临时文件再执行。
- **`wsl.exe bash -c` 会经过 zsh**，命令里的 `$变量` 会被提前展开。做法：把脚本写到 scratchpad，用 `sed 's/\r$//'` 复制到 WSL 的 ~ 下，再运行它。
- **`pkill -f 模式`** 会连同执行它的那条命令一起杀掉。
- **`set -o pipefail` 加上 `head`** 会得到 SIGPIPE，退出码 141。`grep -m1` 也一样。
- SDK 的源码文件是只读的（来自 7z 解包），打补丁前要 `chmod -R u+w`；它们还是 CRLF，所以补丁脚本先把换行规范成 LF，比对完再写回原来的换行。
- `py_compile` 会在 `research/scripts/` 下生成 `__pycache__`，提交前要删掉，或者运行时加 `-B`。
- UBSan 在 `-fno-sanitize-recover` 下遇到第一处就停。要做位置普查，用 `halt_on_error=0`，构建时不加 `-fno-sanitize-recover`。
- 笔记本（WSL）的计时噪声很大，某一时段的 mf1 用了 393 s，平时是 235 s。正式计时只认印度上交替跑的结果。
- 上一版快照第 8 节里的旧坑仍然有效：MSYS 路径改写、7z 的 `@` 参数、`retag` 需要 raw trailer、Sanitizer 比 Release 慢 2–4 倍、zstd 估计内存时除零、印度 apt 会选中 ESM 版本。

## 9. 本次交接时的核对

- 本文件写于 DEV-058 的三套验证完成之后：MSVC 51/51；WSL GCC 52/52；WSL ASan+UBSan 52/52。
- 写交接时只改了本文件，没有新的构建、测试或远端操作，也**没有提交**。
- 印度：交接前用 status 查过，没有运行中的任务。us2 和 hk1：这次会话里启动的任务按记录都已 clean，但交接时没有再查一遍。本机也没有挂着的后台进程。
- `docs/users_idea/` 两份原稿的哈希没有变化。
