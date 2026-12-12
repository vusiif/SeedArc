# SeedArc 交接快照

更新：2026-12-12，写于 DES-002（解压落盘，方案 A）和 DES-003 P1–P4（多线程解压）都提交之后（`main` = `6d09d01`）。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS。上一版快照：`git show 06d4d8f:HANDOFF.md`。

**为什么换会话**：用户 2026-12-11 21:00 左右把 PowerShell 7 升级到 7.7.1（应用商店版，`C:/Program Files/WindowsApps/Microsoft.PowerShell_7.7.1.0_x64__8wekyb3d8bbwe/pwsh.exe`）。旧会话的 PowerShell 工具还指着旧路径，一调用就报"系统找不到指定的路径"，当时在跑的后台任务也被一起杀掉。后半程只能用 Bash 工具（Git Bash）。新会话应能正常用 PowerShell，第一件事先试一下。

## 0. 一句话现状

- **DES-003 多线程解压 P1–P4 已提交**（[设计与计划](research/ideas/parallel-extract.md) §9）：

  | 提交 | 内容 |
  | --- | --- |
  | `676d469` | P1：`visit_files` 内部并行解码，一个线程按序读帧，至多 jobs 个线程解码并算整文件 CRC，调用线程严格按帧序交出；`DecodeOptions` |
  | `1c0d0c3` | P2：解压多线程写出（`ParallelWrite`，每线程一条 `Lane`），`Piece::frame` 共享帧缓冲；修了 Windows 共享冲突（建目录的 DELETE 句柄要先放掉） |
  | `30f6606` | P3：发布前核对多线程；去掉了解压时重复的一遍核对；测试故障 `corrupt_verify` |
  | `6d09d01` | P4：CLI `extract` / `verify` 接受 `--jobs N\|auto`、`--memory-budget`；`VerifyOptions`；默认预算为可用内存一半；另含 us2 7-Zip 对比的结果 |

  - 不给 `--jobs` 时仍是 **1 线程**；`auto` 暂定 min(处理器线程数, 8)。**默认值是 P5 要定的事**（§7）。
  - 实测（Windows 7840H，cargo 1.5 万文件）：真实 CLI `extract --jobs 8` 5.1–5.3 s，默认 22.9 s；同机 7-Zip 10.8 s。WSL：rustup medium 2.35→0.59 s，cargo medium 3.19→1.64 s。记录：[P1](research/experiments/20261211-parallel-decode-main-001/record.md)、[P2](research/experiments/20261211-parallel-extract-main-001/record.md)、[P3+P4](research/experiments/20261211-parallel-check-main-001/record.md)。
  - 每一步都验证过：WSL GCC Release 全量、Clang ASan、Clang TSan（0 报告）；MSVC Release 全量、MSVC ASan。**CLion 诊断这一阶段（DES-002、DES-003）都没做**：IDE 没连上。
- **DES-002 方案 A 已提交**（`cb18b2e`，[ADR-0004 §11](docs/decisions/0004-posix-filesystem.md)、[设计稿](research/ideas/extract-durability.md)）：Linux ≥ 5.8 上，私有暂存树里的文件不再逐个 fsync，发布前对暂存树做一次 `syncfs`，失败就什么也不发布。Windows 不变（逐文件 `FlushFileBuffers`，多线程把它摊开了）。
- **REV-002 的 P0 已修完**（FIX-001 `2e8c316`、FIX-002 `8b1cec3`、DES-001 `914bc33`）。还剩：Windows `safe_output_tests` 缺暂存 / 路径预算单测；sanitizer 预设没有给 C 编译器加插桩；P1/P2 整改项见审查报告。
- **服务器**：印度 perceived-speed-r1 已跑完、结果已提交（`7403706`）；hk1 fuzz 2 h + TSan 已通过；us2 7-Zip 对比被时限截停，只有一轮（§7.2）。三台都有待 clean 的任务目录，见 §7.3。
- `main` 领先 `origin/main` 15 个提交，**未推送**（推送要用户说）。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)、STATUS 顶部"当前基线"的各条，再看 `git status --short`（§3）。
2. **最新审查报告**：[SeedArc 全项目审查报告（2026-12-11）](docs/review_results/SeedArc_全项目审查报告_2026-12-11.md)（P0–P2 整改清单）。
3. 用户方向：[用户思想汇总](docs/user-vision.md)，加本文件 §2。
4. 本阶段：[parallel-extract.md](research/ideas/parallel-extract.md)（DES-003，§9 是实施计划和进度）、[extract-durability.md](research/ideas/extract-durability.md)（DES-002）、[7-Zip 对比记录](research/experiments/20261208-sevenzip-levels-main-001/record.md) 末尾"结果（2026-12-12 取回）"。
5. holdout-r2 & perceived-speed-r1（都已完成）：
   - [holdout-r2 计划](research/ideas/holdout-r2.md)、[数据集记录](research/datasets/holdout-r2.md)、[实验记录](research/experiments/20261208-holdout-r2-main-001/record.md)；
   - [perceived-speed-r1 计划](research/ideas/perceived-speed-r1.md)、[实验记录](research/experiments/20261210-perceived-speed-main-001/record.md)。
6. tier-fix-r1：[实验记录](research/experiments/20261208-tier-fix-main-001/record.md)，[ADR-0013](docs/decisions/0013-preference-tiers.md) 修订 3（文件末尾）。
7. 冻结：[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)，末尾"实施记录"写着每一步的证据；服务器验收见 [v1-freeze-check 记录](research/experiments/20261210-v1-freeze-check-main-001/record.md)。7-Zip：[计划](research/ideas/sevenzip-levels-r1.md)，[记录](research/experiments/20261208-sevenzip-levels-main-001/record.md)。
8. 做任何研究前先读 [research/README.md](research/README.md)。
9. `docs/users_idea/` 两份原稿：2026-12-11 审查时复核，SHA256 仍是 `368ad5b9…`（结构化种子草案）和 `550dd2ba…`（v2 构想），没有变化。原稿不许改。

## 2. 用户已明确的决定

### 2.1 工作方式（长期有效）

- **回复**用中文，用 persona 的语气，称用户为"公子"；用户点了英文按钮也照样用中文。
- **提交 / 推送**只在用户要求时做。永远不提交：`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、各处 `__pycache__/`、`research/local/`。**注意（2026-12-11 核实）**：当前仅 `research/local/` 被 `research/.gitignore` 忽略，其余几项**尚未加入 `.gitignore`**，切勿使用 `git add -A` 或 `git add .` 以免误提交任务回执与本地残留。提交信息结尾带 `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`。
- **提交的内容里不能有**服务器 IP、本机用户路径、邮箱、本机文件名。回执里有服务器地址，只放 `.in-tasks/` 和 `research/local/`。远端日志复制进实验目录时，路径换成占位符（`<TASK_WORK>`、`<TASK_RESULTS>`、`<fixed-toolchain-task>/work`、`<server-data>`、`<home>`），复制完 grep 一遍。
- **每一次上传、下载都要用户单独同意**，写明文件名、来源和大小；prepare 算上传，fetch 算下载。每次都计时，追加一行到 `research/local/transfer-log.jsonl`。
- **服务器上的系统或网络改动**、安装程序、clean 远端任务，都要先问。
- **不得**执行 `git reset --hard`、`git clean -fdx`、强制推送。
- **本机运行**：几小时以内的活可以在本机和 WSL 跑；用户在用电脑时停下。多小时的任务和正式计时放服务器，时间结论只认印度。
- **超时**按 `soft-timeout` skill：软超时只提醒；硬超时 max(3 × 软, 软 + 30 min)；被截停时报"被硬超时截停"。安全阀（fuzz 单输入超时、内存 / 磁盘上限、远端任务时长与磁盘预算）不放宽。
- **CLion 诊断**在较大的阶段结束时统一做，传 `errorsOnly=false`，逐个打开文件后查询。要 IDE 在前台，先提醒用户。查询超时的话，先 `open_file_in_editor` 再查。v1 冻结阶段的诊断 2026-12-10 已做完。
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
- **ADR-0017**：七项都选推荐项（见 STATUS 第一条）。时机：holdout-r2 评估之后。准备工作在分支上先做（用户 "v1 冻结的准备工作 开始吧"）。分工上用户定的是 "us2 验收，hk1 fuzz"：原定在 us2 上跑的 fuzz 改到了 hk1。坏包样例按用户说的"等跑完再写"，在验收之后写的。
- **自动升级**：needrestart 会把跑着的 transient 任务重启。用户的做法是，长任务期间自己停掉 `apt-daily-upgrade.timer`，跑完由 Agent 提醒用户重开（记忆 `pause-auto-upgrade-long-runs`）。
- **逐字节可复现**：用户 2026-12-10 认定这是 SeedArc 最大的特色（"我们承诺逐字节相同"）。已写进用户愿景 §1.1。修改时间精度：用户当天定写入端默认截到 100 ns，`--exact-times` 保留纳秒，已在冻结分支实现（[mtime-precision](research/ideas/mtime-precision.md)）；us2 复跑和 CLion 诊断都已完成。
- **7-Zip 对照**的目的（用户）："不是为了宣传，而是为了看看我们离一个正式的产品还有多远"。报告写差距清单，不写胜负。
- **Evihcra**：一个生成膨胀归档的工具，用户已移到仓库外 `Music/Third_Party/Evihcra`。可以作为合成压力数据或 LZMA2 解码上限测试的来源，不是留出数据；未排期。

## 3. 仓库与工作区状态

- 分支 `main` = `6d09d01`，领先 `origin/main` 15 个提交，未推送。
- 工作区里只有本交接（`STATUS.md`、`HANDOFF.md`）待提交；其余都是永远不提交的未跟踪项：`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、各处 `__pycache__/`（这几项**还没进 `.gitignore`**，不要 `git add -A` / `git add .`，按文件名逐个 add）。`research/local/` 被忽略。
- **git 忽略的本地物品**（`research/local/`，本阶段新增的）：
  - `dev040-data/dev040/dev-trees.tar.zst`（dev 树 cargo、rustup，SHA256 `145b30a6…`）和清单；
  - `winflush/`：Windows 上解开的 cargo 树（`src/dup-local-dev-r1/cargo`）、各次计时的原始 jsonl（已复制进实验目录的不再需要）；
  - `p2-win/`：Windows 计时用的 `cargo-fastest.sarc`、`cargo-medium.sarc`，和一份 CLI 拷贝 `sa-copy.exe`（试验用，可删）；
  - `us2-fetch/20261211T065049Z-e4ecaa44/`：us2 取回的包、回执和解开的 `x/`；
  - `transfer-log.jsonl`：传输计时。
- `.in-tasks/`：印度任务回执（含服务器路径，不得提交）。
- 工作区是 CRLF（`core.autocrlf=true`），`git add` 时的 LF/CRLF 警告是正常的。新写的文件按所在目录习惯（多数 C++ 和 md 是 CRLF）。

## 4. holdout-r2 的细节（已完成，留作参考）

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
8. **结论出来以后，问用户要不要合并 `v1-freeze-prep`**：合并就是冻结（C 级），要用户明确同意。
   - holdout-r2 测的是 `322284c`，那个版本的格式还没冻结，但档位和写入端的逻辑与冻结分支相同。冻结只改了头部的标志位。
   - 如果 r2 的结论要求改档位或格式，先改，再重做冻结检查。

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
- Seed 映射修订 4（N = 74 472）。
  - `main` 上的格式**已冻结为 v1**：标志位 0，标志位 1 实验包被明确拒绝，库版本绑定在映射修订上（zstd 1.5.7、liblzma 5.8.4、LZMA SDK 26.06）。
  - 实际代码中的五档 trailer 级别（`core/solid/recipe.cpp:278`）为 `19 / 19 / 9 / 19 / 3`（`faster` 改为 zstd-15 后沿用默认 19；`ADR-0013`/`0015` 文档待同步更新）。

## 6. 构建、测试与环境

### 6.1 本机 MSVC（PowerShell 7）

- 编译器 PATH：`$env:PATH = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Tools\MSVC\14.51.36231\bin\Hostx64\x64;" + $env:PATH`（ASan 运行时也要它）。
- 全量 CTest 45 项超过 10 分钟，放后台跑。ASan：`cmake --build build/msvc-asan --config Debug --target seedarc_solid_tests`，然后 `ctest --test-dir build/msvc-asan -C Debug -R ^solid\.archive$`（LNK4300 /INCREMENTAL 提示是 ASan 链接的常态）。

```powershell
$env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
cmake --build build/msvc-sdk --config Release --parallel
ctest --test-dir build/msvc-sdk -C Release -E 'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
```

- `build/msvc-sdk` 有研究工具，全量 40 项（2026-12-08 全量 40/40，420 s，`--parallel 8`）。`build/msvc-vs2026-release` 没有研究工具。
- REF-002 后 `seedarc_solid_tests` 由 4 个源文件组成：`solid_tests.cpp`（内存内测试和 main）、`solid_archive_tests.cpp`、`solid_format_tests.cpp`、`solid_test_support.hpp`。CTest 名仍是 `solid.archive`。

### 6.2 WSL

- 克隆 `~/SeedArc-tune`，detached 在 `914bc33`，之后各提交的文件是从 Windows 工作区**复制**过去的（不是 git 同步），内容与 `6d09d01` 相同。新会话可以 `git fetch /mnt/c/Users/<用户>/Music/Clion/SeedArc main && git checkout --detach FETCH_HEAD` 对齐（会覆盖那些复制来的改动，它们都已提交在 Windows 上，可以放心覆盖，但先 `git status` 看一眼）。
  - 复制文件时 `tr -d '\r'`，HEAD 里是 CRLF 的文件再补回 CR（脚本见旧会话，思路：`git show HEAD:f | grep -q $'\r'`）。
  - 构建目录：`build/rel`（GCC Release）、`build/asan`（Clang ASan+UBSan）、`build/hk-tsan`（Clang TSan，静态 libstdc++，只编 `seedarc_solid_tests` 用）、`build/hk-fuzz`。先 `export VCPKG_ROOT=~/vcpkg`。
  - TSan：`TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build/hk-tsan -R '^solid\.archive$'`。
  - WSL 里没有 zstd、strace：解 dev 数据用 `/mnt/c/msys64/ucrt64/bin/zstd.exe -dc --long=27 <Windows 路径>`。
- 从 Git Bash 调 WSL 时要 `MSYS_NO_PATHCONV=1 wsl -e bash /mnt/c/...`，否则 `/mnt/c/...` 会被改写成 `C:/Program Files/Git/mnt/c/...`。从 PowerShell 调：`wsl -e bash <wslpath>`。
- 计时工具：`build/rel/research/tools/seedarc_decode_bench`（`ARCHIVE JOBS [REPS]` 只解码；`extract ARCHIVE OUT_DIR DECODE WRITE [REPS]` 整个解压），两个平台都有。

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
git -c core.autocrlf=false archive --format=zip -o <输出>/source.zip <提交> -- .gitattributes CMakeLists.txt CMakePresets.json vcpkg.json vcpkg-configuration.json LICENSE cli core tests fuzz third_party research/tools research/experiments/20261204-seed-r4-reference-main-001
```

- 一定要带 `.gitattributes`，并且关掉 autocrlf。打完核对：
  - `third_party/lzma-sdk`、`third_party/unicode-ucd` 的字节与 `git cat-file blob` 一致（SDK 本来就是 CRLF）；
  - `.cpp` 里没有 CRLF；
  - 大小约 1.5 MB、500 多个条目。
- 不要带整个 `research/datasets`、`research/experiments`：上次就是这样打出 14 MB，prepare 超时。
- **但 `research.core_identity` 要读 `research/experiments/20261204-seed-r4-reference-main-001/msvc-reference.json`**。跑全量测试时，上面的路径列表后面要加上这个目录。2026-12-10 漏了它，us2 白跑了一次。
- 冻结分支以后的源码包，还会带上 `tests/golden/v1` 和 `tests/golden/v1-bad`（都在 `tests` 下，不用另加），大约 1.7 MB。
- 要打包工作区里未提交的改动时，用临时索引的做法，见旧快照 §6.4。

## 7. 下一步（建议顺序）

> **2026-12-12 稍后补记**：本节大半已完成——7.0 的三台任务已取回并 clean；7.1 的 P5 已定（默认 `auto`）；7.4 第 1、2 项（REV-002 余项、文档漂移、`.gitignore`）已在 REV-002 第一至七轮做完并推送（至 `0739678`），us2 / 印度复核见 [rev002-servers](research/experiments/20261212-rev002-servers-main-001/record.md)。当前状态以 [STATUS.md](STATUS.md) 为准，本节只作历史快照。

### 7.0 运行中的服务器任务（2026-12-12 加，见 STATUS 第一条）

- us2 `20261211T170914Z-e9a80a75`、hk1 `20261211T170913Z-2a9f4377`、印度 `20261211T170927Z-ce946faf`（P5 测量 + 7-Zip 印度轮）。结束后先问用户再 fetch，结果写进对应实验记录。P5 的默认线程数按记录里预先登记的规则提建议，由用户定。
- 本机只做短构建和收集测试集（用户 2026-12-12）。

### 7.1 DES-003 P5：收尾多线程解压（下一件事）

计划见 [parallel-extract.md](research/ideas/parallel-extract.md) §9.2 P5 和 §7。要做的：

1. ~~**定默认线程数**~~ **已定（2026-12-12，用户"默认用 auto"，印度 P5 测量支持）并已改 CLI**。原先的数据：
   - Windows：写出线程是主要收益，1×4 已拿到大部分，8 以上收益很小（cargo：1×1 约 20 s，1×4 约 7 s，1×8 约 5 s，8×16 约 4.3–5 s）。
   - Linux（WSL）：多线程同样有收益（方案 A 之后仍然如此，因为提交时的读回和核对是 CPU 活），4×4 拿到大部分。
   - 单帧档（smaller、smallest 在这些树上）解码无法并行，写出线程仍有用。
   - 建议的候选：不给 `--jobs` 时取 min(处理器线程数, 8)，两个平台相同；内存预算默认可用内存的一半（已实现）。设计稿 §7 原先建议 Linux 默认 1，那是方案 A 之后 Python 模型的结论，真实程序的测量推翻了它，要向用户说明。
   - `verify` 也用同一个默认。
2. ~~写 ADR~~ **已做（2026-12-12，[ADR-0018](docs/decisions/0018-parallel-extract-verify.md)）**（新编号，接在现有 ADR 后）：并发策略（单读线程、按帧序交出、分道写出、最早错误优先、故障注入按线程转发、Windows 目录句柄规则）、默认值、`--jobs` 只影响速度不影响结果的承诺。
3. **印度复测**：用真实 CLI 测 1 / auto 线程的解压与校验（印度 4 vCPU）。要上传源码 zip，**上传前问用户**（写明文件名、大小）；按 in-long-task skill。源码 zip 打法见 §6.4（带 `research/experiments/20261204-seed-r4-reference-main-001`）。
4. **CLion 诊断**（2026-12-12 已查 DES-003 的 12 个文件，见 STATUS "DES-003 结项"；还差 DES-002 的 `.inc`、`safe_output_posix.cpp`、`solid_archive_tests.cpp`、`safe_output_posix_tests.cpp`）：本阶段改过的 C++ 文件 `core/solid/{decode,extract,solid_archive}.cpp`、`core/solid/decode.hpp`、`core/include/seedarc/solid_archive.hpp`、`core/filesystem/safe_output_{posix_file,posix_directory,directory,posix_tools}.inc`、`safe_output_internal.hpp`、`cli/main.cpp`、`tests/solid_format_tests.cpp`、`tests/solid_archive_tests.cpp`、`tests/safe_output_posix_tests.cpp`、`research/tools/decode_bench.cpp`。`errorsOnly=false`，先提醒用户把 IDE 放前台。
5. ~~更新 STATUS 和 docs~~ **已做（2026-12-12）**。原文：更新 STATUS 的 DES-002 / DES-003 行和 docs（`docs/architecture.md` 如提到解压是单线程）。
6. 可选：Windows 上剩余时间的拆分（多线程后约 5 s 里各部分占多少），和"Windows 不用杀毒时"的对照——那需要用户的机器设置，不要动杀毒软件。

### 7.2 7-Zip 对比（sevenzip-levels-r1）

- us2 那一轮（任务 `20261211T065049Z-e4ecaa44`）只完成 A 组第 1 轮，结论写在[记录](research/experiments/20261208-sevenzip-levels-main-001/record.md)末尾。原因：`run.py` 的 9 h 总时限，7-Zip `-mx9` 在 2 GB 内存的 us2 上压 520 MB 的 hard 树一直不结束（疑似换页，未测）。
- 那次测的是 `914bc33`：没有方案 A，也没有多线程解压，所以 SeedArc 解压一列（cargo 36–40 s）**已经不代表现在的 main**。
- 要重跑先问用户，建议：
  - 被测版本换成 `6d09d01` 之后（并带上 P5 定好的默认值），解压一列才有意义；
  - us2 上去掉 hard 树的 `-mx9`（或整个 hard 树只跑到 `-mx7`），并给 `run.py` 的每一步加单独时限，不要只有一个总时限；smallest 在 us2 上会因内存被拒，是预期的；
  - 或者改在印度跑（5.8 GiB 内存，计划本来就要印度一轮，估计约 5 h）。
- us2 上的数据 `~/seedarc-data/dev040/`（两个只读文件）保留着，可复用。

### 7.3 服务器清理（2026-12-12 已做，见 STATUS 第一条）

- 印度：本阶段三个任务和更早三个已取回的任务都已 clean；`~/seedarc-data/holdout-r2/` 已删；`apt-daily-upgrade.timer` 核对已重开。三个无回执的旧任务（`20261113T063828Z-4d057dfe`、`20261113T063828Z-9f117ba7`、`20261124T051435Z-cef36683`）按用户要求整个删除；印度 `~/long-tasks` 只剩已 clean 的任务和固定工具链。固定工具链任务 `20261123T123105Z-d5596074` 永远不要 clean。
- hk1：任务已 clean，`~/seedarc-data/hk1-pkg-20261211/` 已删；fuzz 最小化语料不并（用户选择）。
- us2：`20261211T065049Z-e4ecaa44` 和更早三个已取回的任务都已 clean；`~/seedarc-data/dev040/` 保留供 7-Zip 重跑。
- `clean` 要带 `--receipt`（fetch 时生成的 `.receipt.json`）。

### 7.4 其他

1. REV-002 剩余：Windows `safe_output_tests`（暂存 / DACL / 路径预算、`reserve_prefix` / `write_prefix`）；sanitizer 预设给 C 编译器加插桩；P1/P2 整改项见[审查报告](docs/review_results/SeedArc_全项目审查报告_2026-12-11.md)。
2. 文档卫生：README、`docs/archive-format.md`、`docs/architecture.md`、`docs/development.md`、`docs/testing.md`、ADR-0013~0016 的漂移；`.gitignore` 补 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`__pycache__/`（问用户）。
3. 推送 `main`：只在用户说时做。
4. SourceForge 7-Zip Bugs [#2748](https://sourceforge.net/p/sevenzip/bugs/2748/)：作者回复后用户贴回原文，翻译并拟回复。
5. 未排期：REF-004、Evihcra 实验、与 WinRAR / Bandizip 对比、按内容放帧边界。

## 8. 坑与经验（新增的在前）

- **Windows 上不要用 Git Bash 的 `date` 给程序计时**：多线程解压时 Git Bash 等 Windows 进程退出会凭空多出约 4 s（Python `subprocess` 测同一命令就没有）。用 Python 计时或程序内部计时（`seedarc_decode_bench` 打印的 `wall_s`）。
- **pwsh 升级会杀掉会话里的后台任务**，而且会话里的 PowerShell 工具失效，要换新会话；后台长任务尽量用能续跑的方式写。
- **Windows 目录句柄**：安全输出以不共享删除的方式打开目录；带 DELETE 权限的创建句柄开着时，别的线程打不开同一目录（错误 32）。多线程前先放掉 `make_directories` 留下的链。测试树必须有嵌套目录才测得到。
- **MSVC 的 `vector::resize` 会实例化元素的拷贝构造**：元素里有只能移动的成员（`std::map<…, SafeOutputFile>`）时，要把元素类型显式声明为只能移动，GCC / Clang 不报这个错。
- **临时撤掉修复验证测试时，替换要精确到那一行**：本阶段用 sed 撤 `main_.chain.clear();` 时连带撤了另外 4 处，多出一串无关失败。
- **上传大文件先切块并行**（rclone `--transfers 8`，服务器上拼接并核对 SHA256）；单流上传 us2 只有约 0.23–0.35 MB/s。
- **us2 只有约 1.9 GiB 内存**：smallest 打包会被拒，7-Zip `-mx9` 对大的难压数据会拖到时限。
- **`Copy-Item` 保留源文件的修改时间**：先退回旧代码验证测试会失败，再用 `Copy-Item` 把新文件拷回来，MSBuild 会认为目标文件比源文件新而不重编，测的仍是旧代码（FIX-001 时踩过）。拷回后先 `(Get-Item f).LastWriteTime = Get-Date`。
- **MSVC ASan 测试报 `0xc0000135` 并弹窗"找不到 clang_rt.asan_dynamic-x86_64.dll"**：在该命令里把 `VC/Tools/MSVC/<版本>/bin/Hostx64/x64` 放到 PATH 前面再跑 CTest；不改系统 PATH。

- **裁剪源码包前，先查测试会读哪些仓库路径**（`grep` 测试脚本里的 `experiments/` 之类）。漏了参照文件，测试会在 1 秒内失败，看起来像代码出了问题。
- **金样本的修改时间要取 100 ns 的整数倍**：NTFS 只存到 100 ns，Linux 存到 1 ns，否则两边写出的包不一样。C++ 里设置时间时，MSVC 的 `clock_cast<file_clock>` 会报"参数错误"，要按 1601 年起的 100 ns 刻度自己换算（见 `tests/golden/bad_samples.cpp` 的 `set_time`）。
- **给 fuzz 用的样本要小于 16 KiB**（`-max_len=16384`）。大块数据如果每块都打了编号，zstd 就压不小；换成不带编号的重复块就行。
- **服务器任务客户端的 `clean` 要带 `--receipt`**，参数是 fetch 时生成的 `.receipt.json`。
- **needrestart**：每天 06:00 UTC 前后的自动升级会重启 transient 任务单元，任务就会从头重跑。长任务要么避开这个时间窗，要么请用户先停定时器。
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

- 写于 2026-12-12。`main` = `6d09d01`（领先 `origin/main` 15 个提交，未推送）；工作区只有本次交接的 `STATUS.md`、`HANDOFF.md` 待提交，外加不提交的未跟踪项（§3）。
- 最后一次验证（P4，`6d09d01` 的内容）：WSL GCC Release 46/46、Clang ASan（solid、cli）19/19、Clang TSan `solid.archive` 1/1，三套 0 警告；MSVC Release 0 警告、45/45；P3 时 MSVC ASan `solid.archive` 1/1。CLion 未查。
- 本机没有挂着的后台进程（旧会话的 us2 轮询已结束）。
- 远端：2026-12-12 已清理（§7.3），没有在跑的任务。
- `docs/users_idea/` 本阶段没有复核；新会话开工前按 AGENTS.md §1.5 对照 STATUS 的已读快照查一次。

