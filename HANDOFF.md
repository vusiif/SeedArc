# SeedArc 交接快照

更新：2026-12-16，主 Agent（Claude）因额度不足交接。基线 `main` = `origin/main` = `0016c81`（本次交接文档的改动另行提交，见第 7 节）。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS 任务表。上一版快照：`git show 9264728:HANDOFF.md`（2026-12-15）。

用户原话："把交接文档还有其他的文档都写详细一点，我们额度不够了，我要用其他agent接着开发"。

---

## 0. 五分钟上手

1. 读 [AGENTS.md](AGENTS.md)（权限分级 A / B / C、工程底线、研究归档）和本文件。
2. `git status`、`git log --oneline -5`，确认在 `main`、基线是 `0016c81` 或之后。
3. 看 `docs/users_idea/` 两份原稿哈希是否还是 `368ad5b9…`、`550dd2ba…`（PowerShell：`Get-FileHash docs/users_idea/* -Algorithm SHA256`）。变了就先读新内容、评估影响，写进 STATUS。
4. 从第 3 节的待办里挑任务，在 STATUS 任务表登记（任务 ID、负责人、写入范围、状态）后再动手。
5. 构建：本机 MSVC 用 `cmake --preset msvc-vs2026-release`、`cmake --build --preset msvc-vs2026-release`，测试 `ctest --test-dir build/msvc-vs2026-release -C Release -R <名字>`。全量 CTest 要几个小时（`solid.archive` 超时 2700 s），不要在本机随手跑全量。WSL 见第 6 节。

---

## 1. 项目现在在哪里

- 格式 v1 已冻结（ADR-0017），映射修订 4 / 5（修订 5 = 逐文件 x86 BCJ，ADR-0019）。五档 `smallest / smaller / medium / faster / fastest` 的配方在 [core/solid/tiers.cpp](core/solid/tiers.cpp)。
- CLI `seedarc`：compress / append / consolidate / splice / split / describe / list / verify / extract（`seedarc --help` 有完整用法）。GUI（Qt，仅 Windows）已有追加、整理、历史、拼包、拆包（GUI-002，`3a6af08`）。
- **没有真实用户、没有真实归档**（记忆 alpha-no-users）：被取代的格式和实验可以早删，但冻结格式的兼容承诺照常遵守。

## 2. 本会话做完的事（2026-12-15 至 12-16，全部已提交并推送）

| 提交 | 内容 |
| --- | --- |
| `994bbb6` | 离线参数搜索列入计划（[开发计划 M6](docs/development-plan.md)），分给搜索 Agent（DEV-071，交接 [HANDOFF-param-search.md](HANDOFF-param-search.md)）；右键集成计划 [shell-integration-plan](docs/shell-integration-plan.md) |
| `9264728` | [ADR-0021](docs/decisions/0021-remove-files.md) 从包里删除文件（**已接受，未实现**，见第 3.2 节）；`archive-format.md` §5 记下格式 v2 候选"允许空包"；本机文件夹清理记录 |
| `0016c81` | **DEV-072 KindProbe 只读匹配器**（见第 3.1 节） |

另外：文档已同步到用户的私有文档仓库（`vusiif/project-docs` 的 `SeedArc/` 目录，提交 `95cab6d`），以后要不要再同步，等用户说。

本机清理（用户"只清第一类"，2026-12-15）：R29 / R30 worktree 与分支、旧 `build/*` 目录、`.sandbox-test`、各处 `__pycache__`、WSL 上一批一次性目录和旧 worktree。**没删的**（等用户另行决定）：`research/local/` 里的留出集 r1、r2、r2-build1、r3（约 56 GB），旧实验中间产物（约 4.2 GB），WSL 的 `bench`、`corpora`、`SeedArc-tune`，WSL `SeedArc-append`（有 9 个未提交修改，保留）。远端分支 `gui-ui1`、`gui-ui1b` 删不删先问用户。

---

## 3. 待办（按建议顺序）

### 3.1 KindProbe 接入打包：先测量（DEV-073），再 ADR，再实现 ← 建议下一个做

**背景**：用户 2026-12-16 发现早就为 SeedArc 做好的格式识别器 [KindProbe](https://github.com/vusiif/KindProbe)（`seedarc` 分支，标签 `seedarc-r2`）一直没接进来，"还一直在傻啦吧唧地压缩视频和图片"。

**已完成（DEV-072，`0016c81`）**：
- `third_party/kindprobe/`：seedarc-r2 原样 7 个文件 + [UPSTREAM.md](third_party/kindprobe/UPSTREAM.md)（来源、SHA256、许可、Apache Tika 署名、更新方法）。`.gitattributes` 对它设 `-text`。
- `core/include/seedarc/kind_probe.hpp`（命名空间 `seedarc::experimental::kind`）：`Ruleset::parse`、`Ruleset::probe(Input{head, tail, size, read_at})` → `Result{format, container, payload, limited, facts}`；`builtin_ruleset()` 是编进库的规则（CMake 配置时校验 `rules.json` 的 SHA256，不符即失败）。
- `core/kind/json_reader.{hpp,cpp}`（严格 JSON：只 ASCII、只非负整数、拒绝重复键）、`core/kind/kind_probe.cpp`（按 `third_party/kindprobe/seedarc/CHECKS.md` 独立实现的 20 个检查，只接受版本完全一致的检查）、`core/kind/builtin_rules.cpp`。
- 测试 `tests/kind_probe_tests.cpp`，CTest 名 `kind.vectors`：1386 条向量、确定性、读取预算、20 种坏规则集拒绝、JSON 边界。MSVC Release、WSL GCC 15.2 Release、WSL Clang ASan+UBSan 全部 1386/1386、0 警告。**未跑**：全量 CTest、fuzz、CLion 诊断。
- 实现时的一个坑：rules.json 有两条规则（`pdf-header-scan`、`text-utf8`）没有任何匹配条件，只靠检查判断，解析器必须允许；但"既无条件又无检查"的规则要拒绝。

**用户已定的接入规则（2026-12-16，详见 [kindprobe-store-r0](research/ideas/kindprobe-store-r0.md) §3）**：
- smallest 档照样全部试压（"最小档自然都要尝试压"）。
- 其余四档只对 `payload = compressed` 且 `limited = false` 的文件跳过压缩。
- `unknown`、`mixed`、`limited` 一律照旧压缩（"这些你说的对"）。
- 用户想按格式实测压了是变大还是变小。

**关键发现（接手者须核对）**：格式 v1 每代只有一个配方、一个编解码器，帧表没有逐帧编解码器字段，配方空间里也没有 Store。所以"跳过压缩"**不能只改 `tiers.cpp` / `pack_tree`**，要新映射修订（例如修订 6 的"存储组"）或格式 v2，属 **C 级**，需用户批准。三个候选写法见想法稿 §4。

**下一步**：
1. DEV-073：按想法稿 §5 在本机做按格式测量（先写 `research/tools/kind_scan`，再跑 E1–E4）。本机数据只在本机用，不上传。
2. 带着数据起草接入 ADR（ADR-0022），问用户选写法和阈值。
3. 用户批准后实现，含往返、跨工具链确定性、负面测试、fuzz 语料。
4. 搜索 Agent 的接入草案（分支 `param-search` 上的 `research/ideas/offline-param-search-r2-core-integration.md`）§5–6 有可用的实测：只看前 4 KiB 熵会漏判 FLAC、ISO、PE 安装包；Windows 冷缓存下几万个文件光打开就要几秒。设计时参考，但合并前它只在分支上。

### 3.2 ADR-0021：从包里删除文件（已接受，未实现）

[ADR-0021](docs/decisions/0021-remove-files.md) 用户逐项定了：
- D1 按代重建：不涉及的代原样复制帧字节，涉及的代用本代配方重打剩下的文件，全删光的代去掉；
- D2 删空的上级目录**记成空目录**（只记最深一层，规则在 ADR 里写明；这项不是我推荐的，是用户选的，不要改）；
- D3 命令名 `remove`，带只读预检；
- D4 删完为空 → 拒绝（v1 读取端拒绝空包；"允许空包"记为格式 v2 候选）；
- D5 重建的代只用该代自己的配方。

不改格式、不改映射，B 级。实现参照拼包 / 拆包（ADR-0020，`core/solid/splice.cpp`）的按代搬运；ADR 里有验收条件。和 3.1 的接入互相影响：如果先做 3.1 的新修订，删除的重建逻辑要认识新修订。

### 3.3 DEV-071 收尾（离线参数搜索，搜索 Agent 的线）

- 搜索 Agent（Gemini 4 Neon）在分支 **`param-search`**（只在本机，独立 worktree `..\SeedArc-param-search`，**未推送**）上完成了三轮：第一轮 ops-headroom（`bfa75d6`）、路线 B（`eea7a99`）、路线 A（`57c2785`）。结论：**不改现行五档，不消耗 holdout-r4**；路线 A 证明不可压内容一混入，低级别 LZMA2 就比 zstd-15 慢很多，这正是 3.1 要解决的。
- 三台服务器（印度 vps-in1、美国 vps-us2、香港 vps-hk1）**都已释放、空闲**。用户在长任务期间会停服务器的 `apt-daily-upgrade.timer`，如果还停着，提醒用户重新启动。
- `main` 上 STATUS 的 DEV-071 行还停在"第一轮运行中"，最新状态在分支的 STATUS 里。**要用户决定**：是否把 `param-search` 合并回 `main`（合并由协调者审核，推送 / 合并须用户同意）、是否结束这条线。合并时 STATUS 的 DEV-071 行会冲突，用分支上的版本。

### 3.4 其余（未排期）

1. 用户试用 GUI（2026-12-18 未人工点过的界面交互已改由 `gui.widgets` 自动检查，见 STATUS V1-001）；~~核心库小事：追加时大小写冲突的报错不带路径~~（2026-12-18 已修，见 STATUS DEV-076）。
2. 安装包与右键集成按 [shell-integration-plan](docs/shell-integration-plan.md)；在用户机器上跑安装程序、改注册表属 C 级，先确认；签名方案待用户选。
3. M4 验收与 M5 / 发布门槛的选择。
4. WSL fuzz 最小化语料 `~/fuzz-review-followup/min-*` 是否并入 `fuzz/corpus/`，待用户定。
5. `in-long-task`、`remote-servers` 两个 skill 仍写"香港只作备用"，用户已说香港也可以用（记忆已记，skill 未改）。
6. 第 2 节"没删的"本机 / WSL 数据，等用户决定。

---

## 4. 本机、WSL 与服务器

- **本机**：Windows 10，PowerShell 7 优先（用户偏好），MSVC VS 2026（构建目录 `build/msvc-vs2026-release` 等，预设见 `CMakePresets.json`）。CLion MCP 经常连不上，诊断只是辅助（记忆规则），连不上就记一句，不当阻塞。
- **WSL**：GCC 15.2、Clang、Ninja、vcpkg 在 `~/vcpkg`。**非交互 shell 里没有 `VCPKG_ROOT`**，要先 `export VCPKG_ROOT=~/vcpkg` 再 `cmake --preset gcc-linux-release` / `clang-linux-asan-ubsan`。主克隆 `~/SeedArc`（本地分支较旧，用 `git fetch` 后基于 `origin/main` 开分离 worktree）。本会话留了一个 worktree **`~/kind-check`**（`origin/main` + 当时未提交的 KindProbe 文件，现在都已提交），可以删：`cd ~/SeedArc && git worktree remove --force ~/kind-check`（删前确认没有要留的东西）。
- **服务器**：三台都空闲。用法看 `remote-servers`、`in-long-task`、`hk-long-task`、`rclone-transfer` 这几个 skill；正式计时只在印度；香港可以直接选用。每次上传 / 下载都要用户逐次同意，并计时、记进 `research/local/transfer-log.jsonl`；本地代理会让上传绕道美国，慢是正常的；大文件分块并行传。

## 5. 规矩速记（详见 AGENTS.md 与用户记忆）

- **只有用户说了才提交 / 推送**。提交前逐个 stage，grep 一遍本机路径（`C:\Users`、`/home/`、`/mnt/c`）、用户名、服务器地址、邮箱；提交信息写清实际验证了什么、没验证什么。
- 不做未授权的破坏性 git 操作（`reset --hard`、`clean -fdx`、强推）。
- **C 级要先确认**：改冻结格式、映射修订、破坏兼容、删用户数据、系统级安装 / 注册表。
- 本机测试数据（Music、Desktop、Downloads）只在本机用，路径不进提交；公司数据（tt、星闪）永不上传、不参与实验。
- 本机可以跑到几个小时；多小时的任务（包括全量 CTest）放服务器。
- smallest 档只看字节、不拿字节换速度；ARM / RISC-V 过滤器不要主动提。
- 研究工作按 [research/README.md](research/README.md) 归档；负结果照记；没运行就写"未运行"。
- 新的第三方源码放 `third_party/`，写 UPSTREAM.md（KindProbe 就是范例）。
- 省着用额度。

## 6. 本会话学到、容易踩的坑

- PowerShell 把 here-string 管道给 `git commit -F -` 会出错；把提交信息写到临时文件再 `git commit -F <文件>`。
- 一个文件里混着两件事的改动时，可以把中间版本 `git hash-object -w` 写成 blob，再 `git update-index --cacheinfo` 只暂存那一部分。
- MSVC 字符串字面量有 64 KB 上限，所以 `rules.json` 是以字节数组编进去的（`core/CMakeLists.txt` 里用 `file(READ … HEX)` 生成）。
- `research/local/` 被 git 忽略，新 worktree 里没有它，要从主检出目录读。

## 7. 未提交的改动

写这份交接时新增 / 修改了：`HANDOFF.md`（本文件）、`STATUS.md`（交接说明、DEV-072 行状态、新 DEV-073 行）、`docs/development-plan.md`（M6 加 KindProbe 接入）、新文件 [research/ideas/kindprobe-store-r0.md](research/ideas/kindprobe-store-r0.md)。是否提交以用户的指示为准。

## 8. 交接给谁

- 主线（3.1、3.2、3.4）：新的主 Agent。
- DEV-071：搜索 Agent 的线已收尾，等用户决定合并与否（3.3），合并审核由主 Agent 做。
