# SeedArc 交接快照

更新：2026-12-18，完成全项目代码量与软件体积精简只读审查（SLIM-001），并由主 Agent 核对、更正了报告中的错误（见 3.1）。基线 `main` = `origin/main` = `6fdc98c`（本次新增审查报告与交接更新未提交，见第 7 节）。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS 任务表。上一版快照：`git show a958ca9:HANDOFF.md`（2026-12-16）。

---

## 0. 五分钟上手

1. 读 [AGENTS.md](AGENTS.md)（权限分级 A / B / C、工程底线、研究归档）和本文件。
2. `git status`、`git log --oneline -5`，确认在 `main`、基线是 `6fdc98c` 或之后。
3. 看 `docs/users_idea/` 两份原稿哈希是否还是 `368ad5b9…`、`550dd2ba…`（PowerShell：`Get-FileHash docs/users_idea/* -Algorithm SHA256`）。变了就先读新内容、评估影响，写进 STATUS。
4. 从第 3 节的待办里挑任务，在 STATUS 任务表登记（任务 ID、负责人、写入范围、状态）后再动手。
5. 构建：本机 MSVC 用 `cmake --preset msvc-vs2026-release`、`cmake --build --preset msvc-vs2026-release`，测试 `ctest --test-dir build/msvc-vs2026-release -C Release -R <名字>`。全量 CTest 要几个小时（`solid.archive` 超时 2700 s），不要在本机随手跑全量。WSL 见第 6 节。

---

## 1. 项目现在在哪里

- 格式 v1 已冻结（ADR-0017），映射修订 4 / 5 / 6（修订 5 = 逐文件 x86 BCJ，ADR-0019；修订 6 = KindProbe 已压缩文件存储组 `/store`，ADR-0022）。五档 `smallest / smaller / medium / faster / fastest` 的配方在 [core/solid/tiers.cpp](core/solid/tiers.cpp)。
- CLI `seedarc`：compress / append / consolidate / splice / split / remove / describe / list / verify / extract（`seedarc --help` 有完整用法）。GUI（Qt，仅 Windows）已覆盖浏览、打包、追加、整理、拼包、拆包、删文件、设置与 `gui.widgets` 控件自动测试（GUI-001～005、V1-001）。
- **没有真实用户、没有真实归档**（记忆 alpha-no-users）：被取代的格式和实验可以早删，但冻结格式的兼容承诺照常遵守。

## 2. 自 `0016c81` 以来已合入 `main` 的工作（到 `6fdc98c`）

| 提交 | 内容 |
| --- | --- |
| `fc86488` | DEV-071 离线参数搜索合并收尾（不改现行五档，未消耗 `holdout-r4`） |
| `f9876fe` / `d4dd20e` | DEV-073 按格式测量 + [ADR-0022](docs/decisions/0022-mapping-revision-6-kindprobe-store.md) + DEV-074 映射修订 6（KindProbe `/store`）落地 |
| `1ea3bc5` | DEV-075 [ADR-0021](docs/decisions/0021-remove-files.md) 从包里删除文件（`remove`）落地 |
| `512bb5a` / `c9db8ef` | GUI-003（接入 `remove`、rev 6 能力摘要等）+ DEV-076（路径冲突报错带上两条路径） |
| `f681520` / `b49b630` | GUI-004 / GUI-005（界面布局、文案、字号尺度与隐藏代历史等审美修整） |
| `87e03f9` / `6fdc98c` | V1-001 收尾（拆 `seedarc_gui_widgets`、新增 `gui.widgets` 测试、补 clang-format 与 R30 精确错误码） |

另：全项目代码量与软件体积精简审查（SLIM-001）已完成，报告见 [SeedArc_代码与体积精简审查报告_2026-12-18.md](docs/review_results/SeedArc_代码与体积精简审查报告_2026-12-18.md)（只读审查，未改产品代码）。

## 3. 待办（按建议顺序）

### 3.1 代码量与体积精简（SLIM-001 后续，待用户确认批次）

[审查报告](docs/review_results/SeedArc_代码与体积精简审查报告_2026-12-18.md) 由主 Agent 2026-12-18 对照仓库和构建产物逐条核对过，核对结果写在报告末尾"十、核对与更正"。要点：

- **2026-12-18 已做完下面三项及"其余可小步做的"两项（SLIM-002，未提交，详见 STATUS 任务表）**：`dist/` 降到 6 个文件 32,516,320 B；全量 CTest 42/42。
- **属实、可先做**（收益确定，风险很低）：
  1. 收紧 `windeployqt`：`dist/` 20 个文件共 61,298,296 B；`seedarc_gui.exe` 只导入 Qt6Core / Gui / Widgets 和 dwmapi，图标为代码绘制、无 qrc、强制 Fusion，软件 OpenGL、D3D 编译器、Network / TLS、触摸、SVG 和图片插件都用不上，约省 28.5 MB。同步更新 `gui/README.md` 的部署命令。改完必须实际启动 `dist/` 里的 GUI 并走一遍主要页面。
  2. 删除重复语料 `fuzz/corpus/solid/core-v1-spliced.sarc`：与 `tests/golden/v1/spliced.sarc` 逐字节相同（SHA256 `DB6F5A4B…`），`fuzz.replay.solid` 改为直接用金样本。
  3. 小修：`solid_archive.cpp:7` 未使用的 `archive_path.hpp` include；`browse_page.cpp:1169` tooltip 改用 `plainToolTip()`（写法统一；Windows 文件名不能含 `<` `>`，实际风险几乎为零，不算安全问题）。
- **报告有误，已更正**：MSVC Release 并非"未启用函数级链接与 COMDAT 折叠"。`/O2` 已含 `/Gy`，链接命令无 `/DEBUG`，MSVC 默认 `/OPT:REF,ICF` 已开，只缺 `/Gw`。因此 Windows 上"`/Gy` + `/OPT` 回收 50–150 KB""`MtDec.c` 整个链进 exe""`codec.cpp` 移出核心库省体积"基本不成立。函数级段与 `--gc-sections` 只对 Linux GCC / Clang（仅 CLI）有意义，要先实测。
- **2026-12-18 第 2 批已实测（SLIM-003，[记录](research/experiments/20261218-slim-buildflags-main-001/record.md)）**：`/Gw` 0 字节、MSVC LTO 不值得；GCC LTO 省 Linux CLI 11.5%（待印度测吞吐）；zstd 旧格式确实链入，每个 Windows exe 约 53 KB。下面一条中相应项以此为准。
- **2026-12-19**：印度计时显示 GCC LTO 体积 −10.7%、速度内存不变、归档不变（SLIM-004），用户同意后 Linux GCC Release 默认开 LTO（SLIM-006，Clang / MSVC 不开）。
- **2026-12-18 用户决定**：`<format>` 已去掉（SLIM-005，CLI −204,800 B）；**`rules.json` 预编译不做**（会碰修订 6 的分组行为，收益不抵风险与维护），不要再提；zstd 旧格式暂缓。
- **只是估算、未实测**：LTO、冷路径 `/O1`、GUI / `core/solid` 重构的行数收益、`core/kind` 预编规则表的 ~180 KB。`/O1`、LTO、zstd overlay port（关 `ZSTD_LEGACY_SUPPORT`）属 B 级，先测再定。`zstd.lib` 里确有 v01–v07 旧格式对象，是否真链进 exe 未确认（需要 map 文件）。
- **大块重构先别动**：报告第 3、4 批（GUI 抽组件、`OperationRunner` 去模板、合并 `splice` / `remove` / `extract` 管线、`safe_output` / `input_tree` 跨平台抽公共）牵动面大。用户路线是"先把 v1 优化到好用"，做不做、做多少由用户决定，不要自行开工。
- 其余可小步做的：`TreeFiles::append` 对开头 64 KiB 算了两次 CRC（`input_source.hpp:174-179`）；删除操作失败 / 取消后 `activeRemove*` 未清空（下次开始时被覆盖，无可见影响）。

### 3.2 v1 剩余收尾项与未排期事项

1. **v1.0.0（REL-100，2026-12-19）**：用户选定 MSVC 默认开 `/guard:cf`、版本 1.0.0、tag `v1.0.0`、M4 记为已验收；[发布说明](docs/release-notes/v1.0.0.md)。tag 推送前先问用户。
2. **DEV-074 / DEV-075 / V1-001 远端补测**：若后续修改代码，按需在 WSL / 服务器补跑全量与长时间 fuzz。
3. **安装包与右键集成**：按 [shell-integration-plan](docs/shell-integration-plan.md)；改系统注册表属 C 级，先确认；签名方案待用户选。
4. **M4 / M5 与发布门槛**：M4 正式验收记录、M5 预算搜索（待评估是否结合 KindProbe 对纯可压流做轻量选种）及 M6 发布门槛。
5. **遗留杂项**：WSL fuzz 最小化语料 `~/fuzz-review-followup/min-*` 是否并入 `fuzz/corpus/`；`in-long-task`、`remote-servers` skill 更新香港服务器说明；第 2 节历史数据（`research/local/` 留出集 r1–r3、旧产物、WSL 旧目录等）与远端旧分支 `gui-ui1`/`gui-ui1b` 清理等用户决定；服务器 `apt-daily-upgrade.timer` 若仍停着提醒用户重启。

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

写这份交接时新增 / 修改了：[SeedArc_代码与体积精简审查报告_2026-12-18.md](docs/review_results/SeedArc_代码与体积精简审查报告_2026-12-18.md)、`STATUS.md`（更新顶部交接日期、新增 SLIM-001 交接与任务行）、`HANDOFF.md`（本文件同步至 `6fdc98c` + SLIM-001）；报告末尾追加了"十、核对与更正"，第 2、3.2 节的错误处加了更正标注。未修改任何产品代码；是否提交以用户指示为准。之后 SLIM-002（精简第 1 批）又改了产品代码、`gui/README.md`、`fuzz/` 与 `docs/development.md`，同样未提交，文件清单见 STATUS 的 SLIM-002 行。

## 8. 交接给谁

- 主 Agent：按用户指示先做 3.1"属实、可先做"三项并跑对应构建与验证（GUI 改动须实际启动 `dist/` 检查）；报告第 3、4 批大重构须用户先拍板；或推进 V1-001 剩余发布收尾项。
