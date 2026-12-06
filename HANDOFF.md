# SeedArc 交接快照

更新：2026-12-06。约束规则（ADR-0013 修订 2）已实现并通过本机与 us2 的检查，T4 已在印度跑完。**补记**：用户定了快解压保留 128 MiB 帧，随后两项都已提交并推送（`1397340` core、`d86cd00` T4 + docs，加一个 STATUS 补记提交）。下文 §0、§3、§9 里的"未提交"和 HEAD `d5a171c` 是写这份快照时的状态，已过时；§7 从第 3 条（留出集）往下看。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**，顶部"当前基线"里的头几条最新：约束规则与 T4、E2、P7、Seed 修订 4、P6、P5。本文件只是交接快照，不是任务台账；领任务、记结果、记阻塞都写进 STATUS。上一版快照写于 2026-12-04 P4 之后（`02fc253` / `b98ab54`），可以用 `git show 71bef1a:HANDOFF.md` 查看。其中仍然有效的内容，本文保留了摘要。

## 0. 一句话现状

- **搬进 core 已全部完成**，计划见 [docs/core-port-plan.md](docs/core-port-plan.md)：
  - P5（`01ce8a4`）：去掉工程开销，字节不变。
  - P6 + Seed 修订 4（`27c4dbc`）：格式版本 1，配方稠密编号。
  - P7（`8ff9621`）：多代追加、合并、选择解压。
  - 每一步都有对应的 docs 提交，全部已推送。
- **E2 已完成，判定不通过**（`4523caf`）。用户随后决定彻底放弃"打包时间上限"约束（`d5a171c`）。
- **约束规则已实现，未提交**：`--fast-decode`、`--max-extract`、`--max-decode-memory`、`--max-pack-memory`，规则修订 1。检查结果：
  - 本机 MSVC 全量 CTest 40/40；
  - us2 GCC 14 25/25，ASan+UBSan 27/27，TSan 5/5，sanitizer 报告为 0。
- **T4 已完成，未提交**：24 个"情形 × 树"中 20 个通过，其余 4 个的原因已查明，规则全部保留（快解压 128 MiB 帧由用户 2026-12-06 定为保留）。
- 远端没有运行中的任务，所有任务都已取回并 clean。本机没有挂着的后台进程。
- 冻结顺序（用户 2026-12-02 定）：搬进 core → E2、T4 → 留出集 → 冻结格式。现在走到"T4 收尾 → 留出集"这一步。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)、STATUS 顶部的几条，再看 `git status --short`。工作区的情况见 §3。
2. 用户的方向：[用户思想汇总](docs/user-vision.md)，再加本文件 §2。
3. 约束规则：[ADR-0013](docs/decisions/0013-preference-tiers.md) 修订 2（文件末尾）、[preference-search-r1](research/ideas/preference-search-r1.md) §3（约束列表，记有放弃打包时间上限）和 §6（实验表）。
4. 格式：[ADR-0014](docs/decisions/0014-format-version-1.md)（版本 1）、[ADR-0015](docs/decisions/0015-dense-seed-mapping.md)（Seed 修订 4，稠密编号）、[ADR-0016](docs/decisions/0016-appended-generations.md)（多代）。
5. 实验记录：[T4](research/experiments/20261206-t4-constraint-rules-main-001/record.md)、[E2](research/experiments/20261205-e2-time-predict-main-001/record.md)。
6. 做任何研究之前，先读 [research/README.md](research/README.md)。
7. `docs/users_idea/` 有两份原稿。2026-12-06 交接时复核，SHA256 仍是 `368ad5b9…`（结构化种子草案）和 `550dd2ba…`（v2 构想），没有变化。原稿不许改；做关键设计之前和交接时都要再核对。

## 2. 用户已明确的决定

### 2.1 工作方式（长期有效）

- **只在用户要求时才提交或推送**（用户通常说 "Commit and push"）。以下内容永远不提交：`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`research/scripts/__pycache__/`、`research/local/`（git 已忽略）。
- **提交的内容里不能有服务器 IP、本机用户路径和邮箱**，日志和脚本也不行。
  - 回执里有服务器地址，所以只放 git 忽略的目录：`.in-tasks/` 和 `research/local/`。
  - 远端日志复制进实验目录时，路径要换成占位符：`<TASK_WORK>`、`<TASK_RESULTS>`、`<fixed-toolchain-task>/work`、`<server-data>`、`<home>`。复制完用 grep 查一遍。
- **每一次上传、每一次下载都要用户单独同意**。请求时写明文件名、来源（本机 / 哪台服务器）和大小。prepare 算上传，fetch 算下载。
- **每次传输都计时**，追加一行到 `research/local/transfer-log.jsonl`，字段为 time、direction、tool、what、bytes、files、seconds、host。
- 只上传源码 zip 和脚本，**不上传用户数据**。服务器上已有 dev 数据的副本：印度在 `~/seedarc-data/dev040`，文件 `dev-trees.tar.zst` 加清单。
- 本机的 Music、Desktop、Downloads 可以当测试数据（用户 2026-12-04 同意），但只在本机用；提交的记录里只写类别、大小、数量，不写路径。Music 下面就是本仓库，要排除。
- **本机运行**：只要不是好几个小时的任务都可以跑，全量 CTest 约 13 min 也可以；几小时的任务和正式计时放服务器。时间结论只认印度。用户说自己忙时，本机和 WSL 的运行一律停下。
- 服务器上的系统或网络改动要先得到明确同意。
- **CLion 检查延后到发布前**。到时调用要传 `errorsOnly=false`。本会话里 CLion MCP 连不上（ECONNREFUSED）。
- 全局超时规则（`soft-timeout` skill）：软超时只提醒；硬超时取 max(3 × 软, 软 + 30 min)；被截停时报成"被硬超时截停"。安全阀不放宽。
- 不得执行 `git reset --hard`、`git clean -fdx` 或强制推送。
- 提交信息结尾带 `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`。
- 回复用中文，用 persona 的语气，称用户为"公子"。用户点了英文按钮也照样用中文回复。
- SeedArc 会话里不处理 EDA 课程的事；Desktop 下的 `EDA` 文件夹可以当测试数据。
- 项目在 alpha 阶段，没有真实用户，也没有真实归档。被取代的格式和实验可以早删。
- 用户回答问题常选带 "(Recommended)" 的选项。问之前先把推荐项想清楚、放在第一位。

### 2.2 本轮（2026-12-05 至 12-06）新定的

- **E2**：用户选模型"字节数 + 文件数"，判定标准是"45 个情形 ≥ 90% 在 ±30% 以内，且没有超过 2 倍的"，范围是"印度 + 本机"。结果不通过。
- **放弃打包时间上限**（用户："没办法，这个估计是做不到的，bandizip显示的时间都是不准的"，又说"同意，记进去吧"）。
  - 不再试抽样试压之类的估计方法。
  - 打包时只显示已处理字节和已用时间，不显示剩余时间。
  - 已记入 r1 §3 和 E2 记录。
- **约束规则**（用户选的都是推荐项）：
  - 四条都做（"All four"）。
  - 提取上限取"不超过 Z 的最大帧"（"Largest frame ≤ Z"）。
  - 压缩内存用新的单独选项（"New separate option"）：`--max-pack-memory` 与 `--memory-budget` 分开，后者仍然保证不改字节。
  - T4 在印度跑。
- **印度任务的磁盘预算可配置**（用户："Yes, make it an option"）：`in_task.py prepare --disk-gib X`，范围 0.0625–20，默认 2；超过 2 GiB 时要求额外留 10 GiB 空闲。这个改动在 skill 里（`~/.claude/skills/in-long-task/`），不在仓库里。
- 用户在本会话里依次同意了：T4 计划（"Approve, run it"）、上传（"Yes, upload and start"）、同时跑 us2 sanitizer 与本机全量 CTest（"都跑吧"）、取回 us2（"可以取回"）、取回 T4（"可以"）。**这些同意只针对当时那一次**，以后的上传、下载还要重新问。

### 2.3 更早的决定（仍然有效，摘要）

- **搬进 core**（计划 §9）：
  - 所有档都边写边验，不提供跳过的选项（"不能为了任何东西，牺牲安全性"）。
  - 研究工具只把配方映射和档表改调 core。`recipe-pack` 等命令仍是研究工具自己的实现，只修 bug、不加功能。
  - 新实验在 core 的 CLI 上跑。
- **大于帧上限的文件**：按帧上限切段，每段一帧（做法 A，P6 已实现）。流式大文件（做法 C）留到 v2.0。按内容放帧边界不放进 P6，冻结前可以再研究（T2 / DEV-070，T4 也再次碰到了这个现象）。
- **trailer 级别按档取**：最快 3、较快 9、常规 9、较小 19、最小 19。其他配方取 19。已并入 Seed 规则，实现为 `solid::trailer_level(配方)`。
- **Seed 修订 4**（ADR-0015）：合法配方编号为 0..N−1，N = 74 472。任意 Seed 取 s mod N；归档里存规范 Seed（"Store canonical"）。配方一变就开新修订。修订 3 已删。
- **P7**（ADR-0016）：
  - 追加时写成新文件，路径冲突就拒绝。
  - 新一代默认沿用上一代的配方，也可以另选。
  - 解压可以只选部分文件和目录。
- **偏好分级**：五档 `smallest|smaller|medium|faster|fastest`，表只在 `core/solid/tiers.cpp`。旧名 `small|middle|fast` 报错（退出码 2）并给出新名。

  | 档 | 配方 | Seed | `--jobs auto` 预算 |
  | --- | --- | --- | --- |
  | smallest 最小 | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup` | `0x11ef1` | 50% |
  | smaller 较小 | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup` | `0x11eb7` | 75% |
  | medium 常规（默认） | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` | `0x11cad` | 50% |
  | faster 较快 | `solid/zstd-17/g1-r0/frame-32MiB/dedup` | `0x1651` | 50% |
  | fastest 最快 | `solid/zstd-3/g1-r0/frame-32MiB/dedup` | `0x349` | 50% |

  印度"all"树（544.7 MB）的结果，P6 core：最快 2.86 s、较快 42.3 s、常规 81.3 s、较小 141.4 s、最小 298.3 s。体积约为 106.5、84.5、73.5、65.2、64.1 MB。
- **其他**：
  - LZMA SDK（ADR-0012）保留 `-fno-strict-aliasing`。
  - 存还是压由 SeedArc 决定（DEV-056）。
  - KindProbe 等它交付 `seedarc-r1` 后再核对。
  - GUI 很久以后才做。
  - 种子系统的想法稿见 [policy-layers-r0](research/ideas/seed-policy-layers-r0.md) 等，改变 Seed 表示属于 C 级。
- **未排期**：与 WinRAR、7-Zip（`7za.exe`）、Bandizip 在本机对比（STATUS 有一条"待做"，写了工具位置和数据规则）。

## 3. 仓库与工作区状态

- 分支 `main`，HEAD = origin/main = `d5a171c`。上一版快照之后的提交：`71bef1a`（P5 docs）、`01ce8a4`（P5）、`27c4dbc`（P6 + Seed 修订 4）、`56b7ca7`（docs）、`8ff9621`（P7）、`9f3e38c`（docs + ADR-0016）、`4523caf`（E2）、`d5a171c`（放弃打包时间上限）。
- **未提交、等用户说提交的改动（约束规则 + T4）**：
  - 修改：
    - `cli/main.cpp`：解析约束选项，输出 `constraint: …` 行和 `(tier NAME, constrained)`，更新帮助文本。
    - `core/CMakeLists.txt`：加入 `solid/constraints.cpp`。
    - `core/codec/solid.hpp` / `solid.cpp`：新增 `solid_decoder_memory(codec, output_size)`。
    - `core/include/seedarc/solid_archive.hpp`：新增 `Constraints`、`constraint_rules_revision = 1`、`ConstraintChange`、`ConstrainedTier`、`constrain_tier`、`recipe_decode_memory`、`recipe_pack_memory`。
    - `tests/solid_tests.cpp`：新增 `constraint_tests()`。
    - `tests/check_cli.cmake`：新增用法用例和 `constraints` 用例。
    - `tests/CMakeLists.txt`：`cli_cases` 加 `constraints`。
    - `research/tools/recipe_commands.hpp` 和 `append4_study.cpp`：新增只读命令 `recipe-estimate`。
    - `docs/decisions/0013-preference-tiers.md`：修订 2；顺带修了一处 CR 乱码。
    - `research/ideas/preference-search-r1.md`：注明修订 2 已实现。
    - `STATUS.md`：顶部条目。
  - 新增：
    - `core/solid/constraints.cpp`：规则本体。
    - `research/experiments/20261206-t4-constraint-rules-main-001/`：`record.md`、`plan.json`、`t4_plan.py`、`t4_run.py`、`t4_india.py`、`t4_analyze.py`、`raw-india.jsonl`、`picks-india.json`、`environment-india.json`、`analysis.json`。
  - 建议分两个提交，风格同以前：
    - `core: constraint rules (ADR-0013 amendment 2)`；
    - `research: T4 …` 加 docs。
  - 快解压帧已定为保留 128 MiB（§7 第 1 条），可以直接提交。
- 工作区里另有永远不提交的 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`research/scripts/__pycache__/`。
- 工作区文件是 CRLF（`core.autocrlf=true`），`git diff` 会给出 LF/CRLF 警告，这是正常的。
- **git 忽略的本地物品**：
  - `research/local/t4/`：T4 印度的 prepare 回执。
  - `research/local/us2-task/cr1/`：约束规则那次 us2 检查。`input/` 下有 `task.sh`、`source.zip`、`split_tree.py`、`split-msvc-reference.json`；另有回执和 `fetched/`（含解包的 `x/`）。
  - `research/local/us2-task/{p4,p5,p6,p6-san*,p6-r4,p7}/`：更早的 us2 检查。
  - `.in-tasks/fetched/`：E2（`20261205T114757Z-142d01eb`）和 T4（`20261206T125653Z-679403a6`）的结果包与 fetch 回执。
  - `research/local/transfer-log.jsonl`：传输计时。

## 4. 已实现的能力

### 4.1 CLI（格式版本 1，实验格式，未冻结）

```text
seedarc compress <directory> -o <archive> [--tier <name> [constraints] | --recipe <recipe>]
                 [--jobs N|auto] [--memory-budget <bytes>] [--max-files N]
seedarc append <archive> <directory> -o <new-archive> [--tier <name> [constraints] | --recipe <recipe>] ...
seedarc consolidate <archive> -o <new-archive> [--tier <name> [constraints] | --recipe <recipe>] ...
seedarc describe <archive>          # JSON，含 generations、trailer_level
seedarc verify <archive>            # 不需要源目录
seedarc extract <archive> -o <new-directory> [<path>...]
constraints: --fast-decode  --max-extract <bytes>  --max-decode-memory <bytes>  --max-pack-memory <bytes>
```

- 退出码：0 成功；1 坏归档；2 用法错误；3 未实现；4 取消；5 I/O、冲突、超限、不支持或路径错误。
- 格式：
  - 头为 `SEEDARC1`，加版本 1、实验位和 trailer 级别。
  - 大于帧上限的文件切段，CRC32C 用 `crc32c_combine` 合并。
  - 记录 mtime（纳秒）和空目录。
  - 默认文件数上限 200 万（`--max-files`，最多 400 万）。
  - 多代：每代有自己的 GEN 记录、配方和帧，去重不跨代。
  - 读取端看到研究工具的 `SADXR004` 会明确报错。
- 安全：
  - 写包边写边验：每帧解码比对，提交前按 CRC32C 重读。
  - 解压先在暂存区完成，整体复查后再改名发布；失败时按文件身份回滚。
  - 合并在私有暂存目录里进行，结束后按身份删除。
- 源码：
  - `core/solid/{recipe,container,layout,encode,decode,extract,tiers,constraints}.*`
  - `core/solid/solid_archive.cpp`
  - `core/codec/solid.*`、`core/codec/lzma_sdk.*`
  - `core/filesystem/input_tree*`
  - `cli/main.cpp`

### 4.2 约束规则（规则修订 1，未提交）

`constrain_tier(Tier, Constraints)` 是纯函数，只看档和约束，不看数据，也不探测机器。规则按下面的顺序应用：

1. **fast-decode**：常规档换成 `solid/zstd-19/g1-r0/frame-128MiB/dedup`；最小、较小档报错；Zstd 档不变。
2. **max-extract Z**：帧取不超过 Z 的最大帧档；Z < 16 MiB 时报错。
3. **max-decode-memory D**：降帧，直到估计值放得下。解码内存只取决于帧：LZMA2 解码器的字典等于输出大小（`solid_lzma2_dictionary`），Zstd 直接解码到输出。估计值约为 LZMA2 3 × 帧、Zstd 2 × 帧。
4. **字典不超过帧**：帧变小以后，字典也跟着降。
5. **max-pack-memory M**：先降字典，再降帧。每个 worker 的估计 = 2 × 帧 + 编码器内存，与 `encode.cpp` 给 `--jobs auto` 算预算的方式一致。M 同时作为 worker 预算：min(`--memory-budget`, M)。

其他要点：

- 估计时整帧按 1 GiB 算。帧码：0 = 整帧，1–5 = 16 / 32 / 64 / 128 / 256 MiB。字典码：0 = 预设，1–4 = 128 / 256 / 512 / 1024 MiB。
- 约束只能和 `--tier` 一起用。和 `--recipe` 一起用，或者 append / consolidate 没给 `--tier`，都按用法错误处理（退出码 2）。
- 被约束改过的配方如果不是五档之一，trailer 级别取 19。
- 输出示例：`constraint: max-extract changed frame 256MiB -> 64MiB`，以及 `recipe: … (tier smaller, constrained)`。
- 报错信息以 `fast-decode:`、`max-extract:`、`max-decode-memory:`、`max-pack-memory:` 开头。

### 4.3 研究工具 `seedarc_append4_study`

- 与上一版相同：`recipe-pack seed|explicit|tier`、`recipe-append`、`consolidate`、`describe`、`verify`、`extract`、`memory-estimate`、各类 probe。
- **新增** `recipe-estimate RECIPE...`：每个配方输出一行 JSON `{recipe, decode_memory, pack_memory}`，调用 core 的估计函数，供 T4 计划用。
- 只在 `SEEDARC_BUILD_RESEARCH_TOOLS=ON` 的构建里有，即 `build/msvc-sdk`。

## 5. 结果摘要（dev 数据，没有碰留出集）

- **T4（2026-12-06）**：8 个情形 × 3 棵树。8 个情形是：常规 + 快解压；最小 + 提取 64 MiB；较小 + 提取 128 MiB；最小 + 解压内存 1 GiB / 512 MiB；最小 + 压缩内存 4 GiB / 2 GiB；较小 + 压缩内存 1 GiB。判定标准：规则选的配方不超过"满足同一约束、只改一个字段的最好邻居"1%。
  - 20/24 通过。印度上算出的规则选择与 Windows 相同；66 次打包全部成功，规则选出的配方全部 `verify` 通过。
  - **fd-medium 不通过**：all +4.49%，rustup +6.02%（cargo +0.38%）。zstd-19 的三种帧（字节 / 打包时间）：

    | 树 | 64 MiB | 128 MiB（现规则） | 256 MiB |
    | --- | --- | --- | --- |
    | all | 83 266 381 / 80 s | 76 555 988 / 84 s | 73 267 959 / 143 s |
    | cargo | 21 669 117 / 48 s | 19 607 950 / 81 s | 19 533 194 / 138 s |
    | rustup | 56 687 121 / 34 s | 54 697 074 / 78 s | 51 591 193 / 143 s |

  - **z64-smallest、m1g-smaller 不通过**：all +2.01%，两个情形选的是同一个配方 `lzma2-9e-sdk` 64 MiB 帧。原因是 T2 已知的帧边界现象，64 MiB 边界拆开了 rustup 两套工具链；cargo、rustup 单独打包时没有这个问题。按"取最大帧"的规则保留，原因已写进记录。
  - 解压内存和压缩内存规则都是最小，或与最好的邻居持平。
- **E2（2026-12-05）**：14/45 在 ±30% 以内（印度 5/15，本机 9/30），最差比值 6.46。fastest、faster 两档大致可以预测；三个 LZMA2 档全部高估 59%–546%，耗时取决于数据的可压缩性。
- **P5–P7 的检查**（详见 STATUS）：
  - 印度 core 与研究工具的时间比：最快 0.54，其余 0.92–0.99。
  - us2 上 GCC、ASan、TSan 全部通过。
  - 拆分树参考哈希（修订 4，MSVC）：最快 `e2a6d77e…`（级别 3）、常规 `5d490a7a…`（9）、最小 `ba113102…`（19）。约束规则提交后这三个哈希仍然相同（没改帧编码）。
- 更早的结果（DEV-070、069、068、E1、外部编解码器扫描、SDK）见上一版快照 §5。

## 6. 构建、测试与环境

### 6.1 本机 MSVC（PowerShell 7）

```powershell
$env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
cmake --build build/msvc-sdk --config Release --parallel
ctest --test-dir build/msvc-sdk -C Release -E 'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
```

- **两棵构建树**：
  - `build/msvc-vs2026-release`：没有研究工具，27 项测试，日常最快。
  - `build/msvc-sdk`：有研究工具，40 项测试。
  - 研究工具的目标要在 `msvc-sdk` 里构建；在另一棵树里 `--target` 会报 MSB1009。
- 全量 CTest（去掉 `-E`）：2026-12-06 在 `msvc-sdk` 上 40/40 通过，769 s，其中 `solid_recipe` 416 s、`core_identity` 216 s。
- 本机只跑 Release，越界读查不出来（P6 有一个测试越界就是 us2 的 ASan 查出来的）。

### 6.2 us2（Linux 正确性与 sanitizer）

- 客户端：
  - `python research/local/us2-task/us2_task.py preflight | prepare --script S --input-dir D --exclusive --hours N --receipt-dir R | start ID | status ID | fetch ID --output DIR | clean ID --receipt RECEIPT`
  - fetch 回执是 `DIR/<ID>.receipt.json`。
- 3 vCPU，无 AVX2，约 2 GiB 内存；GCC 14.2、Clang 20.1.2、CMake 3.28.3。
- **最新的任务模板**：`research/local/us2-task/cr1/input/task.sh`。内容：
  - GCC 14 Release，要求 0 警告：crc32c、solid.archive、cli.*、fuzz.replay.*，以及 research.core_identity / solid_recipe / lzma_sdk / append4_fuzz_replay；
  - `split_tree.py` 三档，对照 `split-msvc-reference.json`；
  - Clang ASan+UBSan：全部产品测试，加 split 最快档；
  - TSan：五项测试。
- 用时参考：约 46 min。GCC 下 `core_identity` 约 615 s、`solid_recipe` 约 1 011 s；ASan 下 `solid.archive` 约 160–250 s（TIMEOUT 900）。

### 6.3 印度（计时，以及需要 dev 数据的实验）

- 客户端是 `in-long-task` skill 的 `scripts/in_task.py`：`preflight | prepare --script task.sh --input-dir D --exclusive --hours N [--disk-gib X] | start | status | fetch --output 目录 | clean --receipt`。
- 4 vCPU AMD EPYC 7K62，5.8 GiB 内存。
- **固定工具链任务 `20261123T123105Z-d5596074`：永远不要 clean**。脚本从它的 `work/toolchain` 和 `work/build/vcpkg_installed` 取 GCC 14 和依赖，并核对 vcpkg status 的 SHA。
- 印度脚本的写法照搬 `research/experiments/20261206-t4-constraint-rules-main-001/t4_india.py`：
  - 构建要求 0 警告，跑短 CTest；
  - 用固定工具链里的 zstd 源码编出 zstd，解开 dev 数据，逐文件核对 SHA；
  - 构建目录删掉以节省磁盘。
- dev 数据的三棵树：all（整个 `dup-local-dev-r1`）、cargo、rustup。

### 6.4 源码 zip 的打法（上传前要用户同意）

用临时索引打包，不动真实索引：

1. 复制 `.git/index` 到 scratchpad，设置 `GIT_INDEX_FILE`。
2. `git add` 这些路径：`core cli tests research/tools fuzz`，以及需要的新文件。
3. `git write-tree`，再执行 `git -c core.autocrlf=false archive --format=zip <tree> -- <路径表>`。
   - 路径表同 E2：cli、core、tests、fuzz、research/tools、third_party、顶层构建文件、`.gitattributes`，以及测试需要的参考目录。
   - **一定要带 `.gitattributes`，并且关掉 autocrlf**，否则 UCD 数据会变成 CRLF，`unicode.tables_current` 会失败。
   - 不要把 `docs/debug.log` 之类的文件打进去：第一次打出来 28 MB，就是因为混进了它。
4. 打完列一下大小和条目数，正常约 1.5 MB、230 个左右的条目。

### 6.5 WSL 与香港

- WSL：原生克隆 `~/SeedArc-append`，GCC 15。很久没同步了（停在 P5），远端已经覆盖 Linux，暂时不用它。要用时先 `git stash push -u`，再 fetch、checkout；用 `git diff HEAD --binary` 把补丁带过去。从 PowerShell 用 `wsl -e bash -lc '…'` 调用。
- 香港只有 1 vCPU，只在用户点名时用。

### 6.6 工具版本

本机 Python 3.15，印度和 us2 是 3.12；LZMA SDK 26.06；liblzma 5.8.4；zstd 1.5.7。

## 7. 下一步（建议顺序）

1. ~~快解压的常规档要不要改用 256 MiB 帧~~：**已定，保留 128 MiB**（用户 2026-12-06）。理由已写进 ADR-0013 修订 2 的"T4 结果"、T4 记录、r1 §3 和 STATUS；规则修订号仍为 1，代码不变。
2. ~~提交并推送约束规则和 T4~~：**已完成**（`1397340`、`d86cd00`），STATUS 顶部那条已改成"已提交"。
3. **留出集**：五档和约束规则定稿以后，用新数据现建一份，要包含大文件（用户说"压缩算法是完全不缺测试数据的"），只评估一次。数据来源和评估内容先和用户定，然后写实验计划。
4. **冻结格式**：另写 ADR，属于 C 级。冻结前要定的事情：
   - 编解码库版本与格式版本写成明确的严格种子规则；
   - 实验位清零；
   - 是否先研究按内容放帧边界（T2、T4 两次碰到）；
   - 金样本和 fuzz 语料。
5. 未排期、仍然待定的事项：
   - 本机与 WinRAR、7-Zip、Bandizip 对比，见 STATUS 的"待做"。
   - 向上游 `ip7z/7zip` 报告两个 SDK 问题：这是对外发布，要用户同意。
   - KindProbe 的 `seedarc-r1` 交付后去核对。
   - CLion 诊断放在发布前。
   - P6 时 `solid.archive` 有一次偶发失败，原因仍未查明。
   - 可以考虑在本机加一个开迭代器检查或 `/fsanitize=address` 的测试配置。

## 8. 坑与经验（新增的在前）

- **PowerShell 字符串里的反引号会转义**：在双引号字符串里写 `` `r `` 会变成 CR 字符。ADR-0013 就因此出现过一个 `` `recipe-pack `` 被替换成 CR 的乱码。写 Markdown 反引号时用单引号字符串，或者直接用 Edit 工具。
- **`R` 是 PowerShell 的内置别名**（`Invoke-History`），不要用它作函数名。
- **.NET 的文件 API**（`[IO.File]::…`）按进程的当前目录解析相对路径，要传绝对路径。
- **`git commit -F -` 加 here-string 会失败**：先把提交信息写进文件，再用 `git commit -F 文件`。
- **T4 生成邻居时，帧降低以后字典要跟着降**，否则会丢掉降帧的邻居。plan.json 是改正后生成的。
- `std::span<const std::string>` 不能接 `std::vector<std::string_view>`。研究工具的 `main` 拿到的是 `string_view`。
- **GCC 会报 MSVC 不报的警告**：`-Wrange-loop-construct`、`-Wmissing-field-initializers`（按位置初始化 `PackOptions`）。测试里用 `pack_options(配方, jobs)` 这个小函数逐个成员赋值。
- **ASan 下 `solid.archive` 慢**：它的 TIMEOUT 是 900 s。`research.core_identity` 在 ASan 下约 2 400 s，`solid_recipe` 在 ASan 下不跑。
- 上一版快照 §8 列的坑仍然有效：
  - CMake 函数里设的变量要加 `PARENT_SCOPE` 才传得出去；
  - CMake 列表会丢掉空字符串；
  - `fetch --output` 要给目录；
  - `py_compile` 会生成 `__pycache__`，运行 Python 时加 `-B`；
  - us2 偶尔 SSH 超时，重试即可，不要重新 start；
  - 印度的计时漂移 0–21%。

## 9. 本次交接时的核对

- 写于 2026-12-06，HEAD 为 `d5a171c`（= origin/main）。工作区里是 §3 列出的未提交改动，加上四个永远不提交的目录。
- 远端：
  - 印度 E2 任务 `20261205T114757Z-142d01eb` 与 T4 任务 `20261206T125653Z-679403a6` 都已取回、核对 SHA256，并已 clean。
  - us2 任务 `20261206T134029Z-d6ce1437` 已取回并 clean。
  - 没有运行中的任务。固定工具链任务保留未动。
- `docs/users_idea/` 两份原稿复核，没有变化（`368ad5b9…`、`550dd2ba…`）。
- CLion 没有检查：按约定放在发布前，而且本会话里 MCP 连不上。
