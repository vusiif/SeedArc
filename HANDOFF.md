# SeedArc 交接快照

更新：2026-12-04，搬进 core 的 P0.5–P4 全部提交并推送之后（最新提交 `b98ab54`）。下一位 Agent 在新会话中接着做，从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**，顶部"当前基线"里 P4、P3、P2、P1、P0.5、DEV-070 这几条是最新的。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞，都写进 STATUS。上一版快照写于 DEV-069 之后（提交 `fbb4187`），在 Git 历史里；其中仍有用的决定、结果和坑，本文保留了摘要。

## 0. 一句话现状

- **主线是"把研究工具搬进 core"**，计划在 [docs/core-port-plan.md](docs/core-port-plan.md)。已完成：
  - P0.5（`341f0cd`）：删掉 M1–M3 分块容器和早期种子映射；
  - P1（`7e86ace`）：固实帧和 LZMA SDK 编码器进 libseedarc（`core/codec/solid.*`）；
  - P2（`6051a87`）：rev 5 配方路径照搬进 `core/solid/`，对外接口 `core/include/seedarc/solid_archive.hpp`；写包边写边验；
  - P3（`d45468d`）：CLI `compress / describe / verify / extract`，整树安全解压，读取端 fuzz 目标 `solid`；
  - P4（`d1042ce`，范围收窄）：研究工具的配方映射和五档表改用 core，档名改为新五档。
  - 每一步都有对应的"docs: … committed and pushed"提交，全部已推送到 origin/main。
- core 写出的包与研究工具 `recipe-pack` 逐字节相同（`research.core_identity` 守着）。格式仍是**实验格式，不冻结**。
- 下一步是 P5（洗掉工程开销），见 §7。
- 远端服务器上没有运行中的任务，本机没有挂着的后台进程。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)，STATUS 顶部的几条，以及 `git status --short`。
2. 用户的方向：[用户思想汇总](docs/user-vision.md)，再加本文件 §2。
3. **[搬进 core 的计划](docs/core-port-plan.md)**：§8 分步表、§9 用户的五项决定（§9.4 记了 P4 收窄的理由）、§4 格式的 A / B 段、§6 工程开销表。
4. 偏好分级：[ADR-0013](docs/decisions/0013-preference-tiers.md)（含修订 1 和"已实现"注记）、[preference-search-r1](research/ideas/preference-search-r1.md)（当前设计，§6 实验表，§7 用户决定）。
5. 做任何研究之前，先读 [research/README.md](research/README.md)。
6. `docs/users_idea/` 两份原稿：2026-12-04 交接时复核，SHA256 仍是 `368ad5b9…`（结构化种子草案）和 `550dd2ba…`（v2 构想），git blob 是 `0cd267f5…` 和 `0c909c91…`，没有变化。原稿不许改；做关键设计之前和交接时都要再核对。

## 2. 用户已明确的决定

### 2.1 工作方式（长期有效）

- **只在用户要求时才提交或推送。** `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`research/scripts/__pycache__/` 永远不提交。
- **提交的内容里不能有服务器 IP、本机用户路径和邮箱**，日志和脚本也不行。
  - 取回的结果包和回执放在 git 忽略的 `research/local/` 下，因为回执里有服务器地址。
  - 复制进实验目录的远端日志，要把路径换成占位符：`<TASK_WORK>`、`<TASK_RESULTS>`、`<fixed-toolchain-task>/work`、`<server-data>`、`<home>`。复制完用 grep 查一遍 IP、`/home/` 和用户名。
- **每一次上传、每一次下载，都要用户单独同意**（P2–P4 用户逐次回复 "Approve upload" / "Approve download"）。请求下载时要写明文件名、来源和大小。
- 只上传源码 zip 和脚本，**不上传用户数据**；服务器上已有 dev 数据的副本。E 盘数据只留本地。
- **本机只要不是几个小时的超长任务，暂时都允许跑**（用户 2026-12-04 放宽 2026-12-02 的"本机不跑长测试"）。本机 MSVC 全量 CTest（含四个长测试）可以在本机跑；几个小时的任务和正式计时仍放到服务器上（印度优先；P0.5–P4 的检查都用 us2）。"暂时"表示随时可能收紧；用户说自己忙时，本机和 WSL 的运行一律停下。
- 留出集只评估一次；不得修改 `g5_study.cpp`。
- **CLion 检查延后到发布前**（用户 2026-12-04："在发布前不太需要做"），阶段验收时不必做，也不用每轮列为缺项。到时调用一定传 `errorsOnly=false`。P1–P4 都没做 IDE 检查（当时 MCP 也连不上）。
- 在 WSL 里通过 git 同步，**不要在 `/mnt/...` 下构建**。
- 引入新依赖是 B 级决定；破坏格式兼容、删用户数据等是 C 级，先确认。
- 全局超时规则（`soft-timeout` skill）：到软超时只提醒；硬超时取 max(3 × 软超时, 软超时 + 30 min)；被截停时报成"被硬超时截停"。安全阀不放宽。
- 不得执行 `git reset --hard`、`git clean -fdx`、强制推送。
- 提交信息结尾带 `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`。
- 用户偶尔会在这个仓库的会话里提别的项目（例如 2026-12-03 的 EDA 课程报告）；用户 2026-12-04 说那是开错了会话，**SeedArc 会话里不处理 EDA 的事**；但 Desktop 下的 `EDA` 文件夹可以当测试数据用（同日用户澄清：里面大量是 xz -9e 压过的归档）。

### 2.2 搬进 core（2026-12-02 定，计划 §9）

1. M3 的 `.sarc` 格式和建在它上面的早期种子研究直接删除（已做，P0.5）；`.sarc` 改作新格式的扩展名。研究工具的 `.sadx` 只用于研究。
2. 所有档都边写边验，不提供跳过的选项（"不能为了任何东西，牺牲安全性"）。P5 实测它的代价只用来优化它本身。
3. 研究工具改调 core，只留一份。**P4 动手时收窄（用户 2026-12-03 选 "Mapping and tiers only"）**：只有配方映射和五档表改用 core；`recipe-pack`、`describe`、`verify`、`extract` 仍是研究工具自己的实现，因为写入路径和 append / pack / 分卷 / probe 共用，改调 core 删不掉代码，还会改掉研究测试和 16 个脚本读的测量 JSON。研究工具那份只修 bug、不加功能。**新实验（E2、T4、留出集）在 core 的 CLI 上跑**，记录里写明所用的 core 提交。
4. 大于帧上限的文件：v1 用做法 A（按帧上限切段、每段一帧）；流式大文件（做法 C）留到 v2.0。**还没实现**：现在遇到大于帧上限的文件仍明确报错。计划在 P6。
5. 冻结顺序：搬进 core → 在 core 上做 E2、T4 → 留出集 → 冻结格式（另写 ADR，C 级）。

### 2.3 偏好分级

- 五档（ADR-0013 修订 1），英文名 `smallest|smaller|medium|faster|fastest`，表只在 `core/solid/tiers.cpp`。旧名 `small|middle|fast` 报错（退出码 2）并给新名，不静默映射。

  | 档 | 配方 | `--jobs auto` 预算 | 依据（印度 4 vCPU，"all" 树 544.7 MB，研究工具） |
  | --- | --- | --- | --- |
  | smallest 最小 | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup` | 50% | 64.1 MB，262.5 s |
  | smaller 较小 | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup` | 75% | 65.2 MB，135.8 s（2 worker） |
  | medium 常规（默认） | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` | 50% | 73.5 MB，75.5 s |
  | faster 较快 | `solid/zstd-17/g1-r0/frame-32MiB/dedup` | 50% | 84.5 MB，43.2 s（复测 42.4 s） |
  | fastest 最快 | `solid/zstd-3/g1-r0/frame-32MiB/dedup` | 50% | 106.5 MB，5.1 s |

- "要求解压快"是一条约束，不是单独的一档；约束在首次使用时建议、写进设置，打包时不临时探测机器。
- 最快档保持 zstd-3，不引进 LZ4（DEV-069 T3）。r1 的"提取上限 → 帧"规则改为查实测表。
- 包里只记配方，不记档名；运行参数（`--jobs`、内存预算）不改变字节。

### 2.4 种子系统（想法稿，没有实现；改变 Seed 表示属于 C 级）

- 小种子就是策略种子；初次压缩是第 0 代，每次追加带一个新的小种子。`.seed`（大种子）先搁置。
- 严格版原则：会改变字节的因素都锁进种子；不改变字节的运行参数不进种子。
- 种子表示、语义解释、策略映射分开（AGENTS §6）；当前 16 字节预留不是最终长度承诺。
- 文档：[policy-layers-r0](research/ideas/seed-policy-layers-r0.md)、[codec-tree-r0](research/ideas/seed-codec-tree-r0.md)、[archive-splice-r0](research/ideas/archive-splice-r0.md)。

### 2.5 其他仍然有效的决定

- LZMA SDK（ADR-0012）：编码器字段取 liblzma 5.8.4 或 SDK 26.06 mf2 单流；SDK 配方的 `--jobs auto` 按 round(核数 ÷ 1.4) 计核；保留 `-fno-strict-aliasing`。
- "很多东西都没有压缩的必要"（DEV-056）：存还是压由 SeedArc 决定，"省多少才压"进入偏好档。
- KindProbe：用户的独立 Rust 仓库，由另一个 Agent 在它的 `seedarc` 分支上改造；我们等它交付 `seedarc-r1` 后核对（[任务书副本](research/ideas/kindprobe-requirements-r0.md)）。
- GUI 很久以后才做：[docs/gui-feature-plan.md](docs/gui-feature-plan.md)。
- 项目处于 alpha，没有真实用户和真实归档；被取代的格式、实验可以早删。

## 3. 仓库与工作区状态

- 分支 `main`，与 origin/main 一致。DEV-069 之后的提交：
  - `e38288c` / `2ad2224` / `0cfeca9`：DEV-070（T2 原因）、ADR-0013 修订 1、搬进 core 的计划；
  - `341f0cd`：P0.5；`7e86ace`：P1；`6051a87` + `0e89a5c`：P2；`d45468d` + `04a645d`：P3；`d1042ce` + `b98ab54`：P4。
- 工作区里只剩永远不提交的 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log` 和 `research/scripts/__pycache__/`。
- `STATUS.md` 等文件在工作区里是 CRLF（`core.autocrlf=true`），这是正常的。
- **不入库的本地物品**（`research/local/`，git 忽略）：
  - `us2-task/p05`、`p1`、`p2`、`p2b`、`p3`、`p4`：各次 us2 检查的输入（`input/task.sh`、源码 zip、参考哈希）和 prepare 回执；
  - `us2-task/*-artifacts/`：对应的结果包、fetch 回执和解包 `x/`；
  - 更早的 `dev06x-*`、`dev069-*`、`hk1-task/ref001-fuzz*`、`dup-local-dev-r1/`（dev 数据树本机副本）同上一版快照。
- `.in-tasks/` 里是各次远端任务的本地记录（不提交）。

## 4. 已实现的能力

### 4.1 libseedarc 与 CLI（实验格式）

```text
seedarc compress DIR -o OUT [--tier NAME | --recipe RECIPE] [--jobs N|auto] [--memory-budget BYTES]
seedarc describe ARCHIVE        # JSON，"format":"solid-recipe-experimental"
seedarc verify ARCHIVE          # 不需要源目录
seedarc extract ARCHIVE -o NEW_DIR
```

- 退出码：0 成功，1 坏归档，2 用法错误，3 未实现，4 取消，5 I/O / 冲突 / 超限 / 不支持 / 路径错误。取消：Windows Ctrl+C；Linux SIGINT、SIGTERM、SIGHUP。
- 格式：固实配方容器 v4 rev 5，映射修订 3，Seed 表示，zstd trailer，单代。读取端严格：只收 flags 7、GEN 记录在偏移 32、帧首尾相接；其他修订、raw trailer、显式表示、多代都明确报"不支持"。
- 写包：输入走 `input_tree`（符号链接 / 重解析点拒绝），文件顺序是纯 UTF-8 字节序；输出走 `SafeOutputFile`（独占临时文件、不覆盖）。**边写边验**：每帧编码后立刻用读取端的解码器解开比对；写完再核对 trailer 和索引；提交时按 CRC32C 重读。
- 解压：先从索引规划整棵树、建好所有目录，再按帧写文件；发布前整体复查暂存树（子项名单、身份、单链接、大小、CRC32C），再一次不替换地改名；失败或取消时按身份、先子后父回滚。
- 已知限制：空目录不记录（格式没有目录条目，P6 再定）；大于帧上限的文件报错；整树 1 GiB、20 万文件是实验上限。
- 源码：`core/solid/{recipe,container,layout,encode,decode,extract,tiers}.*`、`core/solid/solid_archive.cpp`、`core/codec/solid.*`、`core/codec/lzma_sdk.*`、`cli/main.cpp`。

### 4.2 配方：映射修订 3

| 位（Seed 形式） | 字段 | 说明 |
| --- | --- | --- |
| 0–4 | 分组 rule（2 位）和 k−1（3 位） | k 取 1–8 |
| 5–7 | 帧档 | 0 表示整体（上限 1 GiB），其余是 16、32、64、128、256 MiB |
| 8–9 | 算法 | 0 Zstd（级别 1–19），1 LZMA2（预设 0–9） |
| 10–14 | 级别 | |
| 15 | extreme（ADR-0007） | 只用于 LZMA2 |
| 16 | dedup（ADR-0008） | 同一代、同一组内，内容完全相同的文件做成别名 |
| 17–19 | dict 码（ADR-0011） | 只用于 LZMA2：0 表示预设，1–4 依次是 128、256、512、1024 MiB |
| 20–21 | encoder 码（ADR-0012） | 只用于 LZMA2：0 liblzma 5.8.4，1 SDK 26.06 mf2 单流，2–3 保留 |
| 22–31 | 保留 | 必须为 0 |

- 文本形式：`solid/<codec>-<lvl>[e][-dict<N>MiB][-sdk]/g<k>-r<rule>/frame-<whole|NMiB>[/dedup]`，必须是规范拼写；也接受 `0x` 开头的 Seed 值。定义只在 `core/solid/recipe.hpp`。
- Zstd 在 SeedArc 里窗口跟着帧走，长距离匹配只在级别 ≥ 16 且窗口 ≥ 2^27 时自动打开，所以外部 `zstd --long` 的数字不能直接搬来，要在 SeedArc 里实测。

### 4.3 研究工具 `seedarc_append4_study`

```text
seedarc_append4_study [--jobs N|auto [--memory-budget B]] [--stream-window jobs|all|N] [--trailer raw|zstd] COMMAND ...
  recipe-pack seed|explicit RECIPE DIR OUT     recipe-append OLD NEW_DIR OUT [RECIPE]
  recipe-pack tier smallest|smaller|medium|faster|fastest DIR OUT
  consolidate[-check] ARCHIVE [OUT] [RECIPE]   describe ARCHIVE   verify ARCHIVE DIR
  extract ARCHIVE PATH OUT_DIR NAME            memory-estimate RECIPE   payload-compare A B
  codec-probe / dup-probe / cut-probe（只测量）
```

- 源码：`research/tools/append4_study.cpp` 加六个片段 `append4_*.hpp`；`solid_plan.hpp` 的映射修订 3 转调 core，只剩研究用的显式表示和修订 2。
- `recipe-pack tier` 不写 `--jobs` 时用 `--jobs auto` 和该档的预算（smaller 75%，其余 50%），JSON 的 `memory_budget_bytes` 总是数字。
- 打包 JSON 有 `frame_stored_bytes`、`frame_first_file`、`phases`（DEV-069 加的）。

## 5. 结果摘要（dev 数据，没有碰留出集）

- **DEV-070（T2 原因）**：64 MiB 帧边界拆开了 rustup 1.85.0 的 `libstd-….rlib` 与 `std-….dll` / `.pdb`（分开多 2.43 MB）；常规档 32 MiB 不变。按内容放帧边界值得在冻结前研究，和大文件的存法一起考虑。[记录](research/experiments/20261202-t2-split-main-001/record.md)。
- **DEV-069**：最快档保持 zstd-3、不引进 LZ4；较快档 zstd-17 32 MiB 复测 42.4 s，保留。最快档一次 4.96 s 里压缩只占 14.5%，其余是工程开销（见 §7 的 P5）。
- **DEV-068**：T1 选出较快档；T2 发现"帧越大包越小"不成立（32 → 64 MiB 变大）。
- **E1（DEV-065）**：抽样排序代表不了整包，搜索退化为"按约束在偏好档里挑"；E3 暂不做，E2 仍有用。
- **外部编解码器扫描（DEV-066 / 066b）**：只有 LZ4 在最快一端占到 Zstd 没占的位置；bzip3、PPMd、Brotli、zpaq 都没有空位。
- **更早**：LZMA SDK mf2 每格小 0.18–0.50%，1–2 worker 时快 1.40–1.61×，跨机器字节相同；DEV-062 较小档比 7z 多线程小 2.61%、快 1.74×；DEV-056 Downloads 里 57% 的字节不值得压。
- **P2–P4 的检查**（详细见 STATUS）：
  - us2 GCC 14 Release 全量 CTest 39/39，0 warning；研究工具参考哈希（bounded 13 项、SDK 11 项）始终等于 MSVC 参考；
  - Clang 20 ASan+UBSan 无报告；TSan 无报告；
  - libFuzzer `solid` 600 s 冒烟，2183 万次，0 产物（不是长跑）。

## 6. 构建、测试与环境

### 6.1 本机 MSVC

```powershell
$env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
cmake --preset msvc-vs2026-release -B build/msvc-sdk -DSEEDARC_BUILD_RESEARCH_TOOLS=ON
cmake --build build/msvc-sdk --config Release --parallel
ctest --test-dir build/msvc-sdk -C Release -E 'research\.(solid_recipe|codec_probe|lzma_sdk|core_identity)$'
```

- 共 38 项（Linux 39 项，多 `cli.posix_refusals`）。上面的命令排除四个长测试，34 项约 30 s。去掉 `-E` 就是全量：本机 2026-12-04 全量 38/38 共 676 s，其中 `solid_recipe` 355 s、`core_identity` 209 s、`codec_probe` 73 s、`lzma_sdk` 19 s。
- 四个长测试在 us2 GCC 14 上的用时：`solid_recipe` 约 1 070 s、`core_identity` 约 625 s、`codec_probe` 约 230 s、`lzma_sdk` 约 53 s；ASan 下 `core_identity` 约 2 650 s（TIMEOUT 5 400），`solid_recipe` 在 ASan 下会超时，不跑。
- 执行命令用 PowerShell 7（pwsh），不是 Windows PowerShell 5.1。

### 6.2 WSL

- 原生克隆 `~/SeedArc-append`，构建目录 `build/ad-gcc`（GCC 15）。当前停在 `04a645d` 加 P4 补丁（内容等于 `d1042ce`），stash 里有 `p2-overlay-before-0e89a5c` 和 `p3-overlay-before-04a645d` 两个旧补丁。接着用之前：`git stash push -u -m <名字>`，`git fetch`，`git checkout <提交>`。
- 同步未提交的改动：在 Windows 侧 `git add -N` 新文件后 `git diff HEAD --binary > build/pN.patch`，WSL 里 `git apply`。
- vcpkg：`-DVCPKG_INSTALLED_DIR=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed -DVCPKG_MANIFEST_INSTALL=OFF`。
- **从 PowerShell 调 WSL**（`wsl -e bash -lc '…'`）；不要从 Git Bash 调 `wsl.exe`，会改写路径。

### 6.3 us2（P0.5–P4 的检查都在这里）

- 客户端：`python research/local/us2-task/us2_task.py preflight | prepare --script S --input-dir D --exclusive --hours N --receipt-dir R | start ID | status ID | fetch ID --output DIR | clean ID --receipt RECEIPT`。`prepare` 就是上传，`fetch` 就是下载，各要用户同意一次。
- 3 vCPU Sandy Bridge（无 AVX2），约 2 GiB 内存；GCC 14、Clang 20、`~/seedarc-env` 下的 vcpkg。
- **任务脚本模板**：`research/local/us2-task/p4/input/task.sh`（GCC 14 Release 全量 CTest + `check_bounded_solid.cmake` + `sdk_cross.py` 与参考对比 + Clang 20 ASan）；带 TSan 和 fuzz 的是 `p2/input/task.sh`、`p3/input/task.sh`。输入目录里同时放 `msvc-reference.json`、`bounded-reference.json`、`sdk_cross.py` 和源码 zip。
- **源码 zip 的打法**：`git ls-files` 列出的文件，排除 `research/experiments`、`research/datasets`、`research/scripts`、`research/ideas`、`research/results`、`docs/users_idea`、`docs/review_results`，约 1.8 MB、257 个文件。上一会话用的是临时目录里的小脚本，**没有入库**，下次要重写一个。`task.sh` 会把 `msvc-reference.json` 复制到 `source/research/experiments/20261129-dev058-verify-main-001/`，`research.core_identity` 要用它。
- 等待：在后台跑一个小脚本，每隔几分钟调 `status`，直到 `phase` 为 `finished`（上一会话的 `wait_us2.py` 也在临时目录里，没入库）。不要前台 sleep 轮询。
- fetch 回执在 `--output` 给的目录里（`<ID>.receipt.json`），`clean --receipt` 用它；clean 只删远端 work / tmp，保留结果和日志。

### 6.4 印度与香港

- 印度：`in-long-task` skill；性能结论只认印度 Release。命令、监控补丁、固定工具链目录（不能清理）、`fetch --output` 要给目录等细节，见上一版快照 §6.3（`git show fbb4187:HANDOFF.md`）和 skill 本身。
- 香港：只有 1 vCPU、961 MB 内存，只在用户点名时用；长任务要写成可重入的。

### 6.5 工具版本

本机 Python 3.15，印度和 us2 是 3.12，WSL 是 3.14；LZMA SDK 26.06；liblzma 5.8.4；zstd 1.5.7；us2 GCC 14 / Clang 20，WSL GCC 15。

## 7. 下一步（建议顺序；开始前先和用户确认）

用户 2026-12-02 同意的顺序：**搬进 core → 在 core 上做 E2、T4 → 留出集 → 冻结格式**。计划 §8 剩下的步：

1. **P5：洗掉工程开销**（计划 §6）。边写边验已在 P2 做了；剩下"列目录"（19%）和"串行 CRC32C + dedup"（17%）两项，都不改字节。每项先过字节核对（`research.core_identity`、`cli.tiers`），再上印度实测五档各 3 轮，对照研究工具的 DEV-068 / 069 数字。印度上 core 版本的五档时间也是 E2 的基线。
2. **P6：B 段格式修订**（计划 §4）：预发布标记位、trailer 压缩级别（最快档写索引和 trailer 占 11%，要在印度量）、大于帧上限的文件按做法 A 切段、可配置的资源上限、是否记录空目录；修订号加一、新金样本、ADR、fuzz。这一步改格式，按 C 级先确认方案。
3. **E2**（打包时间能否预测）和 **T4**（规则会不会选出明显更差的配方）：在 core 的 CLI 上做，记录写明 core 提交。
4. 留出集上的一次性评估：五档定稿以后再做，数据来源由用户定。现有的 g5-holdout-r1 已用过，append-r1 holdout 也不干净，所以要新建一份。用户 2026-12-04："压缩算法是完全不缺测试数据的"，所以留出集不是阻塞项，到时用新数据现建，要包含大文件。
5. P7（追加、合并、单文件提取进 core）在冻结之后。
6. 以前留下的、仍然待定的：
   - 向上游 `ip7z/7zip` 报告两个 SDK 问题（对外发布，要用户同意；材料在 DEV-054 记录的 `sdk-patch/`）；
   - KindProbe 交付 `seedarc-r1` 后核对，再设计"存还是压"分类器；
   - CLion 检查：延后到发布前；
   - 本机 MSVC 全量 CTest：2026-12-04 在 `b98ab54` 上补跑，38/38 通过，共 676 s（详见 STATUS）。

## 8. 坑与经验（新增的在前）

- **`git commit -F -` 加 PowerShell here-string 会失败**（把信息当成路径）：先用 Write 把提交信息写进临时文件，再 `git commit -F 文件`。
- **CMake 函数里设的变量要 `PARENT_SCOPE` 才传得出去**：P2 的 `check_core_identity.cmake` 因此在 us2 上失败一次。
- **GCC 14 对"空的已 reserve 的 vector 第一次 push_back"报 `-Wfree-nonheap-object` 误报**：改为先按大小建好再原地填（`core/solid/container.cpp` `tail()`）。
- **MSVC 上 `std::vector::resize` 要求元素可默认构造**：`SafeOutputDirectory` 不行，截短用 `erase`。
- **CMake 列表会丢掉空字符串参数**：测试里不要把 `""` 当作一个档名传进 `execute_process`，参数会错位。
- **ASan 下 `research.core_identity` 要约 2 500–2 650 s**，TIMEOUT 已放宽到 5 400；`research.solid_recipe` 在 ASan 下会超时，不跑。
- **本机的长测试要在会话结束前跑完**：DEV-069 在 WSL 上跑的完整 CTest 被会话结束打断，结果作废。
- 上一版快照 §8 的坑仍然有效：`fetch --output` 要给目录；PowerShell `Move-Item 目录\* 不存在的目标` 会改名；远端 unit 可能被重启，长任务要可重入；印度计时漂移 0–21%；外部工具测量地板（解压约 1 s、maxrss 约 21 MB）；`py_compile` 会生成 `__pycache__`（运行加 `-B`）；`wsl.exe bash -c` 经过 zsh 会提前展开 `$变量`；us2 偶尔 SSH 超时，重试，不要重新 start。

## 9. 本次交接时的核对

- 写于 2026-12-04，`b98ab54` 之后；工作区除四个永远不提交的目录外是干净的。
- 远端：P0.5–P4 的 us2 任务（最后一个 `20261203T154240Z-53f5dd73`）都已取回、核对 SHA256 并 clean。没有运行中的任务。
- `docs/users_idea/` 两份原稿复核，没有变化（`368ad5b9…`、`550dd2ba…`）。
- CLion 没有检查（MCP 连不上）。
