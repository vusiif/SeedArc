# SeedArc 交接快照

更新：2026-12-09，写于 holdout-r2 正式评估在印度启动之后。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS。上一版快照写于 2026-12-06（约束规则与 T4 之后），可用 `git show fce2f94:HANDOFF.md` 查看；其中仍然有效的长期规则，本文 §2 已经收进来。

## 0. 一句话现状

- **正在跑**：holdout-r2 正式评估，印度任务 `20261209T153353Z-3b859500`。
  - 独占模式，`--hours 48`、`--disk-gib 20`。
  - 2026-12-09 15:34 UTC 启动，预计 25–28 h，也就是约 12-10 17:00–20:00 UTC 结束。
  - 硬上限 48 h，即 12-11 15:34 UTC。
  - 交接时它在构建阶段（`progress.json` 显示 `phase: build`）。
- **它跑完以后**：取回结果、判定 H1–H6、写结果，然后按顺序做 7-Zip 对照和 v1 冻结（§7）。
- **本会话完成并提交的**（都只在本地，**没有推送**；origin/main 停在 `3420fbb`）：

  | 提交 | 内容 |
  | --- | --- |
  | `0da4b26` | holdout-r1 结果（H1、H2、H4 通过；H3、H5 不通过） |
  | `322284c` | tier-fix-r1（ADR-0013 修订 3）：较快档改 zstd-15，约束规则修订 2，内存不够时退出码 5 拒绝 |
  | `a88c2bd` | ADR-0017（v1 冻结，已接受、未实现）和 7-Zip 对照计划 |
  | `17b910d` | REF-002：`tests/solid_tests.cpp` 拆成 4 个文件 |
  | `9a6ef4f` | holdout-r2 冻结点：计划、选择 / 测量 / 判定脚本、7 个池的清单 |
  | `4d66c7a` | holdout-r2 的 `cases.json`、打包脚本、印度任务脚本 |
  | `fce2f94` | holdout-r2 数据上传与任务启动的记录 |

- 推送要等用户说。用户通常说 "Commit and push"；本会话里用户只说过"提交，然后继续吧"，没有说推送。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)、STATUS 顶部"当前基线"的各条，再看 `git status --short`（§3）。
2. 用户方向：[用户思想汇总](docs/user-vision.md)，加本文件 §2。
3. holdout-r2：
   - [计划](research/ideas/holdout-r2.md)：§2 预先登记的判定（H1–H6），§7 用户决定；
   - [数据集记录](research/datasets/holdout-r2.md)：7 个池、两次建库、排除规则；
   - [实验记录](research/experiments/20261208-holdout-r2-main-001/record.md)："运行经过"一节写到任务启动为止。
4. tier-fix-r1：[实验记录](research/experiments/20261208-tier-fix-main-001/record.md)，[ADR-0013](docs/decisions/0013-preference-tiers.md) 修订 3（文件末尾）。
5. 冻结：[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)。7-Zip：[计划](research/ideas/sevenzip-levels-r1.md)，[记录](research/experiments/20261208-sevenzip-levels-main-001/record.md)。
6. 做任何研究前先读 [research/README.md](research/README.md)。
7. `docs/users_idea/` 两份原稿：2026-12-09 交接时复核，SHA256 仍是 `368ad5b9…`（结构化种子草案）和 `550dd2ba…`（v2 构想），没有变化。原稿不许改。

## 2. 用户已明确的决定

### 2.1 工作方式（长期有效）

- **回复**用中文，用 persona 的语气，称用户为"公子"；用户点了英文按钮也照样用中文。
- **提交 / 推送**只在用户要求时做。永远不提交：`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、各处 `__pycache__/`、`research/local/`（git 已忽略）。提交信息结尾带 `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`。
- **提交的内容里不能有**服务器 IP、本机用户路径、邮箱、本机文件名。回执里有服务器地址，只放 `.in-tasks/` 和 `research/local/`。远端日志复制进实验目录时，路径换成占位符（`<TASK_WORK>`、`<TASK_RESULTS>`、`<fixed-toolchain-task>/work`、`<server-data>`、`<home>`），复制完 grep 一遍。
- **每一次上传、下载都要用户单独同意**，写明文件名、来源和大小；prepare 算上传，fetch 算下载。每次都计时，追加一行到 `research/local/transfer-log.jsonl`。
- **服务器上的系统或网络改动**、安装程序、clean 远端任务，都要先问。
- **不得**执行 `git reset --hard`、`git clean -fdx`、强制推送。
- **本机运行**：几小时以内的活可以在本机和 WSL 跑；用户在用电脑时停下。多小时的任务和正式计时放服务器，时间结论只认印度。
- **超时**按 `soft-timeout` skill：软超时只提醒；硬超时 max(3 × 软, 软 + 30 min)；被截停时报"被硬超时截停"。安全阀（fuzz 单输入超时、内存 / 磁盘上限、远端任务时长与磁盘预算）不放宽。
- **CLion 诊断**放到 v1 冻结时统一做，传 `errorsOnly=false`，逐个打开文件后查询。要 IDE 在前台，先提醒用户。本会话末尾 CLion MCP 连不上（ECONNREFUSED）。
- 项目在 alpha 阶段，没有真实用户和真实归档；被取代的格式和实验可以早删。只承诺**向后兼容**：新程序读旧包；旧程序对新包明确拒绝，不读错。
- 用户回答问题常选推荐项，问之前把推荐项想清楚、放第一位。
- `g5_study.cpp` 不许改；r1 的脚本和实验目录是证据，不改。

### 2.2 数据规则（2026-12-09 最终版，务必遵守）

- 用户原话："EDA可以，那是我的作业，tt和星闪还是不行，那是公司的"。
- **永远不上传到本机以外**（任何服务器、任何网盘）：`Desktop/tt`，以及路径里带 星闪 / NearLink / SparkLink 的一切，包括两份疑似 VPS / VPN 配置文件（一个 `.yaml`、一个 `VNC+VPN+ini`）。
- `Desktop/EDA` 是用户的作业，可以上传。工艺厂 NDA 的顾虑已经解除。
- 本机的 Music、Desktop、Downloads 可以当测试数据，但默认只在本机用；提交的清单里只写 ID、大小、SHA256、分组别名，不写路径和名字。
- holdout-r1 曾把 tt / 星闪的约 580 个文件带到印度；用户同意后，印度上的 `~/seedarc-data/holdout-r1/` 已整个删除。

### 2.3 传输方式（2026-12-09 实测后定）

- **大文件传印度**：用户用 PikPak 客户端上传到 PikPak 的 `WebDAV/` 文件夹（用户："以后就用这个文件夹"）。印度用 aria2 下载：`aria2c -x16 -s16 -k1M` 加 URL `https://dav.pikpak.ai/WebDAV/<名字>`。
  - 下载先存成 `.part`，核对大小和 SHA256 后再改名。
  - 下载前先列一遍目录（本机 `rclone lsl pikpak:WebDAV`），文件名可能被加上 `(1)`。
- **实测**：

  | 路线 | 速度 |
  | --- | --- |
  | 本机经 PikPak WebDAV 上传 | 被限在约 128 KB/s，不用 |
  | 印度 curl 单连接下载 | 1.24 MB/s |
  | 印度 aria2 8 连接 | 2.41 MB/s |
  | 印度 aria2 16 连接（测试文件） | 10.75 MB/s |
  | holdout-r2 正式下载，aria2 16 连接 | 12.1 GB / 1 624 s，平均 7.45 MB/s |

  另外两条路：rclone 直传印度约 0.8–2 MB/s（本机代理绕美国）；Google Drive 没走通。
- **账号**：PikPak 登录由用户自己处理，我不经手凭据。
  - 本机 rclone remote 叫 `pikpak`（webdav 后端）；
  - 印度上 sc 用户的 `~/.netrc`（权限 600）**按用户意思保留**（"那是我的服务器，没别人用"），不用再提醒删除。
- **aria2 1.37.0** 已用 apt 装在印度上（用户同意："那我允许在服务器上装aria"）。
- **后备**：百度网盘 + BaiduPCS-Go（用户是 SVIP）。在服务器上装它要另外问。
- 小文件、任务输入仍走各任务客户端的 prepare / fetch，或 `rclone-transfer` skill（in1、us2、hk1）。

### 2.4 本轮其他决定

- **holdout-r2**（计划 §7 "Yes, all four"，后续多次补充）：
  - 被测对象：`322284c` 的 core CLI；
  - H1–H5 照抄 r1，加 H6（内存行为）；不做外部参照，交给 7-Zip 实验；
  - large 不限于单文件，有三个池：large-file、large-unpacked（解开 EDA 的 `.tar.xz`）、large-folder（小文件拼成的文件夹）；
  - 排除工艺库目录和版图文件；
  - large-file 池从只读数据目录直接读（用户 "Read it from the data dir"），原因见 §4。
- **tier-fix-r1**：smallest 在 us2（约 1.9 GiB 内存）上被 `--jobs auto` 以退出码 5 拒绝，用户 "Keep it"，不放宽；以后 us2 上的拆分树核对，smallest 加 `--jobs 1`。
- **ADR-0017**：七项都选推荐项（见 STATUS 第一条）。时机：holdout-r2 评估之后。
- **7-Zip 对照**的目的（用户）："不是为了宣传，而是为了看看我们离一个正式的产品还有多远"。报告写差距清单，不写胜负。
- **Evihcra**：一个生成膨胀归档的工具，用户已移到仓库外 `Music/Third_Party/Evihcra`。可以作为合成压力数据或 LZMA2 解码上限测试的来源，不是留出数据；未排期。

## 3. 仓库与工作区状态

- 分支 `main`，HEAD = `fce2f94`，比 origin/main（`3420fbb`）超前 7 个提交（§0 表格），未推送。
- **未提交的改动**：
  - `STATUS.md`：一处小改，把"提醒用户删 `~/.netrc`"改成"按用户意思保留"；
  - 本交接文件（若本次提交了，就以 git 为准）。
- 永远不提交的：`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`research/scripts/__pycache__/`、`research/experiments/20261208-holdout-r2-main-001/__pycache__/`。
- 工作区是 CRLF（`core.autocrlf=true`），`git add` 时的 LF/CRLF 警告是正常的。
- **git 忽略的本地物品**（`research/local/`）：
  - `holdout-r2/`：本地副本 `files/`、`local-manifest.tsv`（含真实路径，只在本机）、`sources.json`（20 条排除）、`pack.log`、上传包 `upload/`（9 个文件，12 103 038 552 B）。
  - `holdout-r2-build1/`：第 1 次建库的封存，不再用。
  - `holdout-r2-task/`：印度任务的输入（`source.zip` 1 545 377 B，SHA256 `0eda685a…`，以及另外 6 个文件）。
  - `gdrive-test/test-256MiB.bin`：传输测试用的随机文件，SHA256 `c92dea5a…`。
  - `transfer-log.jsonl`：传输计时。
  - `tier-fix/`、`us2-task/`、`hk1-task/` 等：更早的任务输入和取回结果。
- `.in-tasks/`：印度任务回执，包括本次的 `20261209T153353Z-3b859500.json`。

## 4. holdout-r2 的细节（接手最需要的部分）

### 4.1 数据集（修订 2，第 2 次建库）

| 池 | 文件 | 字节 | 上传包（tar.zst） |
| --- | ---: | ---: | ---: |
| text | 41 408 | 490 987 965 | 67 800 347 |
| binary | 1 786 | 520 533 402 | 405 805 808 |
| media | 160 | 498 572 805 | 493 772 642 |
| redundant | 25 | 531 069 596 | 234 551 786 |
| large-file | 1 | 7 731 435 520 | 7 623 336 231 |
| large-unpacked | 6 862 | 3 607 788 343 | 855 472 994 |
| large-folder | 5 648 | 3 598 633 152 | 2 412 979 313 |
| **合计** | **55 890** | **16 979 020 783** | 12 103 038 552（含 manifest、index） |

- large-file 是一个 7.2 GiB 的安装镜像。在印度（5.8 GiB 内存）上，H6 的"退出码 5 拒绝"情形预计会出现。
- 选择脚本 `research/scripts/holdout_r2.py`。限制词规则：
  - 版图后缀 `.gds .gds2 .gdsii .oas .oasis`（也包括加 `.gz` 的）；
  - 工艺厂名正则；
  - 星闪 / NearLink / SparkLink；
  - 文件头前 8 KiB 里同时出现 "confidential" 和 "non-disclosure" 或 `nda`。

### 4.2 印度上的布局

- `~/seedarc-data/holdout-r2/`：9 个上传文件，只读，SHA256 全部核对过。
- `~/seedarc-data/holdout-r2/unpacked/large-file/…`：手工解开的 large-file，只读，SHA256 与清单一致（`957f51be…`）。
  - **为什么在任务外**：任务目录的磁盘上限最多 20 GiB，这是 in-long-task 的硬限制，不放宽。large-file 池测量时要同时放下数据、归档和解压副本，约 21–22 GiB，放不下。
  - 现在任务只读这个目录，任务目录里只有归档和解压副本，约 14.4 GiB。
- 交接时印度空闲约 49 GB。
- 固定工具链任务 `20261123T123105Z-d5596074` **永远不要 clean**，任务脚本从它取 GCC 14、vcpkg 依赖和 zstd 源码。

### 4.3 任务在做什么

见 `holdout_india.py` 的说明：
1. 用固定工具链构建，要求 0 警告，跑短 CTest，再编 zstd。
2. 核对数据 SHA256。
3. 检查 `cases.json` 里规则选出的配方：服务器上的选择要和 Windows 上一致，不一致就停。
4. 按 `pools.json` 的顺序（text、binary、media、redundant、large-unpacked、large-folder、large-file）逐个池跑 `holdout_run.py`：
   - 五档，各 `--jobs auto`；
   - 8 个约束情形；
   - 每次都做 pack、describe、verify、extract，并逐文件对照清单。

结果在任务的 `results/` 里：`raw.jsonl`、`picks.json`、`environment.json`、各步日志、`progress.json`。

### 4.4 它跑完以后怎么做

1. **看状态**：`python -I -B ~/.claude/skills/in-long-task/scripts/in_task.py status 20261209T153353Z-3b859500`。
   - 超过约 28 h（软超时）还在跑：告诉用户，继续等，直到 48 h。
   - 被 48 h 截停：报"被硬超时截停"，不要报成失败。
2. **取回**（先问用户，写明大小）：`in_task.py fetch 20261209T153353Z-3b859500 --output <目录>`，`--output` 给目录，放在 `.in-tasks/fetched/` 或 `research/local/` 下。计时并记日志，核对回执里的 SHA256。
3. **判定**：`python -I -B research/experiments/20261208-holdout-r2-main-001/holdout_analyze.py raw.jsonl analysis.json`。判定规则在跑之前已冻结（计划 §2），不能改。H1–H5 与 r1 相同；默认档以退出码 5 拒绝不算 H1 失败，但 H6 要看它是不是规范地拒绝。
4. **写结果**：
   - 把 `raw.jsonl`、`picks.json`、`environment.json`、`analysis.json` 复制进实验目录，路径换成占位符后 grep 一遍，确认没有服务器地址和本机路径；
   - 在记录里补"运行经过"和"结果"；
   - 不通过的项要如实写，并写清原因分析；
   - 更新 STATUS、ADR-0013（"仍未验证：独立数据上的评估"那一句）。
5. **提醒用户重开自动升级**（2026-12-10 加）：用户在任务期间自己停了印度的 `apt-daily-upgrade.timer`，以免 needrestart 把任务从头重跑（hk1 双启动的原因，见 STATUS）。任务结束后提醒用户执行 `sudo systemctl start apt-daily-upgrade.timer`。
6. **clean 远端任务**：先问用户。数据目录 `~/seedarc-data/holdout-r2/` 是否删除，也问用户。
7. 任务失败时：先看 `results/` 里的日志和 `progress.json` 停在哪个阶段，保留证据，再决定重跑。已记录退出码 0 的运行会被 `holdout_run.py` 跳过，所以可以续跑。

### 4.5 规则选择（`cases.json`，`322284c` 上算出）

| 情形 | 参数 | 配方 |
| --- | --- | --- |
| fd-medium | `--fast-decode` | zstd-19 / 128 MiB 帧 |
| z64-smallest | `--max-extract 64 MiB` | lzma2-9e-sdk / 64 MiB |
| z128-smaller | `--max-extract 128 MiB` | 9e dict128MiB / 128 MiB |
| d1g-smallest | `--max-decode-memory 1 GiB` | 9e dict256MiB / 256 MiB |
| d512-smallest | `--max-decode-memory 512 MiB` | 9e dict128MiB / 128 MiB |
| m4g-smallest | `--max-pack-memory 4 GiB` | 9e / 256 MiB（r1 是整帧） |
| m2g-smallest | `--max-pack-memory 2 GiB` | 9e / 256 MiB |
| m1g-smaller | `--max-pack-memory 1 GiB` | 9e / 128 MiB（r1 是 64 MiB） |

## 5. 五档（tier-fix-r1 之后，`core/solid/tiers.cpp`）

| 档 | 配方 | `--jobs auto` 预算 |
| --- | --- | --- |
| smallest 最小 | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup` | 50% |
| smaller 较小 | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup` | 75% |
| medium 常规（默认） | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` | 50% |
| faster 较快 | `solid/zstd-15/g1-r0/frame-32MiB/dedup`（原 zstd-17） | 50% |
| fastest 最快 | `solid/zstd-3/g1-r0/frame-32MiB/dedup` | 50% |

- 约束规则修订 2：每个 worker 的打包内存 = 帧 + max(编码, 校验)；`--max-pack-memory` 另加 64 MiB 余量。
- 可用内存 = min(物理内存, cgroup v2 `memory.max`)；`--jobs auto` 下一个 worker 都放不下时，以退出码 5 拒绝。
- 退出码：0 成功；1 坏归档；2 用法错误；3 未实现；4 取消；5 I/O、冲突、超限、不支持、路径错误或内存不够。
- 格式仍是版本 1 的实验格式，Seed 映射修订 4（N = 74 472），**未冻结**。冻结见 ADR-0017。

## 6. 构建、测试与环境

### 6.1 本机 MSVC（PowerShell 7）

```powershell
$env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
cmake --build build/msvc-sdk --config Release --parallel
ctest --test-dir build/msvc-sdk -C Release -E 'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
```

- `build/msvc-sdk` 有研究工具，全量 40 项（2026-12-08 全量 40/40，420 s，`--parallel 8`）。`build/msvc-vs2026-release` 没有研究工具。
- REF-002 后 `seedarc_solid_tests` 由 4 个源文件组成：`solid_tests.cpp`（内存内测试和 main）、`solid_archive_tests.cpp`、`solid_format_tests.cpp`、`solid_test_support.hpp`。CTest 名仍是 `solid.archive`。

### 6.2 WSL

- 原生克隆在 `~/SeedArc*`。本会话用 `~/SeedArc-tune`，通过 `git fetch /mnt/c/.../SeedArc main` 同步，现在 detached 在 `17b910d`。
  - 构建目录有 `build/rel`（GCC Release）、`build/asan`（Clang ASan+UBSan，RelWithDebInfo + Ninja）、`build/hk-cli`、`build/hk-fuzz`。
  - 编译器：`g++-15`、`clang++-21`，vcpkg 在 `~/vcpkg`。
- 待办：`~/SeedArc-tune` 和合成数据 `~/tune-data`（2.1 GiB）在服务器验证结束后删。STATUS 有记录，删之前先问。
- 从 PowerShell 调用：`wsl -e bash -lc '…'`。

### 6.3 服务器

- 选哪台、怎么连：`remote-servers` skill。
  - 印度：in-long-task skill 的 `in_task.py`，命令有 `preflight | prepare --script S --input-dir D --exclusive --hours N --disk-gib X | start | status | fetch --output DIR | clean --receipt`。
  - us2：`research/local/us2-task/us2_task.py`。
  - hk1：`research/local/hk1-task/hk1_task.py`。
- 印度：4 vCPU AMD EPYC，5.8 GiB 内存，任务上限最长 168 h，磁盘预算最多 20 GiB（超过 2 GiB 时要求额外留 10 GiB 空闲）。
- **prepare 的输入要小**：本次第一次用了 14 MB 的 `source.zip`，90 s 超时，没有建出任务。正常的源码包约 1.5 MB。

### 6.4 源码 zip 的打法

不需要临时索引的话，直接从提交打包：

```powershell
git -c core.autocrlf=false archive --format=zip -o <输出>/source.zip <提交> -- .gitattributes CMakeLists.txt CMakePresets.json vcpkg.json vcpkg-configuration.json LICENSE cli core tests fuzz third_party research/tools
```

- 一定要带 `.gitattributes`，并且关掉 autocrlf。打完核对：
  - `third_party/lzma-sdk`、`third_party/unicode-ucd` 的字节与 `git cat-file blob` 一致（SDK 本来就是 CRLF）；
  - `.cpp` 里没有 CRLF；
  - 大小约 1.5 MB、500 多个条目。
- 不要带 `research/datasets`、`research/experiments`：本次就是这样打出 14 MB，prepare 超时。
- 要打包工作区里未提交的改动时，用临时索引的做法，见旧快照 §6.4。

## 7. 下一步（建议顺序）

1. **等 holdout-r2 跑完**，按 §4.4 取回、判定、写结果（取回、clean 都要先问）。
2. **推送**：要等用户说。
3. **7-Zip 五档对照**（[计划](research/ideas/sevenzip-levels-r1.md)，脚本已写，WSL 冒烟通过）：
   - 印度、us2 各跑一遍，印度约 5 h；
   - us2 没有 dev 数据，要从印度下 `dev-trees.tar.zst`（131 MB）再传上去，每次都要问；
   - 也可以考虑走 PikPak；
   - 被测 SeedArc 用 `322284c` 或更新的已提交版本。
4. **v1 冻结**（ADR-0017，C 级，已获用户逐项决定）：
   - 实现标志位清零、拒绝实验包、金样本和坏包样例；
   - 冻结后 us2 fuzz 2 h；
   - 在冻结版上重跑动态检查（P8 那次检查的不是冻结版）；
   - CLion 诊断，覆盖本阶段改过的全部文件，包括 REF-002 的 4 个新文件。
5. **源文件拆分**：REF-003（`safe_output.cpp` 1245 行、`safe_output_posix.cpp` 1000 行）放在 v1 冻结验收之后，是安全边界，要全套验证；REF-004 可选。见[瘦身指导 §8](docs/source-slimming-guide.md)。
6. 未排期：
   - hk1 合并后的 fuzz 语料（solid 47、path 836 个）要不要放进 `fuzz/corpus/`；
   - hk1 那次任务脚本为什么被启动了两次；
   - Evihcra 实验；
   - 删 WSL 的 `~/SeedArc-tune`、`~/tune-data`（先问）；
   - 向上游 `ip7z/7zip` 报两个 SDK 问题（对外发布，要用户同意）；
   - 与 WinRAR、Bandizip 在本机对比；
   - 按内容放帧边界的研究。

## 8. 坑与经验（新增的在前）

- **prepare 输入太大会超时**：in_task 的 prepare 把输入塞进一次 SSH 调用，14 MB 就会在 90 s 超时。源码 zip 只放构建要用的目录。超时后先上服务器查有没有残留的任务目录，本次没有。
- **PikPak WebDAV**：上传被限到约 128 KB/s；下载按连接限速，要用多连接。WebDAV 列目录偶尔对刚出现的目录报"不存在"（`Test_Files` 那次），列不到时换个新文件夹或稍等。
- **PowerShell**：
  - 用 `git commit -F 文件`，不要 `-F -` 加 here-string；
  - 双引号字符串里的反引号会转义；
  - .NET 文件 API 按进程当前目录解析相对路径，要传绝对路径；
  - 写给 bash 的脚本要去掉 `\r` 再传。
- **REF-002 搬家核对**：
  - 新文件先不要 `git add`，再用 diff 加新文件内容做多重集比较（脚本在 scratchpad 的 `move_check_tests.py`，scratchpad 可能已被清空）；
  - 只为加 `inline ` 而变的行算搬动；
  - 搬完核对 `check(` 调用数前后相同。
- **GCC 比 MSVC 多报的警告**：`-Wrange-loop-construct`、`-Wmissing-field-initializers`，测试里用 `pack_options()` 逐个成员赋值。
- **ASan 下 `solid.archive` 慢**（TIMEOUT 900 s）；本次 WSL Clang ASan 6.7 s，因为只跑了这一个测试。
- **工作区里有本机 Python 留下的 `__pycache__`**：运行 Python 一律加 `-B`；在含不可信数据的目录里运行要加 `-I`。
- 印度计时漂移 0–21%。us2 偶尔 SSH 超时，重试即可，不要重新 start。
- 更早的坑见旧快照 §8：CMake `PARENT_SCOPE`、列表丢空串、`fetch --output` 要给目录。

## 9. 本次交接时的核对

- 写于 2026-12-09。HEAD `fce2f94`，origin/main `3420fbb`（未推送）。工作区只有 `STATUS.md` 一处小改，以及本文件。
- 远端：
  - 印度任务 `20261209T153353Z-3b859500` 运行中，交接时在构建阶段；
  - 印度没有别的运行中任务；固定工具链任务保留未动；
  - hk1、us2 本轮的任务都已取回并 clean。
- 本机没有挂着的后台进程：打包、上传测试、下载等待都已结束。
- `docs/users_idea/` 两份原稿复核，没有变化（`368ad5b9…`、`550dd2ba…`）。
- REF-002 已在 MSVC、WSL GCC、Clang ASan+UBSan 上验证；CLion 没有查，留到冻结时，而且本会话末尾 MCP 连不上。
