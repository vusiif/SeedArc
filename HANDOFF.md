# SeedArc 交接快照

更新：2026-12-10，写于 v1 冻结准备全部完成之后、holdout-r2 仍在印度运行的时候。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS。上一版快照写于 2026-12-09（holdout-r2 启动时），可用 `git show 8f5eea5:HANDOFF.md` 查看。

## 0. 一句话现状

- **holdout-r2 已完成**（2026-12-10 补记）：印度任务 `20261209T153353Z-3b859500` 10:04 UTC 结束，退出码 0；结果已取回，**H1–H6 全部通过**（见实验记录"结果"）。用户已重开印度的 `apt-daily-upgrade.timer`（2026-12-10）。远端任务已清理，数据目录 `~/seedarc-data/holdout-r2/` 按用户要求保留（perceived-speed-r1 之后再问删不删）。用户随后说"合并冻结"：`v1-freeze-prep` 已非快进合并进 `main`，**v1 已冻结**（main 未推送）。以下是任务运行时的记录：
  - 独占模式，`--hours 48`、`--disk-gib 20`。
  - 2026-12-09 15:34 UTC 启动，预计 25–28 h，也就是约 12-10 17:00–20:00 UTC 结束。
  - 硬上限 48 h，即 12-11 15:34 UTC。
  - 12-10 02:10 UTC 查看时仍在运行。
  - 用户在任务期间停了印度的自动升级定时器；任务结束后**一定要提醒用户重新打开**（§4.4 第 5 步）。
- **v1 冻结准备已全部完成**，在分支 `v1-freeze-prep` 上，**已推送**到 origin（只作备份）。**2026-12-10 补记：已合并进 main，v1 已冻结**（原文：没有合并到 main：合并就是冻结，要等 holdout-r2 的结论，ADR-0017 的时机决定）。

  | 提交（`v1-freeze-prep`） | 内容 |
  | --- | --- |
  | `4443271` | hk1 任务为什么跑了两次（needrestart 加自动升级），以及暂停自动升级的做法 |
  | `4888a0a` | 冻结格式版本 1（ADR-0017 第 1–4 步）：头部标志位改为 0，拒绝标志位 1 的实验包，10 个金样本 |
  | `c0ce437` | WSL 上的核对记录 |
  | `4a7a6eb` | us2 全量验收和 hk1 fuzz 通过 |
  | `c910c9f` | 25 个坏包样例 |
  | `f8c2236` | CLion 诊断 |

- `main` = origin/main = `8f5eea5`（上一版交接快照）。
- 2026-12-10 用户又暂停了本机的长任务（"暂时先不在本机运行需要长时间的任务"）；短检查可以照做，长的放 us2 / hk1。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)、STATUS 顶部"当前基线"的各条，再看 `git status --short`（§3）。
2. 用户方向：[用户思想汇总](docs/user-vision.md)，加本文件 §2。
3. holdout-r2：
   - [计划](research/ideas/holdout-r2.md)：§2 预先登记的判定（H1–H6），§7 用户决定；
   - [数据集记录](research/datasets/holdout-r2.md)：7 个池、两次建库、排除规则；
   - [实验记录](research/experiments/20261208-holdout-r2-main-001/record.md)："运行经过"一节写到任务启动为止。
4. tier-fix-r1：[实验记录](research/experiments/20261208-tier-fix-main-001/record.md)，[ADR-0013](docs/decisions/0013-preference-tiers.md) 修订 3（文件末尾）。
5. 冻结：[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)，末尾"实施记录"写着每一步的证据；服务器验收见 [v1-freeze-check 记录](research/experiments/20261210-v1-freeze-check-main-001/record.md)。7-Zip：[计划](research/ideas/sevenzip-levels-r1.md)，[记录](research/experiments/20261208-sevenzip-levels-main-001/record.md)。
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

- 当前分支 `v1-freeze-prep`（`f8c2236`），跟踪 origin/v1-freeze-prep，已推送。`main` 和 origin/main 都在 `8f5eea5`。
- 未提交的改动：以 `git status` 为准（本交接文件若未提交，也在其中）。
- **git 忽略的本地物品**还有 `research/local/frz-check/`：冻结检查的输入和取回的结果。其中 `hk1/fetched/x/results/corpus-min-*.tar.gz` 是合并后的 fuzz 语料。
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
  - `main` 上的格式仍是版本 1 的实验格式（头部标志位 1）。
  - `v1-freeze-prep` 上已经冻结：标志位 0，标志位 1 被拒绝，库版本绑定在映射修订上（zstd 1.5.7、liblzma 5.8.4、LZMA SDK 26.06）。
  - 合并后才算正式冻结。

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

- 原生克隆在 `~/SeedArc*`。本会话用 `~/SeedArc-tune`，通过 `git fetch /mnt/c/.../SeedArc <分支>` 同步，现在 detached 在 `f8c2236`，没有未提交的改动。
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

0. **等待期间正在做的**（用户 2026-12-10 "从简单到复杂，一个一个来吧"）：
   1. 推送 `v1-freeze-prep` 作备份（已做）；
   2. 更新本交接文件（本次）；
   3. 把"逐字节可复现"的承诺和边界写进 [user-vision](docs/user-vision.md)；
   4. 把 hk1 合并后的 fuzz 语料并进 `fuzz/corpus/`（solid 47、path 782）；
   5. ~~修改时间精度~~：已定（默认 100 ns，`--exact-times`）并实现；us2 复跑已通过（`20261210T052258Z-f6ab372a`）；CLion 诊断也已完成（0 error）。
1. **等 holdout-r2 跑完**，按 §4.4 取回、判定、写结果（取回、clean 都要先问），然后问要不要合并冻结分支。
   - 之后在印度跑 **perceived-speed-r1**（[计划](research/ideas/perceived-speed-r1.md)，用户 2026-12-10 "都按推荐"）：列清单、单文件预览、全量解压的用时，对照 7-Zip，只量不改。
2. **推送 main**：要等用户说。
3. **7-Zip 五档对照**（[计划](research/ideas/sevenzip-levels-r1.md)，脚本已写，WSL 冒烟通过）：
   - 印度、us2 各跑一遍，印度约 5 h；
   - us2 没有 dev 数据，要从印度下 `dev-trees.tar.zst`（131 MB）再传上去，每次都要问；
   - 也可以考虑走 PikPak；
   - 被测 SeedArc 用 `322284c` 或更新的已提交版本。
4. **v1 冻结**：准备工作和全部检查都已完成（§0），只差合并。
5. **源文件拆分**：REF-003（`safe_output.cpp` 1245 行、`safe_output_posix.cpp` 1000 行）放在 v1 冻结验收之后，是安全边界，要全套验证；REF-004 可选。见[瘦身指导 §8](docs/source-slimming-guide.md)。
6. 未排期：
   - Evihcra 实验；
   - WSL 的 `~/tune-data` 已删（2026-12-11，用户同意）；`~/SeedArc-tune` 仍作 WSL 构建用，保留；
   - 两个 SDK 问题已由用户在 2026-12-10 报到 SourceForge 7-Zip Bugs [#2748](https://sourceforge.net/p/sevenzip/bugs/2748/)。作者回复后：用户贴回原文，翻译并拟回复，用户看过再发；上游修好后，按 `third_party/lzma-sdk/UPSTREAM.md` 评估能否去掉本地补丁（换 SDK 版本属于新的编码器取值）；
   - 与 WinRAR、Bandizip 在本机对比；
   - 按内容放帧边界的研究。

## 8. 坑与经验（新增的在前）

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

- 写于 2026-12-10。HEAD `f8c2236`（`v1-freeze-prep`，已推送）；`main` = origin/main = `8f5eea5`。
- 远端：
  - 印度任务 `20261209T153353Z-3b859500` 运行中（02:10 UTC 查看）；印度的自动升级定时器被用户停着；
  - 固定工具链任务保留未动；
  - us2 的两个冻结检查任务、hk1 的 fuzz 任务都已取回并 clean。
- 本机没有挂着的后台进程。
- `docs/users_idea/` 两份原稿复核，没有变化（`368ad5b9…`、`550dd2ba…`）。
- 冻结分支已在 MSVC、WSL GCC 15、Clang 21 ASan+UBSan、us2 GCC 14 / Clang 20（ASan+UBSan、TSan）上验证，hk1 fuzz 2 h 10 min，CLion 诊断也已做完。
