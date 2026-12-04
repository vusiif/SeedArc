# SeedArc 交接快照

更新：2026-12-02，DEV-069（T3、较快档复测、T2 定位）完成并提交之后。下一位 Agent 在新会话中接着做，从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**，任务表里 DEV-062 到 DEV-069、REF-001、REF-001-V 这几行是最新的。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞，都写进 STATUS。上一版快照写于 DEV-061 之后（提交 `733d3d2`），在 Git 历史里，其中较早的决定、结果和坑，本文只保留仍然有用的部分。

## 0. 一句话现状

- 研究工具 `seedarc_append4_study` 的固实配方，完整归档比 7-Zip 26 和 `tar | xz -9e` 都小（DEV-040 / 043）；LZMA SDK 编码器已经接入（ADR-0012），三档偏好已在研究工具里实现（ADR-0013，DEV-063）。
- **这一段的主线是"偏好分级"**：用户要求五档（最小 / 较小 / 常规 / 较快 / 最快），每档按已知算法的能力**定向确定**，不盲目搜索。
  - DEV-064 / 065：先设计了"按偏好搜索种子"（r0）；E1 证明抽样排序代表不了整包，所以搜索退化为"按约束在偏好档里挑"。
  - DEV-066 / 066b：在项目外扫了一遍外部编解码器。结论：只有 LZ4 在最快一端占到了 Zstd 没占的位置；bzip3、PPMd、Brotli、zpaq 都没有空位可占。
  - DEV-067：写了 r1 想法稿（五档 + 约束规则），5 项决定用户已按推荐定。
  - DEV-068：T1 选出较快档配方，T2 发现"帧越大包越小"不成立。
  - DEV-069：T3 定下最快档不引进 LZ4、保持 zstd-3；较快档 zstd-17 32 MiB 复测通过，保留；T2 变大的位置找到了（rustup 的 Windows 二进制），原因未验证。
- REF-001（`append4_study.cpp` 拆成六个片段）已经提交，远端复核 REF-001-V 全部完成。
- 用户 2026-12-02 先定下"先把该测的测完"，后来同意调整：先做 T2 验证，然后就把研究工具搬进 core；E2、T4、留出集在 core 上做，测完再冻结格式（见 §7）。
- DEV-064 到 DEV-069 都已提交并推送到 origin/main（DEV-069 是 `0b3dbe6` 和之后只改文档的提交），见 §3。DEV-069 改了研究工具（只加输出，包的字节不变），所以 `29bea3d` 之后代码有变化。
- 远端服务器上没有运行中的任务，本机没有挂着的后台进程。

## 1. 接手先读

1. [AGENTS.md](AGENTS.md)，STATUS 任务表里上面提到的几行，以及 `git status --short`。
2. 用户的方向：[用户思想汇总](docs/user-vision.md)，再加本文件 §2。
3. 偏好分级的设计，按顺序读：
   - [ADR-0013 偏好档](docs/decisions/0013-preference-tiers.md)：已接受的三档，也是研究工具现在实现的样子；
   - [preference-search-r0](research/ideas/preference-search-r0.md)：搜索方案，E1 之后已经退化；
   - **[preference-search-r1](research/ideas/preference-search-r1.md)**：五档 + 约束规则，**当前的设计**，§6 有实验表和 T1 / T2 结果，§7 有用户的决定。
4. 这一段的实验记录（都在 `research/experiments/`）：
   - `20261201-e1-sample-rank-main-001`：DEV-065，E1；
   - `20261201-codec-scan-main-001`：DEV-066，外部编解码器扫描；
   - `20261201-codec-scan-main-002`：DEV-066b，补测；
   - `20261202-tier-t1t2-main-001`：DEV-068，T1 + T2；
   - `20261202-t3-fastest-main-001`：DEV-069，T3、较快档复测、T2 逐帧定位，以及 us2 的 GCC / ASan / TSan 检查。
5. 做任何研究之前，先读 [research/README.md](research/README.md)。
6. `docs/users_idea/` 两份原稿：2026-12-02 交接时复核，SHA256 仍是 `368ad5b9…`（结构化种子草案）和 `550dd2ba…`（v2 构想），git blob 是 `0cd267f5…` 和 `0c909c91…`，没有变化。原稿不许改；做关键设计之前和交接时都要再核对。

## 2. 用户已明确的决定

### 2.1 工作方式（长期有效）

- **只在用户要求时才提交或推送。** `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`research/scripts/__pycache__/` 永远不提交。
- **提交的内容里不能有服务器 IP 和本机用户路径**，日志和脚本也不行。
  - 取回的结果包和回执放在 git 忽略的 `research/local/` 下，因为回执里有服务器地址。
  - 复制进实验目录的远端日志，要把路径换成占位符：`<TASK_WORK>`、`<TASK_RESULTS>`、`<fixed-toolchain-task>/work`、`<server-data>`、`<home>`。复制完用 grep 查一遍 IP、`/home/` 和用户名。
- **每一次上传、每一次下载，都要用户单独同意**；请求下载时要写明文件名、来源和大小。用户可以一次批准"上传 + 下载"（例如 DEV-068 的 "Approve upload+download"），那只对这一个任务有效。
- 只上传源码 zip 和脚本，**不上传用户数据**；服务器上已有 dev 数据的副本，运行时逐文件核对 SHA。
- **长时间运行放到服务器上**（印度优先，见 `remote-servers` skill），不在本机后台跑。用户说自己忙时，本机和 WSL 的运行一律停下。
- 印度：用独占模式；prepare 之后先打监控补丁，再 `git checkout --` 恢复补丁记录 `monitor-patch.json`，并把一份副本放进本次实验目录（见 §6.3）。
- 留出集只评估一次；不得修改 `g5_study.cpp`。
- CLion 检查推迟到阶段验收时做，调用时一定传 `errorsOnly=false`。CLion 的 MCP 现在连不上。
- 在 WSL 里通过 git 同步，**不要在 `/mnt/...` 下构建**。
- 引入新依赖是 B 级决定。
- 全局超时规则（`soft-timeout` skill）：到软超时只提醒；硬超时取 max(3 × 软超时, 软超时 + 30 min)；被截停时报成"被硬超时截停"。安全阀不放宽。
- 不得执行 `git reset --hard`、`git clean -fdx`、强制推送。

### 2.2 偏好分级（2026-12-01 至 12-02，本阶段的重点）

- 用户的话（2026-12-01）："最小，较小，常规，较快，最快，我们可以按照已知算法的能力上，定向搜索。""也许是算法少了，得尝试引进新算法。"并同意在项目外先量。
- **r1 的 5 项决定（2026-12-02，"Go with recommendations"）**：
  1. 前三档沿用 ADR-0013 的配方，只改名：小档 → 最小，中档 → 较小，快档 → 常规。旧名 `fast|middle|small` 不再接受。**英文名 2026-12-02 改定为 `smallest|smaller|medium|faster|fastest`**（用户提出），与旧名不再重合，原先 `small` / `fast` 新旧含义不同的坑没有了。**还没实现**，计划在搬进 core 时按新名做（改 `preference_tiers.hpp`、测试 `research.preference_tier`，ADR-0013 写修订）；旧名建议报错并提示新名。
  2. "要求解压快"是一条**约束**，不是单独的一档：在同一档里换成 Zstd 族；做不到就明说。
  3. 约束在首次使用时建议，写进设置，**打包时不临时探测机器**。这样同一档、同一设置在任何机器上得到同一个种子。
  4. 最快档暂用 zstd-3；LZ4 要等 T3 之后再做 B 级评估。**T3 已做（DEV-069），LZ4 没有过事先的两条判定，不进评估，最快档保持 zstd-3。**
  5. 实验顺序：T1 + T2（已完成）→ T3（已完成）→ T4（等规则写成代码以后）。
- **较快档（2026-12-02，"Keep, retest later"）**：`solid/zstd-17/g1-r0/frame-32MiB/dedup`；45 s 的界限不改。DEV-069 在印度复测 3 轮，平均 42.4 s，按事先的规则保留。
- **T2 之后**：r1 的"提取上限 → 帧"规则改为查实测表，不用"取不超过上限的最大帧"。

当前的五档表（r1 §2，印度 4 vCPU，"全部"树 544.7 MB）：

| 档 | 配方 | 依据 |
| --- | --- | --- |
| 最小 | `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup`，单帧 1 个 worker | 64.06 MB，284 s |
| 较小 | `solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup`，`--jobs auto` 75% 预算 | 65.21 MB，273 s（E1） |
| 常规 | `solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup`，`--jobs auto` 50% 预算 | 73.51 MB，78–89 s |
| 较快 | `solid/zstd-17/g1-r0/frame-32MiB/dedup`（复测后保留） | 84.5 MB，43.2 s（复测 42.4 s），verify 3.2 s |
| 最快 | `solid/zstd-3/g1-r0/frame-32MiB/dedup`（T3 后保留，不换 LZ4） | 106.5 MB，5.1 s（DEV-069 4.96 s） |

### 2.3 种子系统（想法稿，没有实现；改变 Seed 表示属于 C 级）

- 小种子就是策略种子。初次压缩时，策略是第 0 代的小种子；每次追加带一个新的小种子。
- `.seed`（原来的"大种子"）目前没有研究价值，先搁置；以后如果做，就做成人类可读的规范文本。
- **严格版原则**："线程也写进种子里面"。会改变字节的因素都锁进种子；不改变字节的运行参数（`--jobs`、窗口、内存预算）不进种子。
- 用户界面有两种交互（2026-11-29）：改选项得到种子；按偏好搜索种子。会改变种子的选项（"压缩方式"）和不会改变种子的选项（运行参数）分开放。
- r1 不加新的种子字段：较快档和最快档用的 `zstd-<级别>` 在映射修订 3 里本来就合法。只有 LZ4 会改格式，那要另立 ADR。
- 文档：[policy-layers-r0](research/ideas/seed-policy-layers-r0.md)、[codec-tree-r0](research/ideas/seed-codec-tree-r0.md)、[archive-splice-r0](research/ideas/archive-splice-r0.md)（拼包，未实现）。

### 2.4 其他仍然有效的决定

- LZMA SDK（ADR-0012）：配方的编码器字段可以取 liblzma 5.8.4 或 SDK 26.06 mf2 单流；SDK 配方的 `--jobs auto` 按 round(核数 ÷ 1.4) 计核；保留 `-fno-strict-aliasing`；不带 `-sdk` 的配方仍是 liblzma，含义不改。
- "很多东西都没有压缩的必要"（DEV-056）："省多少才压"应进入偏好档；存还是压由 SeedArc 决定。
- KindProbe：用户自己的 Rust 项目，与 SeedArc 是同级的独立仓库，由**另一个 Agent 独立**在它的 `seedarc` 分支上改造，任务书副本是 [kindprobe-requirements-r0](research/ideas/kindprobe-requirements-r0.md)。2026-12-02 用户问过能不能删掉旧的通用 CLI，只留 `seedarc-export` 和核心库；答复是可以，但只在 `seedarc` 分支上删，并且要先确认 `src/cli/` 里没有库或测试要用的代码，"不退化"比对要另找办法跑。用户不需要把这条写进任务书。我们一方仍是等它交付 `seedarc-r1` 后核对。
- GUI 很久以后才做，只有计划：[docs/gui-feature-plan.md](docs/gui-feature-plan.md)。

## 3. 仓库与工作区状态

- 分支 `main`。上一版快照到本阶段之前的提交：`97788f5`（种子的两种界面交互）、`47c1f11` / `341f92e`（DEV-062 中间档）、`c38b24d`（ADR-0013）、`9273cbe` / `b215a89`（DEV-063 `recipe-pack tier`）、`60840ca`（clang-format）、`8ef548f`（瘦身指导）、`29bea3d`（REF-001 拆分）。
- **本阶段的工作已经提交并推送（2026-12-02，用户要求）**：
  - `00a5e6d`：preference-search-r0 和 E1（DEV-064 / 065），GUI 规划与 user-vision 的链接；
  - `330ebba`：外部编解码器扫描和补测（DEV-066 / 066b）；
  - `07ccc0c`：preference-search-r1 和 T1 / T2（DEV-067 / 068）；
  - `b0ae4f3`：STATUS 和本交接文件；
  - `187ec2d`：三个新任务脚本改用 `Path.home()` 找服务器目录，不再写死账户的家目录（较早的任务脚本仍是写死的，没动）；
  - `8ea3656`：把本节和 STATUS 的几行改成"已提交"；
  - 推送之后又有一个提交，只把本文件里的"没有推送"改掉，同样已推送（`d50f076`）。
- **DEV-069 已提交并推送**（2026-12-02，用户要求）：
  - `0b3dbe6`：研究工具新增的输出、`codec_scan.py` 的 `t3` 集合、`t3_fastest.py` / `t3_task.py`、实验记录和印度、us2 的证据、r1、STATUS；
  - `d63db58`：把 STATUS、实验记录和本文件改成"已提交"，补上 DEV-069 的交接内容；
  - 推送之后又有一个提交，只把"未推送"改掉，同样已推送。
- 工作区里只剩永远不提交的 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log` 和 `research/scripts/__pycache__/`。
- `STATUS.md` 在工作区里是 CRLF（`core.autocrlf=true`），这是正常的。
- **不入库的本地物品**（`research/local/`，git 忽略）：
  - `dev065-input/`：E1 的任务输入；
  - `dev066-input/`、`dev066-artifacts/`，`dev066b-input/`、`dev066b-artifacts/`：外部扫描的输入、结果包和回执；
  - `dev068-input/`、`dev068-artifacts/`：T1 + T2 的输入、结果包（`69458529…`）、回执和解包 `x/`；
  - `dev069-input/`、`dev069-receipts/`、`dev069-artifacts/`：T3 的输入（源码 zip `8c5bba7c…`）、回执、结果包（`fd0c9a79…`）和解包 `x/`；
  - `us2-task/dev069/`、`us2-task/dev069-artifacts/`：DEV-069 的 us2 检查脚本、结果包（`800dbe22…`）、回执和解包 `x/`；
  - `us2-task/ref001/`、`us2-task/ref001-artifacts/`：REF-001-V 的 us2 部分；
  - `hk1-task/ref001-fuzz*`：REF-001-V 的香港 fuzz，包括可重入的重跑脚本 `ref001-fuzz-r2/input/task.sh`；
  - `dup-local-dev-r1/`：dev 数据树（本机副本）。
- `.in-tasks/` 里是各次远端任务的本地记录（不提交）。

## 4. 已实现的能力（研究工具，不是正式格式）

### 4.1 配方：映射修订 3（已有值的含义都没变）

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

- 文本形式：`solid/<codec>-<lvl>[e][-dict<N>MiB][-sdk]/g<k>-r<rule>/frame-<whole|NMiB>[/dedup]`，必须是规范拼写。
- **Zstd 在 SeedArc 里的行为和外部 `zstd --long` 不一样**：窗口跟着帧走（`window_log_for`）；长距离匹配只在级别 ≥ 16 且窗口 ≥ 2^27 时由库自动打开（DEV-026）。所以外部扫描的 Zstd 数字不能直接搬过来，要在 SeedArc 里实测（这正是 T1 的由来）。

### 4.2 研究工具

```text
seedarc_append4_study [--jobs N|auto [--memory-budget B]] [--stream-window jobs|all|N] [--trailer raw|zstd] COMMAND ...
  recipe-pack seed|explicit RECIPE DIR OUT     recipe-append OLD NEW_DIR OUT [RECIPE]
  recipe-pack tier smallest|smaller|medium|faster|fastest DIR OUT   （ADR-0013 修订 1；P4 起用 core 的档表，旧名报错）
  consolidate[-check] ARCHIVE [OUT] [RECIPE]   describe ARCHIVE   verify ARCHIVE DIR
  extract ARCHIVE PATH OUT_DIR NAME            memory-estimate RECIPE   payload-compare A B
  codec-probe / dup-probe / cut-probe（只测量）
```

- 源码：`research/tools/append4_study.cpp`（601 行）加六个片段 `append4_{volumes,plan_search,encode,container,decode,commands}.hpp`（REF-001）。档的映射表 P4 起只在 `core/solid/tiers.cpp`（`preference_tiers.hpp` 已删），测试是 `research.preference_tier`。
- `--jobs auto`（ADR-0009）：按"物理内存 50% − 常驻 − 预留"除以"最大帧 + 编码器估计"算 worker 数，上限 min(16, 核数, 帧数)；SDK 配方的核数取 round(核数 ÷ 1.4)。结果以 `{"jobs_auto":…}` 一行写到 stderr。
- `recipe-pack` 是流式的：只列路径和大小，帧编码时才读入，写到 `OUT.partial`，逐帧读回比对后才改名。
- `describe` 输出 JSON：包的字节数、文件数、trailer、每代的配方、帧数、最大帧原始字节、别名数。
- DEV-069 之后，打包的 JSON 还有 `frame_stored_bytes`（每帧压缩字节）、`frame_first_file`（每帧第一个文件的序号，没有文件指向的帧为 null）和 `phases`（`list_ms`、`layout_ms`、`encode_wall_ms`、`read_ms_sum`、`compress_ms_sum`、`write_ms_sum`、`finish_ms`、`verify_ms`、`workers`）。只加了输出，包的字节不变（印度、us2 都和 MSVC 参考核对过）。
- `verify` 解开每个文件逐字节比对；它的墙钟时间主要是 I/O 和比对，不能当成纯解码速度。

## 5. 本阶段的结果（dev 数据，没有碰留出集）

数据都是 dev 的 "all" 树（dup-local-dev-r1，544.7 MB，16 258 个文件，去重后流 491 439 783 B，SHA `1d6acc90…`）。机器是印度 4 vCPU（AMD EPYC 7K62）。

### 5.1 REF-001-V（远端复核，完成）

- us2 原生 GCC 14 Release：0 warning，CTest 53/53；写包哈希（有界 13 条 + SDK 11 条）与 MSVC 参考一致。
- us2 Clang 20 ASan+UBSan：0 warning，0 sanitizer 报告；`research.solid_recipe` 单独用 `cmake -P` 补跑通过（2 421 s）。
- 香港 fuzz：第一次跑了约 4.2 h 被外部事件重启（16 670 490 次，0 崩溃）；可重入脚本重跑 6 h，12 937 366 次（598 次/s），0 产物，cov 2 240，最小化语料 1 112 个文件。

### 5.2 E1（DEV-065）：抽样排序能否代表整包——不能

- 六种抽样组合都没通过事先的判定。最好的 file-256 在 all 树上的遗憾是 0.97%，64 MiB 抽样最高 17%。
- 排反的配方对全都牵涉帧、字典或 dedup 这类长距离结构。
- 按约定，r0 的搜索退化为"按约束在偏好档里挑"；E3 暂不做，E2（打包时间能否预测）仍然有用。

### 5.3 外部编解码器扫描（DEV-066 / 066b，项目外测量）

单流、单线程，用外部命令行工具压同一条去重流。解压时间约有 1 s、RSS 约有 21 MB 的测量地板。

| 单元 | 大小 | 压缩 | 说明 |
| --- | ---: | ---: | --- |
| zstd -12 / -15 / -17 `--long=27` | 86.7 / 84.3 / 78.8 MB | 25 / 82 / 162 s | 填上了常规与较快之间的洞 |
| zstd `-1` / `--fast=4`（开 long） | 105.5 / 140.1 MB | 3.3 / 3.1 s | |
| lz4 -1 | 178.3 MB | 1.34 s | 唯一占到 Zstd 没占的位置（最快一端） |
| bzip3 -b256 | 87.3 MB | 62 s（解压 64 s） | 被 zstd -12 long 压住 |
| PPMd o32（7za） | 89.8 MB | 153 s（解压 167 s） | PPMd o8 / o32 都被 zstd -9 压住 |
| zpaq -m5 | 比 xz 256 MiB 小 1.1% | 解压 2 510 s | 不实用 |
| brotli q11 lw28 | 比 xz 大 2.5% | 1 464 s | 不实用 |

- 两次扫描中重测的 7 个锚点字节完全相同；时间漂移 0–21%。
- 当时没测不开 long 的 zstd `--fast`，DEV-069 的 T3 补上了，见 §5.5。

### 5.4 T1 + T2（DEV-068）

- 任务 `20261202T132946Z-67dd3347`，13:30–14:26 UTC，exit 0；Release 0 warning，CTest 53/53，写包哈希与 MSVC 参考一致。
- **T1 通过**。落在 15–45 s 的有 zstd-12 整帧、zstd-15 32 / 128 MiB、zstd-17 32 MiB；按规则推荐字节最少的 **zstd-17 32 MiB：84.5 MB，43.2 s，verify 3.19 s**。
  - 离 45 s 上限只差 1.8 s（4%），而印度两次测量之间的漂移有 0–21%。
  - 邻格 zstd-17 128 MiB：80.0 MB，46.9 s，被时间界限卡掉，打包内存约 1.25 GiB（推荐格是 0.66 GiB）。
  - 锚点：常规档 LZMA2 32 MiB 73.5 MB / 77.6 s / verify 5.95 s；zstd-19 128 MiB 76.6 MB / 86.5 s / verify 3.39 s；zstd-9 95.8 MB / 7.9 s；zstd-3 106.5 MB / 5.1 s。
  - 顺带：zstd-19 128 MiB 可以作为常规档在"要求解压快"约束下的换族候选：体积多 4.1%，verify 快 43%。
- **T2：帧越大不一定越小**。`lzma2-9e-sdk`（64 MiB 字典）的字节：

  | 帧 | dedup | 无 dedup |
  | --- | ---: | ---: |
  | 16 MiB | 77 399 175 | 79 633 898 |
  | 32 MiB | 73 514 934 | 74 870 592 |
  | 64 MiB | **75 011 565** | **75 403 449** |
  | 128 MiB | 70 422 265 | 70 612 874 |
  | 256 MiB | 69 817 022 | 70 051 795 |

  - 两组都只在 32 → 64 MiB 这一步变大（dedup +2.0%，无 dedup +0.7%），其余都变小；与 E1 的字节一致，可以复现。
  - 已排除：帧内切块（SeedArc 的 SDK 用 solid 块、单块线程）；帧比字典大（64 MiB 帧最大一帧 66.1 MB，没超过字典；128 / 256 MiB 帧超过了字典，体积反而继续变小）。
  - 当时的猜想是"64 MiB 的帧边界把差别大的文件放进同一个 LZMA 流，把模型带偏了"；DEV-069 有了每帧字节后换了猜想，见 §5.5。

### 5.5 T3、较快档复测、T2 定位（DEV-069）

- 印度任务 `20261202T173019Z-4c4fcb6a`，29 min，exit 0；0 warning，CTest 53/53，写包哈希与 MSVC 参考一致。us2 任务 `20261202T173152Z-31397c0e`，99 min，exit 0：GCC 14 CTest 53/53、写包哈希一致；Clang 20 ASan+UBSan CTest 52/52 加 `solid_recipe`（`cmake -P`，2 463 s），报告 0；TSan `--jobs 3` 打包加 verify，报告 0。两边都已取回并 clean。
- **T3 外部一半**（单线程）：zstd -3 开 long 4.08 s、不开 2.75 s；-1 2.28 s；`--fast=1` 2.19 s；`--fast=4` 2.01 s（165.6 MB）；lz4 -1 1.38 s（178.3 MB）。不比 lz4 大的 zstd 单元里最快的是 lz4 的 1.45 倍，**没到 1.5 倍**。
- **T3 SeedArc 一半**（最快档 zstd-3，4 个 worker，一次调用 4 961 ms）：列目录 961、串行 layout（CRC32C + dedup）821、编码墙钟 1 046（压缩合计 2 869）、写索引和 trailer 570、verify 1 553 ms。压缩只占 14.5%，**远没到一半**；换 LZ4 估计只快约 7%。
- 结论：最快档保持 zstd-3，不引进 LZ4。最快档要再快，该动的是 verify、列目录和串行 layout 这些工程开销，属于产品化时的工作。
- **较快档复测**：zstd-17 32 MiB 三轮 42.10 / 42.43 / 42.60 s，平均 42.4 s ≤ 45 s，保留；邻格 128 MiB 平均 46.3 s，仍超限。
- **T2 定位**：32 → 64 MiB 变大的部分全在 rustup 的 Windows 工具链二进制（64 MiB 帧的 4–8 帧）；cargo 源码那几帧照常小约 1.3%。新猜想（未验证）：rustup 里两套几乎相同的工具链（1.85.0 和 stable）被 64 MiB 的帧边界分到不同帧，长距离匹配断了；128 MiB 帧又能装进同一帧。

### 5.6 更早的关键结果（摘要）

- LZMA SDK mf2：完整归档每格小 0.18–0.50%，1–2 个 worker 时快 1.40–1.61×；字节在多台机器、多个工具链之间相同（DEV-054 / 057 / 059 / 060 / 061）。
- DEV-062：中档（较小）在印度 2 个 worker 时比 7z 多线程小 2.61%、快 1.74×；只有 1 个 worker 时比小档还慢。
- DEV-056：Downloads 里 57% 的字节不值得压；只靠 KindProbe 的格式名单，就能以 83 MiB 的损失跳过 49 GiB。

## 6. 构建、测试与环境

### 6.1 本机 MSVC

```powershell
$env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
cmake --preset msvc-vs2026-release -B build/msvc-sdk -DSEEDARC_BUILD_RESEARCH_TOOLS=ON
cmake --build build/msvc-sdk --config Release --parallel
ctest --test-dir build/msvc-sdk -C Release --output-on-failure --parallel 4
```

- 共 52 项（Linux 上 53 项，多一个 fuzz replay），约 7 min。shell 默认没有 `VCPKG_ROOT`，preset 会找不到 toolchain。
- 执行命令用的是 PowerShell 7（pwsh 7.7），不是 Windows PowerShell 5.1。

### 6.2 WSL

- 原生克隆 `~/SeedArc-append`（构建目录 `build/ad-gcc`、`build/ad-asan`）；REF-001 的独立 worktree `~/SeedArc-ref001` 在 `29bea3d`，用于编 fuzz 程序。用之前先看 `git status`，再 `git fetch` 并 detach 到需要的提交。
- vcpkg：`-DVCPKG_INSTALLED_DIR=~/SeedArc-append/build/ap-gcc-linux-release/vcpkg_installed -DVCPKG_MANIFEST_INSTALL=OFF`。ASan 构建要同时设 `CMAKE_C_FLAGS`，SDK 的 C 源码才带检查。
- 从 Git Bash 调 `wsl.exe` 会改写路径；**从 PowerShell 调 WSL**。脚本先写到 scratchpad，用 `sed 's/\r$//'` 复制到 WSL 的 ~ 下再运行。
- 研究脚本上服务器之前，先在 WSL 用小树把 `run` 和 `analyse` 完整跑一遍（DEV-068 用的是 1.5 MB 的 docs 副本）。

### 6.3 印度（`in-long-task` skill，`in_task.py`）

- 命令：`preflight / prepare [--exclusive] / start / status / fetch --output DIR ID / clean --receipt RECEIPT ID`。
- **`fetch --output` 要给一个目录**。给的是文件名，它会建一个以 `.tar.gz` 结尾的目录，把包和回执放进去（DEV-068 踩过）。
- 输入目录上限 16 MiB。源码 zip：

  ```powershell
  git archive --format=zip -o source.zip HEAD -- .clang-format .clang-tidy .gitattributes CMakeLists.txt CMakePresets.json LICENSE cli core fuzz research/scripts research/tools tests third_party vcpkg-configuration.json vcpkg.json
  ```

  `29bea3d` 的 zip 是 `57f711ea…`（1 846 036 B），E1、DEV-068 和 REF-001-V 用的是它。DEV-069 改了研究工具，用的是 `git stash create` 快照打的 `8c5bba7c…`（1 874 471 B）。和 `0b3dbe6` 打出的 zip 逐文件比过：共有的文件全部相同，只少了 `t3_fastest.py` 和 `t3_task.py`（当时没有被 Git 跟踪，`stash create` 不带；它们是单独上传的）。之后的任务从 `0b3dbe6` 或更新的提交重新打 zip，不要再用 `57f711ea…`。
- **任务模板**：`research/scripts/t3_task.py`（最新，由 `tier_t1t2_task.py` 派生，多了 apt 下载外部工具）或 `tier_t1t2_task.py`。第 1–3 步：用固定工具链构建 Release、跑完整 CTest、用 `check_bounded_solid.cmake` 把写包哈希和 MSVC 参考 `cross-reference.json` 对一遍，再编出 zstd 1.5.7；第 4 步跑实验脚本。新实验只需换第 4 步。
- 固定工具链借用服务器上一个老任务的 `work` 目录（GCC 14 和 vcpkg），**这个目录不能清理**；preflight 把它和其他老任务列成 `unknown-or-not-started` 是正常的。
- 监控补丁：prepare 之后运行 `research/experiments/20261126-codec-capabilities-main-001/task-monitor-patch.py TASK_ID`，再 `git checkout --` 恢复同目录的 `monitor-patch.json`，并把补丁记录复制进本次实验目录。
- 外部工具的 apt 下载要强制 IPv4 并重试（`-o Acquire::ForceIPv4=true -o Acquire::Retries=3`）；找程序时找真正的 ELF，Ubuntu 的 `/usr/bin/7za` 只是包装脚本。
- 刚 start 之后查状态，SSH 偶尔会被断开；重试一次就好，**不要重新 start**。

### 6.4 us2 与香港

- us2：客户端 `research/local/us2-task/us2_task.py`，命令同 `in_task.py`，走 Tailscale。3 vCPU Sandy Bridge（没有 AVX2），2 GiB 内存，有 GCC 14 和 Clang 20。
  - us2 上 ASan 的 `research.solid_recipe` 要约 2 400–2 600 s，会撞上它自己的 CTest TIMEOUT 属性（2 400 s），`ctest --timeout` 覆盖不了。要用 `cmake -P` 单独跑 `check_solid_recipe.cmake`。
- 香港：只有 1 vCPU、961 MB 内存，只在用户点名时用；客户端在 `research/local/hk1-task/`。长任务要写成可重入的（用 `started.epoch` 记预算、每次尝试单独一个日志），因为 unit 可能被外部重启。

### 6.5 工具版本

本机 Python 3.15，印度和 us2 是 3.12，WSL 是 3.14；LZMA SDK 26.06；liblzma 5.8.4；zstd 1.5.7。

## 7. 下一步（建议顺序；开始前先和用户确认）

用户 2026-12-02 同意的顺序：**T2 验证 → 把研究工具搬进 core（同时洗掉工程开销）→ 在 core 上做 E2、T4 → 留出集 → 冻结格式**。搬进 core 的包先标成预发布、不承诺兼容。

1. **T2 验证（DEV-070，完成）**：[记录](research/experiments/20261202-t2-split-main-001/record.md)。精确分解查明是 64 MiB 帧边界拆开了 rustup 1.85.0 的 `libstd-….rlib` 与 `std-….dll` / `.pdb`（分开多 2.43 MB）；"合并变差"和"两套工具链"都不成立。常规档 32 MiB 不变；按内容放帧边界值得在冻结前研究，和大文件的存法一起考虑。
2. **搬进 core**：计划 [docs/core-port-plan.md](docs/core-port-plan.md)，§9 的 5 件事用户 2026-12-02 已全部定下（删 M3 与早期种子研究、`.sarc` 改作新扩展名、所有档边写边验、研究工具改调 core、大文件 v1 切段每段一帧）。P0.5 删除已按 §9.2 清单做完（用户同意，未提交；两套构建 0 warning；us2 上 CTest 31/31、ASan+UBSan 30/30、append4 参考哈希不变，见 STATUS 顶部）。最小闭环（流式打包、容器、解码、verify、安全解压）进 `libseedarc`，CLI 先做 `compress --tier`、`extract`、`verify`、`describe`；core 打出的包要与研究工具逐字节相同。档名直接用新名（[ADR-0013 修订 1](docs/decisions/0013-preference-tiers.md)）。**注意**：研究工具遇到大于帧上限的文件直接报错，32 MiB 帧的三档碰到超过 32 MiB 的文件都会失败；整树 1 GiB、20 万文件也只是实验上限。大文件怎么存要在冻结格式前定（计划 §2.1）。
3. **洗掉最快档的工程开销**（T3：verify 31%、列目录 19%、串行 CRC/dedup 17%、写索引 11%）：前三项不改包的字节；trailer 的 zstd-19 改级别会改字节，要和格式一起定。
4. **E2**（打包时间能否预测）和 **T4**（规则会不会选出明显更差的配方）：都在搬进 core 以后、在 core 上做。E2 放在后面，是因为最快档的时间大半是搬的时候要洗掉的开销，在研究工具上测会过时。
5. 留出集上的一次性评估：五档定稿以后再做，数据来源由用户定。
6. 以前留下的、仍然待定的：
   - 向上游 `ip7z/7zip` 报告两个 SDK 问题（对外发布，要用户同意；材料在 DEV-054 记录的 `sdk-patch/`）；
   - KindProbe 交付 `seedarc-r1` 后核对，再设计 SeedArc 一侧的"存还是压"分类器；
   - CLion 阶段检查（MCP 现在连不上）。

## 8. 坑与经验（新增的在前）

- **本机不跑长测试**（用户 2026-12-02）：只做短暂构建。DEV-069 在 WSL 上跑的完整 CTest 被会话结束打断，结果作废，后来交给 us2 补跑。完整 CTest、ASan 和 TSan 都放到服务器上。
- **us2 任务的本地回执** 在 `fetch --output` 给的目录里（`<ID>.receipt.json`），`clean --receipt` 用它；印度的回执放在 `research/local/dev0xx-receipts/`。
- 在任务里生成合成数据时，先算好总大小再写进计划：DEV-069 的 TSan 树估成约 70 MB，实际是 173 MB。

- **PowerShell 里 `Move-Item 目录\* 不存在的目标`** 会把第一个文件改名成那个目标、其余的报错。DEV-068 因此把回执改成了 `tmp-`，已经改回。移动多个文件时目标要先建成目录。
- **`fetch --output`** 要给目录，见 §6.3。
- **远端 unit 可能被外部事件重启**（香港第一次 fuzz）。长任务脚本要可重入：`mkdir -p`、预算从 `started.epoch` 算、每次尝试单独的日志。在 `set -o pipefail` 下，用 `ls` 找日志找不到时会让脚本直接退出，要改成循环判断；`ldd` 对静态程序会失败，要加 `|| true`。
- **从 Git Bash 调 `wsl.exe`** 会改写路径参数；从 PowerShell 调。
- **PowerShell 字符串替换** 遇到 CRLF 和 here-string 容易对不上；改文件用 Edit 工具。
- **外部工具测量的地板**：解压约 1 s、maxrss 约 21 MB（Python fork 之后 exec 前的内存）。比较小数字时要扣掉。
- **印度计时漂移 0–21%**：同一单元两次任务之间。贴着界限的结论要复测。
- **PowerShell 里不能用 `git commit -F -` 加 here-string**：先用 Write 把提交信息写进 scratchpad 的文件，再 `git commit -F 文件`。
- **Bash 工具会把命令里的 `\\n` 变成真的换行**；含 `\n` 的补丁先写成临时文件。
- `wsl.exe bash -c` 会经过 zsh，`$变量` 会被提前展开；脚本写到文件再运行。
- `py_compile` 或直接运行会在 `research/scripts/` 下生成 `__pycache__`；运行时加 `-B`，不要提交。
- us2 偶尔 SSH 超时；查状态失败时重试，不要重新 start。
- 上一版快照第 8 节的其他坑仍然有效：`wslpath` 丢反斜杠、`--verbose` 编译日志要过滤、笔记本计时噪声可达 40%、`pkill -f` 会杀掉自己、`pipefail` 加 `head` 得到 141、SDK 源码只读且是 CRLF、UBSan 普查要 `halt_on_error=0`。

## 9. 本次交接时的核对

- 写于 2026-12-02，DEV-068 完成之后，并已推送；同日 DEV-069 完成后更新，DEV-069 已提交并推送。
- 远端：DEV-065、DEV-066（两次）、DEV-066b、DEV-068、DEV-069 的印度任务，REF-001-V 和 DEV-069 的 us2 任务，香港两次 fuzz，都已经取回并 clean。没有运行中的任务。
- `docs/users_idea/` 两份原稿的 SHA256 在 DEV-069 之后复核，没有变化（`368ad5b9…`、`550dd2ba…`）。
- DEV-069 的检查见 §5.5。CLion 没有检查（MCP 连不上）。
