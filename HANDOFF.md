# SeedArc 交接快照

更新：2026-12-22。**下一个任务是资源管理器右键集成（SHELL-001）**，用户 2026-12-22：“之后做右键集成，你先写一个交接文档”。新会话的 Agent 从这里开始读。

**第一步已完成（2026-12-22）**，结果与未验证项见 STATUS 的 SHELL-001 一行；第 3 节留作背景。**第二步也已完成（同日）**：`shell/` 的 `DropTarget` 方案在沙盒里实测成立，**第三步也已完成（同日）**：`installer/`，沙盒验收全过，还差用户在本机试装。打包：`./installer/build.ps1`（要 `SEEDARC_QT_ROOT` 和构建好的 `msvc-vs2026-gui-release`），产物在 `build/installer/`；验收：`./installer/sandbox-test.ps1 -Installer <安装包>`，约 2.5 分钟，不动本机。两个程序之间的接口：把选中项的绝对路径按 UTF-8、每行一个写进 `%TEMP%\SeedArc\<随机名>`，再启动 `seedarc_gui.exe --shell compress-quick|compress-dialog|extract-quick|extract-dialog --list <该文件>`；GUI 读完就删。由 `seedarc_shell.exe` 负责写和启动，两个 exe 必须在同一目录。

**当前进度的唯一入口是 [STATUS.md](STATUS.md)**，本文件只是快照：领任务、记结果、记阻塞都写进 STATUS 任务表。上一版快照（FMT 系列、精简审查的细节）：`git show 06292ce:HANDOFF.md`。

---

## 0. 五分钟上手

1. 读 [AGENTS.md](AGENTS.md)（权限分级、工程底线）、本文件第 2～4 节、[shell-integration-plan.md](docs/shell-integration-plan.md) 全文。
2. `git log --oneline -5` 应包含 `06292ce`（FMT-003 / 004）；看 `git status`。
3. 核对 `docs/users_idea/` 两份原稿的 SHA256 是否仍是 `368ad5b9…`、`550dd2ba…`（2026-12-22 核对过，未变）。变了先读新内容。
4. 在 STATUS 的 SHELL-001 一行填上负责人和写入范围，再动手。
5. 构建与测试（需环境变量 `SEEDARC_QT_ROOT`、`VCPKG_ROOT`）：

```powershell
cmake --preset msvc-vs2026-gui-release
cmake --build --preset msvc-vs2026-gui-release --parallel
ctest --test-dir build/msvc-vs2026-gui-release -C Release -R "^gui\."
```

全量 CTest 共 48 项，`-j 4` 约 2～4 分钟。

---

## 1. 项目现在在哪里

- v1.0.0 已发布（tag `v1.0.0`）。格式 v1 已冻结。用户路线：先把 v1 优化到好用，花哨功能（包括混合编码包、乱码修复）留给 v2。
- v1.0.0 之后新增、**尚未发布**：外来格式解压（zip / 7z / tar.* / gz / bz2 / xz / zst / RAR 5·7）与压缩（除 RAR），zip / 7z 加密，图种 / 自解压，旧编码文件名（FMT-001～004，[ADR-0023](docs/decisions/0023-foreign-archive-formats.md)、[ADR-0024](docs/decisions/0024-rar-extraction-unrarun.md)）。
- GUI 目前**没有**右键菜单、文件关联和安装包。`dist/`（不入库）还是 2026-12-20 的构建，缺 FMT-002～004；重做方法见 [gui/README.md](gui/README.md) 的部署一节。

---

## 2. 右键集成：用户已定的

出处：[gui-feature-plan.md](docs/gui-feature-plan.md) §5 第 4 问（2026-12-15）。不要重新问这些。

- Windows 10 经典菜单，不做 Windows 11 新菜单。
- 右键压缩两项：“直接压缩”（用 GUI 设置里的默认配置）和“压缩…”（弹小窗）。右键压缩包：解压到同名文件夹。
- 输出重名时自动改名为 `名字 (2)`、`名字 (3)`……，压缩和解压都一样。**永不覆盖。**
- 必须支持多选：选中多项，一次右键压成一个包。
- `.sarc` 关联到 GUI，双击在浏览页打开。
- Inno Setup 安装包，默认按用户安装，可选全局。

三步走，每步能单独验收、单独提交：

| 步 | 内容 | 权限 |
| --- | --- | --- |
| **一** | GUI 的 `--shell` / `--list` 参数、自动改名、直接压缩 / 解压的小窗、设置项、测试 | 项目内代码，可直接做 |
| 二 | `seedarc_shell.exe`：进程外 COM `DropTarget`，一次收齐多选 | 写代码可直接做；**登记注册表是 C 级** |
| 三 | `installer/seedarc.iss`：安装、关联、菜单、卸载 | 写脚本与编译可直接做；**在用户机器上安装 / 卸载是 C 级** |

---

## 3. 第一步怎么做

### 3.1 现有代码里能直接用的

| 需要 | 在哪里 | 说明 |
| --- | --- | --- |
| 命令行入口 | `gui/src/main.cpp` | 已有 `--open`、`--page`、`--theme`、`--palette`。加 `--shell` 分支，**放在构造 `MainWindow` 之前**：快捷模式不该建主窗口 |
| 执行压缩 / 解压 | `OperationRunner`（`gui/src/operation_runner.hpp`） | `startPack`、`startExtract`、`cancel`；结果走信号。外来格式另有 `foreignPackFinished`、`foreignExtractFinished` |
| 默认配置 | `SettingsStore::load()` | `AppSettings{compression, runtime, appearance}` |
| “压缩…”小窗的策略控件 | `CompressionStrategyWidget` | `PackPage` 在用 |
| 主题 | `applyTheme(app, 配色, 深浅)`（`theme.hpp`） | 现在由 `MainWindow` 调用，快捷模式要自己按设置调一次 |
| 建议名 | `PackQueueModel::suggestedArchiveName()`、`suggestExtractFolderName()` | **规则与用户要的不同**，见 3.2 |
| 密码重试 | `MainWindow::retryForeignWithPassword()` | 写在主窗口里，快捷解压要用得抽出来共用。密码只留内存、用完清零、不记日志 |
| 膨胀确认 | `MainWindow::onExpansionConfirmationRequired()` | 同上。**快捷模式不接这个信号，工作线程会一直等答复**；必须弹窗并回 `respondToExpansionPrompt` |
| 关窗时取消并等清理 | `MainWindow::closeEvent()` | 进度小窗要有同样的行为，不能直接杀进程留下暂存文件 |

建议新文件：`gui/src/shell_request.{hpp,cpp}`（参数文件解析、命名与改名，只用 Qt Core，放 `seedarc_gui_core`，好测）和 `gui/src/quick_window.{hpp,cpp}`（小窗，放 `seedarc_gui_widgets`）。

### 3.2 计划写成（12-15）之后变了、或计划没写到的

1. **外来格式是后来才有的。** 计划里解压动词只挂 `.sarc`。现在 zip / 7z / RAR / tar.* 都能解。`ExtractRequest::foreign` 必须由调用方给对，先用 `detect_foreign_archive()`（`foreign_archive.hpp`）判断；它可能扫描文件前 1 GiB，**不能在界面线程上跑**。
2. **命名规则。** 现有 `suggestExtractFolderName()` 给 `名字_extracted`、`名字_extracted_2`，用户要 `名字`、`名字 (2)`。右键用新规则，浏览页的旧规则先不动。
3. **双扩展名。** `completeBaseName()` 会把 `a.tar.gz` 变成 `a.tar`；同名文件夹应当是 `a`。
4. **单个文件压缩的名字。** 计划写 `<项名>.sarc`（`a.txt.sarc`），而打包页现在建议 `a.sarc`。按计划走，不会把 `a.txt` 和 `a.jpg` 压到同一个名字上。
5. **改名与竞争。** 先挑一个不存在的名字，再交给核心库；核心库仍拒绝覆盖。撞上 `output_conflict` 可以换下一个名字重试，但次数要有上限；不要把包内路径冲突误当成输出重名（错误码可能相同，先核对消息或来源）。
6. **参数文件是不可信输入。** 只接受 `%TEMP%\SeedArc\` 下的普通文件，设大小和条数上限，拒绝相对路径，读完删除。路径里可能有中文、空格、超长路径。
7. **盘符根目录**（选中 `D:\`）没有“旁边”，也没有项名：要么拒绝并说明，要么弹“压缩…”小窗选位置。

### 3.3 第一步的验收

- 命令行手动调用能走通：单文件、单文件夹、多选混合、中文与空格路径、重名自动改名、加密包问密码、取消后无残留、只读目录报错清楚。
- `gui.*` 测试覆盖：参数文件解析与拒绝、改名与命名规则（含 `.tar.gz`）、往返、取消无残留、膨胀确认能答复。往返后逐字节比对。
- MSVC 0 warning，全量 CTest 通过。第一步不碰核心库，WSL 不必跑；碰了就按第 5 节跑。
- 实际启动看一眼小窗，深浅两种主题都看。

手动试法（第一步做完后）：

```powershell
.\build\msvc-vs2026-gui-release\gui\Release\seedarc_gui.exe --shell compress-quick --list "$env:TEMP\SeedArc\test.txt"
```

---

## 4. 第二、三步要先知道的

- **`DropTarget` 方案已实测成立（2026-12-22，沙盒）**：选中 1、15、16、1 000 项都只调用一次 `Drop`，路径齐全。登记写法：`CLSID\{…}\LocalServer32` 指向 `seedarc_shell.exe`（CLSID 见 `shell/shell_verbs.hpp`），`*\shell\<动词>` 与 `Directory\shell\<动词>` 下写 `MUIVerb`、`MultiSelectModel=Player`、`NeverDefault`（空字符串）、`Position=Bottom` 和子键 `DropTarget` 的 `CLSID`，不需要 `command` 子键。
- **`NeverDefault` 与 `Position=Bottom` 都不能省**：几种类型混选（如 `.sarc` + `.zip`）时，资源管理器把菜单第一项当默认项，按回车就会执行，`NeverDefault` 拦不住（沙盒实测真的压出了包）。菜单项放底部后，6 种混选都不再触发。
- Inno Setup 预处理器：第一个 `#for` 之后用 `#define` / `#dim` 定义的名字，后面的 `#sub` 看不见，要全部定义在前面。
- 菜单项按动词键名的字母序排列，所以键名要带序号。
- 小窗能到前台（沙盒里 3 次都是，含冷启动）。COM 服务器在最后一个对象释放后退出，没有客户时最多留 30 秒。
- 在沙盒里自动试：`.wsb` 映射一个只读输入目录和一个输出目录，`LogonCommand` 跑 PowerShell 5.1 脚本（含中文要存成带 BOM 的 UTF-8）；选中用 `Shell.Application` 的 `SelectItem`，菜单用 `SendKeys` 发 Shift+F10 与助记键。每次发键前先把窗口设到前台，Ctrl+A 不可靠。
- **Windows 沙盒已由用户启用（2026-12-22）**。登记注册表只在沙盒里做，不要写本机的，除非用户另外同意。
- **Inno Setup 6 已装**（`C:\Program Files (x86)\Inno Setup 6\ISCC.exe`，不在 PATH）。
- **VC 运行库**：两个 exe 都动态链接 `MSVCP140.dll`、`MSVCP140_ATOMIC_WAIT.dll`、`VCRUNTIME140.dll`、`VCRUNTIME140_1.dll`，干净机器上可能没有，安装包必须解决。
- **许可文本**比计划列的多：还有 7-Zip（LGPL 等，`third_party/7zip/DOC/`）、unrarun、unicode-codepages（Unicode License V3）、KindProbe。以 `third_party/*/UPSTREAM.md` 为准逐项核对。
- 卸载只删自己写的键；`.sarc` 若已关联别的程序，不去动它。

### 需要用户定的（都不挡第一步）

| 问题 | 建议 |
| --- | --- |
| 右键解压要不要也出现在 zip / 7z / RAR / tar.* 上 | 要，但只加菜单项，不抢这些格式的双击关联（已照此实现，用户 2026-12-22 看过说明后让继续） |
| “直接压缩”是否允许在设置里改成写 zip / 7z | 默认 `.sarc`，设置里给一个格式选项（已实现，用户 2026-12-22 同意；另加了直接压缩专用的种子设置） |
| 包里只有一个顶层文件夹时，要不要省掉一层 | 先不省，行为简单可预期；以后再加 |
| 运行库：随安装包带，还是改静态链接 | 已定：随包带 6 个 DLL（放在程序目录，不需要管理员权限） |
| 签名 | 第三步再定，选项见计划第 6 节；不签名也能自用 |

---

## 5. 本机、WSL 与服务器

- **本机**：Windows 10，PowerShell 7 优先（用户偏好），MSVC VS 2026（构建目录 `build/msvc-vs2026-release` 等，预设见 `CMakePresets.json`）。CLion MCP 经常连不上，诊断只是辅助（记忆规则），连不上就记一句，不当阻塞。
- **WSL**：GCC 15.2、Clang、Ninja、vcpkg 在 `~/vcpkg`。**非交互 shell 里没有 `VCPKG_ROOT`**，要先 `export VCPKG_ROOT=~/vcpkg` 再 `cmake --preset gcc-linux-release` / `clang-linux-asan-ubsan`。主克隆 `~/SeedArc`（本地分支较旧，用 `git fetch` 后基于 `origin/main` 开分离 worktree）。`~/SeedArc` 的 `main` 还停在很早的 `01cce388`，不要在它上面构建。核对改动的做法：在 Windows 侧用临时 index 把工作树快照成临时 ref，WSL 里 `git fetch` 后在分离 worktree（如 `~/rar`）里构建，用完删掉 worktree、WSL 分支和 Windows 侧的临时 ref。WSL 有时起不来，报 `CreateVm/HCS/0x800705aa`；请用户手动打开一个 WSL 终端并开着，之后就能用（2026-12-20 两次都这样解决）。
- **服务器**：三台都空闲。用法看 `remote-servers`、`in-long-task`、`hk-long-task`、`rclone-transfer` 这几个 skill；正式计时只在印度；香港可以直接选用。每次上传 / 下载都要用户逐次同意，并计时、记进 `research/local/transfer-log.jsonl`；本地代理会让上传绕道美国，慢是正常的；大文件分块并行传。

---

## 6. 规矩速记（详见 AGENTS.md 与用户记忆）

- **只有用户说了才提交 / 推送**。提交前逐个 stage，grep 一遍本机路径（`C:\Users`、`/home/`、`/mnt/c`）、用户名、服务器地址、邮箱；提交信息写清实际验证了什么、没验证什么。
- 不做未授权的破坏性 git 操作（`reset --hard`、`clean -fdx`、强推）。
- **C 级要先确认**：改冻结格式、映射修订、破坏兼容、删用户数据、系统级安装 / 注册表。
- 本机测试数据（Music、Desktop、Downloads）只在本机用，路径不进提交；公司数据（tt、星闪）永不上传、不参与实验。
- 本机可以跑到几个小时；多小时的任务（包括全量 CTest）放服务器。
- smallest 档只看字节、不拿字节换速度；ARM / RISC-V 过滤器不要主动提。
- 研究工作按 [research/README.md](research/README.md) 归档；负结果照记；没运行就写"未运行"。
- 新的第三方源码放 `third_party/`，写 UPSTREAM.md（KindProbe 就是范例）。
- 省着用额度。

## 7. 以前踩过的坑

- PowerShell 把 here-string 管道给 `git commit -F -` 会出错；把提交信息写到临时文件再 `git commit -F <文件>`。
- 一个文件里混着两件事的改动时，可以把中间版本 `git hash-object -w` 写成 blob，再 `git update-index --cacheinfo` 只暂存那一部分。
- MSVC 字符串字面量有 64 KB 上限，所以 `rules.json` 是以字节数组编进去的（`core/CMakeLists.txt` 里用 `file(READ … HEX)` 生成）。
- `research/local/` 被 git 忽略，新 worktree 里没有它，要从主检出目录读。
- 换行符不统一：GUI 源码、`core/solid/input_source.*`、`core/include/seedarc/foreign_archive.hpp`、`STATUS.md`、`docs/gui-feature-plan.md`、`third_party/7zip/` 是 CRLF，`core/foreign/*`、`cli/*`、`tests/*.cpp`、多数 `docs/*.md` 是 LF。改之前先看文件本身，按原样保留；按 LF 写的替换在 CRLF 文件里会静默落空。
- `third_party/unicode-codepages/codepages.inc` 由同目录 `generate.py` 从 `source/` 生成，改了生成器要重新生成，CTest `unicode.codepages_current` 会核对。`PowerShell` 里对 here-string 做 `Substring(0, Length-1)` 会切掉最后一个真字符（here-string 没有结尾换行），本会话因此两次弄丢 `;` / `)`。PowerShell 还把中文弯引号 “ ” 当成普通双引号：双引号字符串里写 “…” 会把字符串截断，`382304e` 的 ADR 与 HANDOFF 因此残缺过（已修）。含弯引号的文字改用 Edit 工具或单引号 here-string。
- `third_party/7zip/` 里改文件要同时：在 `patches/` 放补丁（`git diff --no-index` 生成，打在上游原文件上要得到同样的字节）、把文件加进 `vendor.py` 的 `PATCHED`、在 UPSTREAM.md 记上游与打补丁后的 SHA256，再跑 `vendor.py <源码目录> --check`。
- Qt 的无障碍接口不支持经 UI 自动化改下拉框的选择；后台进程发的按键会被 Windows 的前台锁挡住。GUI 下拉框的行为用 `gui.widgets` 的离屏测试覆盖。
- MSYS2 的 `g++` 在本机链接失败过（2026-12-21，原因未查）；临时测量程序放 WSL 里编。
- 同时跑几套 WSL 构建时，ASan 的 `codec.boundary` 可能撞上 60 秒上限；单独重跑约 10 秒。ASan 的 `solid.archive` 自己就要 10 分钟以上，不是卡死。

## 8. 其他待办（右键集成之外，做之前问用户）

- **发布 v1.1.0**：把第 1 节那些未发布的功能发出去。建议等右键与安装包做完一起发；用户也可以选择先发。
- 人工试用：把图种拖进 GUI、终端密码提示、“文件名编码”下拉框。都没人手动试过。
- 单个韩文词的文件名会被猜成 GBK（需手选 euc-kr）；少见，未排期。
- 7-Zip 补丁 3、4、5：用户 2026-12-21 决定**先不报上游**，不要自行发帖。
- [精简审查](docs/review_results/SeedArc_代码与体积精简审查报告_2026-12-18.md)第 3、4 批大重构须用户先拍板。`rules.json` 预编译已否决，不要再提；zstd 旧格式暂缓。
- M4 / M5 / M6 与遗留清理（旧留出集、WSL 旧目录、远端旧分支 `gui-ui1` / `gui-ui1b`）见 STATUS；清理须用户同意。
