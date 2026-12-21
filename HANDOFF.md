# SeedArc 交接快照

更新：2026-12-21，FMT-001（常规压缩格式）第 ②～⑤ 阶段全部完成：解压 zip / 7z / tar / gz / bz2 / xz / zst / RAR 5·7，GUI 浏览与整包解压，压缩成 zip / 7z / tar.* / gz 等（不写 RAR）；之后补上旧编码 zip 文件名（GBK / Big5 / Shift-JIS / EUC-KR，自动猜测、可手选）和外来格式解压 / 压缩的进度报告（`382304e`）；再补上解码内存上限、CLI 密码输入和压缩流的列表进度（`97582b7`）。之后又补上网络标记、可执行位、目录时间、总解码内存与压缩加密（FMT-002，`afa99ce`），图种 / 自解压（FMT-003），tar 旧编码名字与 cp437（FMT-004）。`main` = `origin/main`，工作树干净。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS 任务表。上一版快照：`git show 6fdc98c:HANDOFF.md`（2026-12-18，SLIM-001 审查时）。

---

## 0. 五分钟上手

1. 读 [AGENTS.md](AGENTS.md)（权限分级 A / B / C、工程底线、研究归档）和本文件。
2. `git status`、`git log --oneline -5`，确认在 `main`、包含 `97582b7`（外来格式缺口）。
3. 看 `docs/users_idea/` 两份原稿哈希是否还是 `368ad5b9…`、`550dd2ba…`（PowerShell：`Get-FileHash docs/users_idea/* -Algorithm SHA256`）。变了就先读新内容、评估影响，写进 STATUS。
4. 从第 3 节的待办里挑任务，在 STATUS 任务表登记（任务 ID、负责人、写入范围、状态）后再动手。
5. 构建：本机 MSVC 用 `cmake --preset msvc-vs2026-gui-release`（需 `SEEDARC_QT_ROOT`、`VCPKG_ROOT`，见 docs/development.md）、`cmake --build --preset msvc-vs2026-gui-release --parallel`，测试 `ctest --test-dir build/msvc-vs2026-gui-release -C Release`（2026-12-20 全量 46 项约 3.3 分钟，`solid.many_files` 最慢）。WSL 见第 4 节。

---

## 1. 项目现在在哪里

- 格式 v1 已冻结（ADR-0017），映射修订 4 / 5 / 6（修订 5 = 逐文件 x86 BCJ，ADR-0019；修订 6 = KindProbe 已压缩文件存储组 `/store`，ADR-0022）。五档 `smallest / smaller / medium / faster / fastest` 的配方在 [core/solid/tiers.cpp](core/solid/tiers.cpp)。
- CLI `seedarc`：compress / append / consolidate / splice / split / remove / describe / list / verify / extract（`seedarc --help` 有完整用法）。GUI（Qt，仅 Windows）已覆盖浏览、打包、追加、整理、拼包、拆包、删文件、设置与 `gui.widgets` 控件自动测试（GUI-001～005、V1-001）。
- **v1.0.0 已发布**（`9efca8b`，tag `v1.0.0` 已推送）。
- **其他程序的归档（FMT-001，[ADR-0023](docs/decisions/0023-foreign-archive-formats.md)、[ADR-0024](docs/decisions/0024-rar-extraction-unrarun.md)）**：7-Zip 26.06 源码子集在 `third_party/7zip/`（7 个本地补丁），用户自己的 RAR 解码器 unrarun 在 `third_party/unrarun/`；适配层 `core/foreign/`，公共接口 `seedarc/foreign_archive.hpp`。CLI `list` / `extract` 按内容自动识别；`compress --format`（或按输出名）写 zip / 7z / tar / tar.gz / tar.bz2 / tar.xz / tar.zst / gz / bz2 / xz / zst，档位决定级别（7-Zip 9/7/5/3/1，zstd 19/15/9/6/3）。GUI 浏览页能打开并整包解压，打包页有“格式”下拉框。zip 里没标 Unicode 的名字按 unicode.org 的代码页表（`third_party/unicode-codepages/`）解码，整包猜一种编码，CLI `--name-encoding` / 浏览页“文件名编码”下拉框可改；外来格式解压、压缩和压缩流的列表都报告进度（GUI 底栏进度条）。解码器按包里声明的字典分配内存，单次超过 `max_dictionary_bytes`（默认 1 GiB）就拒绝（7-Zip 补丁 0007）。加密包的密码：CLI 在终端提示（关闭回显），脚本用 `--password-stdin`。**RAR 永远只解压**，7-Zip 的 `Rar*` 源码永远不收。
- **没有真实用户、没有真实归档**（记忆 alpha-no-users）：被取代的格式和实验可以早删，但冻结格式的兼容承诺照常遵守。

## 2. 自 `6fdc98c` 以来已合入 `main` 的工作

| 提交 | 内容 |
| --- | --- |
| `918dcd6` / `b33917a` / `193070c` / `a214358` | SLIM-001～007：精简 Qt 部署、去掉 `<format>`、Linux GCC Release 开 LTO、补测试（KindProbe 探测后被改动的输入要被拒绝） |
| `1780838` | GUI 文字改为不做 hinting 的绘制（中文字形） |
| `9efca8b` | v1.0.0 发布（tag `v1.0.0`） |
| `edab67a` | FMT-001 第 ②：经 7-Zip 子集解压 zip / 7z / tar / gz / bz2 / xz / zst |
| `8b3490f` | FMT-001 第 ⑤：经 unrarun 解压 RAR 5 / RAR 7 |
| `443d15d` | FMT-001 第 ③：GUI 浏览与整包解压外来归档，按需问密码 |
| `382304e` | FMT-001：旧编码 zip 文件名（GBK / Big5 / Shift-JIS / EUC-KR，补丁 0006、`third_party/unicode-codepages/`）与外来格式解压 / 压缩进度 |
| `b424e5b` | FMT-001 第 ④：压缩成 zip / 7z / tar.* / gz 等（核心、CLI `--format`、GUI 格式下拉框、tar 补丁 0005） |
| `97582b7` | FMT-001 缺口：解码内存上限（补丁 0007、`core/foreign/decoder_alloc.*`）、CLI 密码（终端无回显提示、`--password-stdin`）、压缩流的列表进度；修好 `382304e` 里被截断的文档 |

### 更早（`0016c81` 到 `6fdc98c`）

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
- 其余可小步做的：原列的 `TreeFiles::append` 双重 CRC 与 `activeRemove*` 未清空，2026-12-21 核对时发现早在 `918dcd6`（SLIM-001/002）里就已修好，此条作废。

### 3.2 FMT-001 的后续（都未排期，做之前问用户）

- 7-Zip 补丁 3、4、5 报上游（#2748）的事：补丁 6、7、8 是本项目专用的，不适合报上游。3、4 是未对齐访问的未定义行为（与已报的补丁 2 同类），5 是写 pax tar 时的互通改进；已向用户解释；用户 2026-12-21 决定“先不报”，不要自行发帖。
- 为什么有缺口（2026-12-20 向用户解释过）：我们只搬了 7-Zip 的格式处理器和编解码器，写盘、属性、时间、问密码、找签名这层“外壳”是自己重写的，因为 7-Zip 的外壳达不到我们的安全规则：它会询问覆盖，我们一律不覆盖；它不拒绝只差大小写的重名；它按本机代码页解名字，各平台结果不同。剩下的缺口分三类：
  - **7-Zip 外壳会做、原先没补**：解压时的可执行位与目录时间、`Zone.Identifier` 传递、压缩加密。**FMT-002（2026-12-20）已补上**，另加多线程解码的总内存上限；见 ADR-0023 文末 FMT-002 一节。仍不恢复：组 / 其他人的权限位、只读等 Windows 属性、RAR 的可执行位（unrarun 不给 host OS）。
  - **带前缀的包（图种、自解压）**：原先故意只认偏移 0；用户 2026-12-21 是图种用户，要求支持。**FMT-003 已做**：zip 从末尾的结束记录倒推起点（前缀多大都行），7z / RAR 在前 1 GiB 里找签名并校验头部 CRC，SeedArc 归档不搜；见 ADR-0023 文末 FMT-003 一节。仍不支持：偏移相对文件开头的 zip（`zip -A`）、前缀后的 tar 与单流压缩、带前缀 RAR 的其余分卷。
  - **tar 的旧编码名字与 cp437**：用户 2026-12-21 同意，**FMT-004 已做**；见 ADR-0023 文末 FMT-004 一节。7z 不需要（名字总是 UTF-16）；cp850 / windows-1252 没有加。混合编码的包与乱码修复留到 v2（用户 2026-12-21 决定），v1 不做。
- 终端密码提示（`cli/password.cpp`）没有自动化测试，用户尚未亲手试；`dist/` 已是 `97582b7` 的构建，可用 `tests/foreign/fixtures/enc-aes.zip`（密码 `pw`）试。
- 压缩的级别映射是本阶段提出的，用户可改（不进归档，随时能调）。
- 外来格式压缩没有 fuzz 目标（输入是本机文件，不是不可信数据）；第 ④ 阶段没做远端长测。

### 3.3 v1 剩余收尾项与未排期事项

1. **v1.0.0（REL-100，2026-12-19）**：已发布，tag `v1.0.0` 已推送；[发布说明](docs/release-notes/v1.0.0.md)。
2. **DEV-074 / DEV-075 / V1-001 远端补测**：若后续修改代码，按需在 WSL / 服务器补跑全量与长时间 fuzz。
3. **安装包与右键集成**：按 [shell-integration-plan](docs/shell-integration-plan.md)；改系统注册表属 C 级，先确认；签名方案待用户选。
4. **M4 / M5 与发布门槛**：M4 正式验收记录、M5 预算搜索（待评估是否结合 KindProbe 对纯可压流做轻量选种）及 M6 发布门槛。
5. **遗留杂项**：WSL fuzz 最小化语料 `~/fuzz-review-followup/min-*` 是否并入 `fuzz/corpus/`；`in-long-task`、`remote-servers` skill 更新香港服务器说明；第 2 节历史数据（`research/local/` 留出集 r1–r3、旧产物、WSL 旧目录等）与远端旧分支 `gui-ui1`/`gui-ui1b` 清理等用户决定；服务器 `apt-daily-upgrade.timer` 若仍停着提醒用户重启。

---

## 4. 本机、WSL 与服务器

- **本机**：Windows 10，PowerShell 7 优先（用户偏好），MSVC VS 2026（构建目录 `build/msvc-vs2026-release` 等，预设见 `CMakePresets.json`）。CLion MCP 经常连不上，诊断只是辅助（记忆规则），连不上就记一句，不当阻塞。
- **WSL**：GCC 15.2、Clang、Ninja、vcpkg 在 `~/vcpkg`。**非交互 shell 里没有 `VCPKG_ROOT`**，要先 `export VCPKG_ROOT=~/vcpkg` 再 `cmake --preset gcc-linux-release` / `clang-linux-asan-ubsan`。主克隆 `~/SeedArc`（本地分支较旧，用 `git fetch` 后基于 `origin/main` 开分离 worktree）。`~/SeedArc` 的 `main` 还停在很早的 `01cce388`，不要在它上面构建。核对改动的做法：在 Windows 侧用临时 index 把工作树快照成临时 ref，WSL 里 `git fetch` 后在分离 worktree（如 `~/rar`）里构建，用完删掉 worktree、WSL 分支和 Windows 侧的临时 ref。WSL 有时起不来，报 `CreateVm/HCS/0x800705aa`；请用户手动打开一个 WSL 终端并开着，之后就能用（2026-12-20 两次都这样解决）。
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
- 换行符不统一：GUI 源码、`core/solid/input_source.*`、`core/include/seedarc/foreign_archive.hpp`、`STATUS.md`、`docs/gui-feature-plan.md`、`third_party/7zip/` 是 CRLF，`core/foreign/*`、`cli/*`、`tests/*.cpp`、多数 `docs/*.md` 是 LF。改之前先看文件本身，按原样保留；按 LF 写的替换在 CRLF 文件里会静默落空。
- `third_party/unicode-codepages/codepages.inc` 由同目录 `generate.py` 从 `source/` 生成，改了生成器要重新生成，CTest `unicode.codepages_current` 会核对。`PowerShell` 里对 here-string 做 `Substring(0, Length-1)` 会切掉最后一个真字符（here-string 没有结尾换行），本会话因此两次弄丢 `;` / `)`。PowerShell 还把中文弯引号 “ ” 当成普通双引号：双引号字符串里写 “…” 会把字符串截断，`382304e` 的 ADR 与 HANDOFF 因此残缺过（已修）。含弯引号的文字改用 Edit 工具或单引号 here-string。
- `third_party/7zip/` 里改文件要同时：在 `patches/` 放补丁（`git diff --no-index` 生成，打在上游原文件上要得到同样的字节）、把文件加进 `vendor.py` 的 `PATCHED`、在 UPSTREAM.md 记上游与打补丁后的 SHA256，再跑 `vendor.py <源码目录> --check`。
- Qt 的无障碍接口不支持经 UI 自动化改下拉框的选择；后台进程发的按键会被 Windows 的前台锁挡住。GUI 下拉框的行为用 `gui.widgets` 的离屏测试覆盖。

## 7. 未提交的改动

无。最近两批 FMT-003、FMT-004 已一起提交并推送（用户 2026-12-21 “提交并推送吧”）。

FMT-004（2026-12-21）：`core/foreign/{foreign_archive,name_encoding,run}.*`、`foreign_archive.hpp`、`third_party/7zip/`（`TarHandler.cpp`、补丁 0008、`vendor.py`、UPSTREAM.md）、`cli/main.cpp`、`gui/src/browse_page.cpp`、`tests/{foreign_archive_tests.cpp,check_cli.cmake}`、ADR-0023、STATUS、本文件。与下面的 FMT-003 改到同一批文件，所以一起提交。

FMT-003（2026-12-21）：`core/foreign/embedded.*`（新）、`core/foreign/{foreign_archive,rar,sevenzip,run}.*`、`core/include/seedarc/foreign_archive.hpp`、`core/CMakeLists.txt`、`cli/main.cpp`、`gui/src/{browse_page,operation_runner}.cpp`、`tests/{foreign_archive_tests,safe_output_tests}.cpp`、ADR-0023、ADR-0024、STATUS、本文件。验证见 STATUS 的 FMT-003 行。

上一批：FMT-002 已提交并推送（用户 2026-12-21 "Commit and push"），涉及：安全输出层（`core/filesystem/safe_output*`、`safe_output.hpp`）、`core/foreign/*`、`foreign_archive.hpp`、`cli/{args,main}.*`、`gui/src/{pack_page,operation_runner}.*`、`tests/{foreign_archive_tests,safe_output_tests}.cpp`、`tests/check_cli.cmake`、`gui/tests/gui_controller_tests.cpp`、ADR-0023、STATUS、本文件。验证结果见 STATUS 的 FMT-002 行。

此前：外来格式缺口（用户 2026-12-20 “先补外来格式缺口”）已提交并推送（用户同日“提交并推送吧”）：解码内存上限（补丁 0007、`core/foreign/decoder_alloc.*`、fixture `bigdict.xz`）、CLI 密码（`cli/password.*`、`--password-stdin`）、压缩流的列表进度，以及修好 `382304e` 里残缺的 ADR / HANDOFF 文字。Windows 46/46、WSL GCC / ASan+UBSan 44/44、TSan foreign 连跑 10 次都通过，0 warning、0 报告。细节见 ADR-0023“解码内存上限、CLI 密码与列表进度”。

## 8. 交接给谁

- 主 Agent：FMT-001 已做完，缺口第一批（内存上限、CLI 密码、列表进度）与第二批 FMT-002（标记、可执行位、目录时间、总内存、压缩加密）也已补上并推送；FMT-003（图种 / 自解压）与 FMT-004（tar 旧编码名字、cp437）已提交并推送；补丁 3、4、5 用户决定先不报上游。之后的候选：3.3 的安装包与右键集成（C 级，先确认）、3.1 报告第 3、4 批大重构（须用户先拍板）。
