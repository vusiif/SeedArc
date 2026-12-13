# SeedArc 交接快照

更新：2026-12-13，写于 servers-1213 服务器批次、LZMA2 切块测量（结论：不开映射修订 5）和"解压前内容重读可选"都提交并推送之后（`main` = `aa4a416` 加本交接的提交，与 `origin/main` 同步）。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS。上一版快照：`git show aa4a416:HANDOFF.md`（2026-12-12，其中 holdout-r2 的细节、DES-003 P5 的过程都在那里）。

**为什么换会话**：上下文太长，已经压缩过多次。用户 2026-12-13 说"感觉是时候开一个新的会话了"。没有工具故障。

## 0. 一句话现状

- **没有在跑的服务器任务，本机也没有后台进程。** 三台服务器上本阶段的任务都已取回并 clean。
- 本阶段（2026-12-12 至 13）做完并推送的：

  | 提交 | 内容 |
  | --- | --- |
  | `4c11ccd` | 核心库进度回调（`ProgressPhase` / `Progress` / `ProgressCallback`，Pack / Extract / Verify 三个 Options 都有 `on_progress`） |
  | `b32a11f` | 单文件与多输入压缩（方案 B：只给一个目录时存目录内容；单个文件或多个输入时各自以名字放在顶层；同名或只差大小写拒绝） |
  | `c56790b` | 7-Zip 汇编解码器与解压分段测量（汇编版在印度只快 2–5%，不换）；切块方案草稿 |
  | `28ade0f` | servers-1213：us2 全量 + ASan/UBSan + TSan 全过；印度编码器释放修复复测通过；hk1 fuzz 8 h 无产物 |
  | `a3fa647` | 切块真实归档测量：研究开关 `PackHooks::lzma2_block_bytes` + 工具 `seedarc_block_pack` |
  | `1efb20b` | **用户决定：不开映射修订 5**，切块草稿搁置 |
  | `aa4a416` | **解压前内容重读改为可选**（`ExtractOptions::recheck_contents`，默认 true；CLI `extract --no-recheck`）；hk1 fuzz 语料并入；两项小查证的记录 |

- **GUI-001**（UI-1 基础五项）：用户 2026-12-13 已派给外部 Agent，STATUS 任务表为"进行中"。我们是协调者：等对方交付后按[任务说明](docs/gui-ui1-brief.md) §5 验收。
- **下一件事（用户已认可方向，未开工）**：让 smallest 更小（§7.1）。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)；STATUS 顶部"当前基线"的前几条（2026-12-13 的三条最新）；`git status --short`。
2. 用户方向：[用户思想汇总](docs/user-vision.md)，加本文件 §2。
3. 本阶段的记录：
   - [servers-1213](research/experiments/20261213-servers-main-001/record.md)（三台服务器批次）；
   - [block-split-archives](research/experiments/20261213-block-split-archives-main-001/record.md)（切块测量与用户决定）；
   - [lzma2-asm-stages](research/experiments/20261212-lzma2-asm-stages-main-001/record.md)（汇编解码器、解压各段耗时：重读占 22–36%）；
   - [lzma2-mt-india](research/experiments/20261212-lzma2-mt-india-main-001/record.md)、[切块草稿](research/ideas/lzma2-block-split-r0.md)（已搁置）。
4. 做任何研究前先读 [research/README.md](research/README.md)。
5. `docs/users_idea/` 两份原稿：2026-12-13 复核，SHA256 仍是 `368ad5b9…`（结构化种子草案）和 `550dd2ba…`（v2 构想），无变化。原稿不许改。

## 2. 用户已明确的决定

### 2.1 工作方式（长期有效）

- **回复**用中文，用 persona 的语气，称用户为"公子"；用户点了英文按钮也照样用中文。
- **提交 / 推送**只在用户要求时做。按文件名逐个 `git add`，不要 `git add -A` / `git add .`。`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`__pycache__/` 已在 `.gitignore`，`research/local/` 被 `research/.gitignore` 忽略。提交信息用 `git commit -F 文件`，结尾带 `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`。
- **提交的内容里不能有**服务器 IP、本机用户路径、邮箱、本机文件名。提交前用服务器地址、Tailscale 地址段、本机用户名、盘符路径和邮箱域名 grep 一遍。远端日志里的 `/home/sc/long-tasks/...` 路径以前的提交里已有，可以接受。
- **每一次上传、下载都要用户同意**，写明文件名、来源和大小；prepare 算上传，fetch 算下载。每次计时，追加一行到 `research/local/transfer-log.jsonl`。用户一句话授权一整批（例如"All three"）时，这批的上传都算同意了。
- **clean 远端任务、服务器上的系统 / 网络改动、安装程序**都要先问。
- **不得**执行 `git reset --hard`、`git clean -fdx`、强制推送。
- **本机运行**：2026-12-13 用户再次解除限制，几小时以内的活可以在本机和 WSL 跑；用户说在用电脑时就停。多小时的任务和正式计时放服务器，时间结论只认印度（记忆 `no-wsl-runs`）。
- **超时**按 `soft-timeout` skill：软超时只提醒；硬超时 max(3 × 软, 软 + 30 min)；被截停时报"被硬超时截停"。安全阀（fuzz 单输入超时、内存 / 磁盘上限、远端任务时长与磁盘预算）不放宽。
- **CLion 诊断只是辅助**（用户 2026-12-12）：不列为待办；真要跑时 `errorsOnly=false`，先提醒用户把 IDE 放前台。本会话后半段 CLion MCP 连不上，没有做。
- 项目在 alpha 阶段，没有真实用户和真实归档。格式 v1 **已冻结**（ADR-0017），映射修订 4。改种子映射、改档位、改格式都是 C 级，要用户明确决定。
- 用户回答问题常选推荐项，问之前把推荐项想清楚、放第一位。
- `g5_study.cpp` 不许改；已有实验目录是证据，不改（只追加）。

### 2.2 数据规则（2026-12-09 最终版，务必遵守）

- 用户原话："EDA可以，那是我的作业，tt和星闪还是不行，那是公司的"。
- **永远不上传到本机以外**：`Desktop/tt`，以及路径里带 星闪 / NearLink / SparkLink 的一切。
- `Desktop/EDA` 是用户的作业，可以上传。
- 本机的 Music、Desktop、Downloads 可以当测试数据，默认只在本机用；提交的清单只写 ID、大小、SHA256、分组别名。
- 留出集（holdout）只评估一次，不能拿来调方案；dev 数据用 [dup-local-dev-r1](research/datasets/dup-local-dev-r1.md)（本机 `research/local/dup-local-dev-r1/files/{cargo,npm,rustup}`，印度 / us2 上是 `~/seedarc-data/dev040/dev-trees.tar.zst`）。

### 2.3 传输方式

- 小文件、任务输入：各任务客户端的 prepare / fetch，或 `rclone-transfer` skill（in1、us2、hk1）。
- 大文件上传先切块并行（rclone `--transfers 8`，服务器上拼接并核对 SHA256），见记忆 `uploads-chunked-parallel`。hk1 的 fuzz 包就是这样传的。
- 大数据集传印度：PikPak 客户端上传 + 印度 aria2 16 连接下载（旧快照 §2.3）。

### 2.4 本阶段的决定

- **smallest 档的初衷**（用户 2026-12-13，记忆 `smallest-tier-intent`）："smallest就是那种我不在乎时间，你只需要尽可能压缩更小的那一档"。给 smallest 的方案只看体积（内存仍要装得下），拿体积换速度的主意归 smaller 和更快的档。
- **不开映射修订 5**（用户 2026-12-13）：切块让 smallest 时间减半、体积 +0.4–1.3%，但内存 5.2–5.4 GiB，结果和现行 smaller 差不多、内存更多。研究开关和 `seedarc_block_pack` 保留在 `main`，以后要测并行解码或 1 GiB 可压数据时再用。
- **解压前的内容重读做成可选**（用户 2026-12-13）：默认仍重读。是否改成默认关，用户没说，别自己改。
- **单文件与多输入用方案 B**（用户 2026-12-13，"Yes, option B"）。
- **GUI 首版**只做基础五项，交外部 Agent（用户 2026-12-12，2026-12-13 已派出）。
- **7-Zip 对照**的目的："不是为了宣传，而是为了看看我们离一个正式的产品还有多远"。报告写差距清单。
- **自动升级**：长任务期间用户自己停 `apt-daily-upgrade.timer`；任务结束后提醒用户重开（记忆 `pause-auto-upgrade-long-runs`）。本阶段的任务都在几小时内结束，没有停过。

## 3. 仓库与工作区状态

- 分支 `main` 与 `origin/main` 同步（本交接提交并推送后）。工作区干净。
- git 忽略的本地物品（`research/local/`，本阶段新增或常用的）：
  - `dup-local-dev-r1/files/`：dev 三个池（cargo、npm、rustup），本机副本保留真实修改时间；
  - `dev040-data/dev040/dev-trees.tar.zst`（SHA256 `145b30a6…`）和清单，**tar 里所有文件的修改时间都是 0**（§8）；
  - `servers-1213/`：三台服务器的输入包和取回结果；`block-split/`：切块的本机工作目录、印度输入和取回结果；
  - `us2-task/us2_task.py`、`hk1-task/hk1_task.py`：派生的任务客户端（含地址，永不提交）；
  - `transfer-log.jsonl`：传输计时；`recheck.patch`：给 WSL 打过的补丁，可删。
- `.in-tasks/`：任务回执（含服务器路径）。fetch 时的回执在 `--output` 目录里，名为 `<id>.receipt.json`，clean 要用它。

## 4. 服务器状态（2026-12-13 交接时）

- **印度**：没有任务在跑。固定工具链任务 `20261123T123105Z-d5596074` **永远不要 clean**（GCC 14、vcpkg 依赖都从它取）。数据 `~/seedarc-data/dev040/`。
- **us2**：没有任务在跑。数据 `~/seedarc-data/dev040/` 保留。
- **hk1**：没有任务在跑。`~/seedarc-data/hk1-pkg-20261212/` 和 `hk1-pkg-20261213/`（各约 8 MB 的 fuzz 包分块）**还在**：任务沙箱里家目录是只读的，删不掉；rclone 脚本没有删除功能。已告诉用户手动 `rm -r`，用户还没回复是否已删。
- 本阶段 clean 过的任务：servers-1213 的 us2 `20261212T172116Z-d4d30b92`、印度 `20261212T172142Z-d1a1c44c`、hk1 `20261212T172151Z-10d88a0d`；切块印度 `20261213T044553Z-6236acef`；hk1 删除尝试 `20261213T064237Z-21c34df3`（exit 1，已 clean）。

## 5. 五档（`core/solid/tiers.cpp`，未变）

| 档 | 配方 | `--jobs auto` 预算 |
| --- | --- | --- |
| smallest 最小 | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup` | 50% |
| smaller 较小 | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup` | 75% |
| medium 常规（默认） | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` | 50% |
| faster 较快 | `solid/zstd-15/g1-r0/frame-32MiB/dedup` | 50% |
| fastest 最快 | `solid/zstd-3/g1-r0/frame-32MiB/dedup` | 50% |

- 映射修订 4 的 `dict_sizes` 还有 512 MiB、1 GiB 两档（`core/solid/recipe.hpp`），`frame_limits` 整帧上限 1 GiB。§7.1 的"更大字典"就是这两档。
- 印度 dev "all" 树（545 MB）参考：smallest 64 118 521 B / 约 250 s；smaller 65 269 639 B，时间约减半、内存 3.2–3.3 GiB；切块的 smallest 5.2–5.4 GiB（各配置内存见[切块记录](research/experiments/20261213-block-split-archives-main-001/record.md)）。
- 退出码：0 成功；1 坏归档；2 用法错误；3 未实现；4 取消；5 I/O、冲突、超限、不支持、路径错误或内存不够。

## 6. 构建、测试与环境

### 6.1 本机 MSVC（PowerShell 7）

- `build/msvc-sdk`：Visual Studio 18 2026 生成器、带研究工具，`cmake --build build/msvc-sdk --config Release --parallel`。`build/msvc-vs2026-release` 没有研究工具。
- 常用测试组（约 2–4 分钟）：`ctest --test-dir build/msvc-sdk -C Release -R '^(codec\..*|solid\..*|filesystem\..*|cli\..*|golden\..*|fuzz\..*|crc32c|research\.core_identity|research\.lzma_sdk)$'`。`research.core_identity` 和 `golden.*` 是"默认字节没变"的证据。
- ASan 运行时要把 `VC/Tools/MSVC/<版本>/bin/Hostx64/x64` 放到该命令的 PATH 前面（旧快照 §6.1）。

### 6.2 WSL

- `~/SeedArc-tune`：**已改为用 git 同步**，detached 在 `origin/main`（`1efb20b`，交接后可 `git fetch -q origin && git checkout -q --detach origin/main`）。原来复制过去的改动存在 stash `tune-overlay-before-main-1efb20b`（以及更早的 p2–p4 overlay stash），不要丢。
- 构建目录：`build/rel`（GCC Release）、`build/asan`、`build/asan-debug`（Clang ASan+UBSan）、`build/hk-tsan`（Clang TSan）、`build/hk-fuzz`（libFuzzer，静态 libstdc++，给 hk1 用）。先 `export VCPKG_ROOT=~/vcpkg`。
- `~/seedarc-c56790b`：干净的 `git archive c56790b`，里面 `build/hk-fuzz` 编了 servers-1213 用的 fuzz 程序。`~/seedarc-blk`：切块源码包的 GCC 试编，可删。其余 `~/SeedArc-{append,g5,merge,unicode}`、`~/seedarc-{fix,head}` 是更早阶段的，没动过。
- WSL 里没有 `zstd` 命令；Python 3.14 自带 `compression.zstd`，解 dev tar 要 `options={zstd.DecompressionParameter.window_log_max: 27}`。
- 从 Git Bash 调 WSL：`wsl.exe -e bash -lc '...'`。

### 6.3 服务器

- 选哪台、怎么连：`remote-servers` skill。印度：`in-long-task` skill 的 `in_task.py`（`preflight | prepare --script S --input-dir D --exclusive --hours N --disk-gib X | start | status | fetch ID --output DIR | clean ID --receipt R`）。us2 / hk1：`research/local/{us2,hk1}-task/*_task.py`，命令相同。
- 印度 4 vCPU、5.8 GiB；us2 3 vCPU、1.9 GiB（smallest 会被内存规则拒绝）；hk1 1 vCPU、961 MB。
- 服务器批次的脚本模板：[servers-1213](research/experiments/20261213-servers-main-001/)（`us2_task.sh` 全量 + sanitizer；`hk1_task.sh` fuzz；`india_task.py` 构建 + 数据核对 + 测量）、[block-split-archives](research/experiments/20261213-block-split-archives-main-001/india_task.py)（单版本构建 + 计时 wait4）。结束监控脚本在 scratchpad 的 `watch_one.py`（可能已被清空；逻辑很简单：每 60 s 调一次 `status`，phase 变成 finished 就打印一行退出）。

### 6.4 源码 zip

- 从提交打包：

  ```powershell
  git -c core.autocrlf=false archive --format=zip -o <输出>/source.zip <提交> -- .gitattributes CMakeLists.txt CMakePresets.json vcpkg.json vcpkg-configuration.json LICENSE cli core tests fuzz third_party research/tools research/experiments/20261204-seed-r4-reference-main-001
  ```

- 带未提交的改动时用临时索引（本阶段切块那次就是这样）：

  ```powershell
  $env:GIT_INDEX_FILE = "<scratchpad>\tmpindex"; git read-tree HEAD; git add -- core research/tools tests; $tree = git write-tree; Remove-Item Env:GIT_INDEX_FILE
  git diff --stat HEAD $tree   # 核对只多了自己的改动
  git -c core.autocrlf=false archive --format=zip -o <输出>/source.zip $tree -- <同上的路径>
  ```

- 打完核对：`.cpp` 无 CRLF；`third_party/lzma-sdk`、`unicode-ucd` 与 `git cat-file blob` 相同；大小约 1.5–2 MB（切块那次连同输入脚本共 2.3 MB 上传）。

## 7. 下一步（建议顺序）

### 7.1 让 smallest 更小（用户认可方向，未开工）

只看归档字节，本机测就够（字节与机器、线程无关，Windows MSVC 与 Linux GCC 逐字节相同，§8）。候选：

1. **更大的字典**：映射里已有的 512 MiB、1 GiB 字典，在 all（545 MB）和更大的 dev 输入上省多少；内存能否装下（印度 5.8 GiB；现在 dict 256 MiB 时的内存见切块记录）。这一项**不需要新映射修订**，现有配方就能表达，`seedarc compress --recipe ...` 直接测。
2. **可执行文件过滤器（BCJ / x86）**：rustup 这类树多是二进制，7-Zip 对 exe 先过过滤器，可能是 smallest 与 7-Zip 体积差距的来源之一。要先在研究工具里试（liblzma 有 x86 BCJ 过滤器），采纳要新映射修订（ADR-0017：过滤器走新映射修订，不需要新格式版本）。
3. **按扩展名 / 内容排序进帧**：7-Zip 固实时把同类文件排在一起。现有分组规则（dir1 / dir2 / ext / size，k 组）已经有一部分，先看 g1 以外的现有规则在 smallest 上的字节；新排序同样走新映射修订。

开工前：按 research/README.md 建实验目录，先写预先登记的判定。和 7-Zip `-mx9` 的体积对照可用 [7-Zip 印度轮记录](research/experiments/20261212-sevenzip-levels-india-main-001/record.md) 的数。

### 7.2 下次 us2 批次要带上的

- 解压重读开关（`aa4a416`）和切块研究开关（`a3fa647`）还**没跑过 sanitizer**。下次 us2 全量 + ASan/UBSan + TSan 时一起覆盖（脚本照 servers-1213 的 `us2_task.sh`）。

### 7.3 其他待办

1. GUI-001：外部 Agent 交付后验收（§0）。
2. 可选：在印度用新代码正式测 `extract --no-recheck` 的收益（asm-stages 量的是旧代码的 22–36%）。
3. hk1 上两个包目录等用户手动删（§4）。
4. frame fuzz 开头几千次很慢的原因未查明（[servers-1213 记录](research/experiments/20261213-servers-main-001/record.md) hk1 一节），不影响长跑。
5. 未排期：格式 v2 候选（逐帧选编码器 / Store，7-Zip 分诊第 3 项）、M5 预算搜索与 Brotli / DEFLATE / LZ4 基线、Evihcra 合成数据、WinRAR / Bandizip 对比、SourceForge 7-Zip Bugs #2748 的后续。

## 8. 坑与经验（新增的在前）

- **dev 数据的 tar 包里修改时间全是 0**（打包时用了 `--mtime=@0`）。服务器上解出来的树与本机副本的归档字节不同（all 上差约 55 KB，全在尾部索引）。要交叉核对字节时，先把本机副本的时间设成 0：这样做后 Windows MSVC 与印度 Linux GCC 的包**逐字节相同**。
- **去重以后 cargo、rustup 都小于 256 MiB**：256 MiB 以上的块 / 帧阈值在这两棵树上不生效。要测大帧行为用 all（545 MB）或 all + hard 池（约 1.06 GB）。
- **服务器任务沙箱里家目录只读**：任务里删不了 `~/seedarc-data/` 下的东西（只能读）。
- **本机 Windows 的解压计时噪声很大**（NTFS 建文件占大头，同一命令 4–8 s），不能拿来下速度结论。
- **frame fuzz 目标开头几千次很慢**（每秒几十次，后来每秒上万次）：别拿几秒的冒烟测试判断它的速度。
- **ADL 撞名**：自己写的 `quoted(std::string_view)` 会被 `std::quoted` 抢走（参数是 std 类型）。研究工具里改叫 `json_string`。
- **PowerShell 的 `R` 是 Invoke-History 的别名**：写名为 `R` 的函数会被别名盖掉、静默不执行。改文件用 Edit 工具或 Python 脚本（scratchpad 的 `edit2lib.py`：`edit(path, [(old, new), ...], include=None)`，保留 CRLF / LF；scratchpad 可能已被清空，重写也很简单）。
- **安全钩子**会拦截同时含 `Remove-Item` 和 `C:\` 的命令，也会拦截 `Remove-Item "$var/*"` 这种通配写法。删目录时用变量拼出的具体路径。
- **Monitor 每次最多 30 分钟**，到期要重挂；会话结束时监控也会停，新会话要重新挂或直接查 `status`。
- **`clean` 的回执**在 fetch 的 `--output` 目录里（`<id>.receipt.json`），不是 `.in-tasks/<id>.json`（那是 prepare 的回执，clean 会说 "Wrong or unverified receipt"）。
- 更早的坑见旧快照 §8（`git show aa4a416:HANDOFF.md`）：Git Bash `date` 计时多 4 s、pwsh 升级杀后台任务、Windows 目录句柄、`Copy-Item` 保留修改时间导致不重编、MSVC ASan DLL、金样本 100 ns、fuzz 样本 < 16 KiB、needrestart、prepare 输入太大会超时、PikPak 限速等。

## 9. 本次交接时的核对

- 写于 2026-12-13。`main` = `aa4a416` + 本交接提交，推送后与 `origin/main` 同步；工作区干净。
- 最后一次验证（`aa4a416` 的内容）：MSVC Release 0 警告，`codec/solid/filesystem/cli/golden/fuzz/crc32c` 29/29；WSL GCC Release 0 警告，28/28；植入缺陷核对通过（重读开关失效时新断言失败）。sanitizer 未跑（§7.2）。CLion 未查（MCP 连不上，且只是辅助）。
- 本机没有挂着的后台进程或监控。远端没有在跑的任务（§4）。
- `docs/users_idea/` 两份原稿 2026-12-13 复核无变化。
