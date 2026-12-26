# SeedArc 交接快照

更新于 2026-12-27。**最新已发布版本为 v1.1.3**（标签 `v1.1.3`），v1 审查基线为 `8718d4e`。12 月 26 日全项目审查（REV-1226）的 19 条全部属实，**18 条已修并验收，B6 按用户决定保持现状、改了 ADR**。结果见[第 8 节](#8-rev-1226-整改结果)，背景见[完整报告](docs/review_results/SeedArc_全项目审查_2026-12-26.md)。

12 月 24 日已完成界面重做（GUI-006）的三个阶段、双轴选档（AXIS-001）和进度详细信息（PROG-001），并发布 v1.1.0。基线 `a37d47a` 的 [REV-V1-1224 审查](docs/review_results/SeedArc_v1全面审查报告_2026-12-24.md)有部分发现经复核调整。五处确认问题随 v1.1.1 修复，另六条 Medium 随 v1.1.2 修复，逐条结论见 [STATUS.md](STATUS.md) 的 REV-V1-1224 行和[核实记录](docs/review_results/SeedArc_v1审查核实_2026-12-24.md)。

**两条线（用户 2026-12-23）**：v1 的双轴选档、服务器上的测试和 1.1.0 发布归原来的会话，看本文件；**v2 归新会话，看 [HANDOFF-v2.md](HANDOFF-v2.md)**，分工也写在那里。

**当前进度的唯一入口是 [STATUS.md](STATUS.md)**，本文件只是快照：领任务、记结果、记阻塞都写进 STATUS 任务表。上一版快照（右键集成 SHELL-001 的细节）：`git show 3abd32b:HANDOFF.md`。

---

## 0. 五分钟上手

1. 读 [AGENTS.md](AGENTS.md)、[STATUS.md](STATUS.md) 和[第 8 节的整改结果](#8-rev-1226-整改结果)。接手界面任务时再读[界面重做计划](docs/gui-redesign-plan.md)第 1、2、6 节和第 7 节的“第三阶段”，界面原型见 [HTML 原型](docs/ui-prototypes/index.html)的“合一”。
2. 用 `git log -5 --oneline` 和 `git status --short --branch` 确认当前检出和工作区。`8718d4e` 是本轮审查基线，后续修改以实际 Git 状态为准。
3. 核对 `docs/users_idea/` 两份原稿的 SHA256 是否仍是 `368ad5b9…`、`550dd2ba…`（2026-12-26 复核，与 STATUS 的已读快照一致）。变了先读新内容。
4. 构建与测试使用已有的 `build/msvc-vs2026-gui-release`。新检出先设置下列环境变量，再运行 `cmake --preset msvc-vs2026-gui-release` 配置。

```powershell
$env:SEEDARC_QT_ROOT = 'C:\Qt\6.12.0\msvc2022_64'
$env:VCPKG_ROOT = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\vcpkg'
$env:PATH = "$env:SEEDARC_QT_ROOT\bin;$env:PATH"
cmake --build build/msvc-vs2026-gui-release --config Release --parallel 4
```

GUI Release 构建现在注册 54 项测试。使用普通 Windows 用户权限从同一个 CTest 进程运行全套，避免不同批次同时写入 GUI 日志。

```powershell
ctest --test-dir build/msvc-vs2026-gui-release -C Release --parallel 2 --output-on-failure --no-tests=error
```

看实际画面：给测试程序 `seedarc_gui_app_window_tests` 设 `SEEDARC_GUI_SHOTS=<文件夹>` 和 `QT_QPA_PLATFORM=windows`，每个值得看的状态会存成图片。直接运行 exe 需要把 Qt 的 `bin` 加进 PATH。

---

## 1. 项目现在在哪里

- **v1.1.3 已发布**（2026-12-27），格式 v1 已冻结。2026-12-23 起 v2 由另一会话并行推进，见 [v2 交接](HANDOFF-v2.md)。
- **v1.1.0 里的新东西**：外来格式的解压与压缩（FMT-001～004）、右键菜单和安装包（SHELL-001）、界面重做的第一和第二阶段（GUI-006）。
- **只有新界面**：旧界面 3.5 已删，最后一版在 `7695657`；它有而新界面没有的列在计划 3.5：第 4 点（压缩窗口里陆续添加文件）已补，其余等用户说要不要补。v2 的想法是插件式界面，同时维护简约版和详细版（[用户思想](docs/user-vision.md)第 12 节），归 v2 会话。能做的：浏览（列表、缩略图、空间图）、看以前每次添加后的样子、搜索、预览、双击打开、拖出、解压、压缩、直接添加和删除（旧包进回收站，可撤销）、设置、过渡动画、在原窗口里打开里层压缩包。
- **本地最新发布包**为 `build/installer/SeedArc-1.1.3-x64-setup.exe`，12,686,374 字节，SHA256 前缀为 `5ebbfa5d…`，见[发布说明](docs/release-notes/v1.1.3.md)。同目录保留旧版安装包供升级测试。Windows Sandbox 启动故障见第 6 节。
- 核心自 `4507ce5` 起改过四处：LZMA2 的帧解到一半可以取消（3.2）；`solid::pick` 按路径查表（3.3）；unrarun 换到 `b24a802` 并启用 RAR 1.5–4.x（ADR-0024）；块内进度和正在处理的文件（PROG-001）。四处都在 Linux 上测过。Linux 上次检查是 PROG-001 的工作树（GCC Release、Clang ASan+UBSan、TSan，各 44/44）。CLI 只改了帮助文字。

---

## 2. 用户最近定的

- **手测不当关卡**：用户说短时间手测只看得出大毛病，要等功能差不多齐了，长期使用才能积累改进方向。所以先做完第三阶段，不要停下来等手测结果。
- 过渡动画和里层压缩包是用户 2026-12-23 临时提的，都已做完并推送。
- 里层压缩包只能看和解压。要能修改得连外层一起重写，另外商量。
- **E5 已定（2026-12-23）**：重新压缩做完后替换原包，旧包进回收站，可以撤销；规则见 [ADR-0025 第 7 节](docs/decisions/0025-change-open-archive.md)，3.4 已实现。
- **双轴选档（AXIS-001，界面已改好，2026-12-24）**：三个窗口都用 `level_field`，点表和体积公式在 `compression_axis`，抽样试压在 `size_estimator`。轴上的点就是现有配方，设置里存点的名字（如 `lzma2-5`），旧版本读到不认识的名字会当成均衡；核心的五档和 CLI 没有动。测量和本机核对见[实验记录](research/experiments/20261223-tier-axis-main-001/record.md)。两台服务器上的工作目录还没清理。
- **顺手的小修已做**：`core/foreign/foreign_archive.cpp` 放 64 位标志的缓冲区改够长，报错文字不再被截短。
- **E6 已完成（2026-12-24）**：用户“提交并发布”，v1.1.0 已打标签，安装包传到 [GitHub 发布页](https://github.com/vusiif/SeedArc/releases/tag/v1.1.0)（SHA256 `715a9ee7…`，沙盒 42 项全过），见[发布说明](docs/release-notes/v1.1.0.md)。发布前按用户“先做再发布”加了进度的“详细信息”（STATUS 的 PROG-001，[计划](docs/gui-redesign-plan.md) 3.6）。以后改代码要用新版本号，不要替换这一份安装包。

---

## 3. 新界面的代码，动手前要知道的

| 文件（`gui/src/`） | 管什么 |
| --- | --- |
| `app_window` | 主窗口：首页与压缩包切换、打开、压缩、解压。同一个类的其余部分：`_change`（拖入、修改当前包）、`_inner`（里层压缩包）、`_items`（单个文件、拖出）、`_problems`（报错、密码） |
| `archive_view`、`file_table.hpp` | 打开后的一页：按钮、路径、看法切换（`showBody()`）、列表、预览栏、底栏；列表的行、表头和鼠标处理在后者 |
| `space_map`、`space_map_layout` | 空间图控件；后者是不碰界面的排布函数。与列表共用排序代理和选中模型，选中时必须选整行 |
| `tile_view`、`thumbnail_loader` | 缩略图的格子，和在后台按帧成批取图的一方；后者用 `item_fetcher` 的临时目录，所以要先于它析构。换包时调 `forgetArchive()` |
| `history_strip` | 历史横条。看旧样子时 `ArchiveView::isPast()` 为真，完整的列表留在 `latest_`；修改类操作用 `AppWindow::canChange()` 判断，解压和拖出的路径要经过 `pathsToExtract()` |
| `operation_runner` | 一次一件的主操作，在后台线程；结果走信号 |
| `item_fetcher`、`take_out` | 取单个文件到临时目录，给预览、打开、里层包用；与主操作各走各的 |
| `archive_change` | 直接修改原包、进回收站、撤销（[ADR-0025](docs/decisions/0025-change-open-archive.md)） |
| `drag_out` | 拖出，松手后才解压 |
| `compress_dialog`、`settings_dialog`、`form_fields` | 压缩、设置窗口和共用控件，新窗口照它们的样式做 |
| `tool_window`、`merge_window`、`split_window` | 合并、拆分两个窗口，前者是共用部分 |
| `recompress_dialog` | 重新压缩的对话框；执行在 `archive_change` 的 `recompressArchive` |
| `step_cells` | “第几次添加”的格子，历史和拆分共用 |
| `task_banner`、`motion` | 底部横幅；淡入淡出 `crossfade`、窗口变高 `animateHeight` |
| `quick_window` | 右键菜单的进度小窗口 |

- **临时文件**在 `%TEMP%\SeedArc\open-<16 位十六进制>`，每个窗口一个目录，用锁文件认主人。交给别的程序打开过的文件，关窗口时不删，下次启动再清。
- **里层压缩包**：`outer_` 记着外面几层的列表、密码和位置；`isChangeable()` 为假时（外来包或里层）不许修改。加新的修改类操作要用它判断。
- **密码**只留在内存，用完清零，不写日志。
- **`openedArchive()`** 对里层包返回的是临时文件，不要拿去记“最近打开”，也不要当解压位置；位置用 `placeBeside()`。
- **动画**：内容先换好，旧画面盖在上面淡出，每段不超过 0.2 秒；逐字刷新的地方不加。
- 测试不能碰用户真实的设置。直接运行真的 exe 时不要压缩东西，会记进用户的“最近打开”。

**已知没验证的**：100% 和 200% 缩放；深色下的动画中途画面；几 GB 的里层包、从里层往外拖、带“来自网络”标记的外层包、分卷 RAR；拖到聊天软件和浏览器；网络盘和 U 盘；从 1.0.0 直接升级安装；WebP 和 TIFF 没有插件，显示“不能预览”。

---

## 4. 本机、WSL 与服务器

- **本机**：Windows 10，PowerShell 7 优先（用户偏好），MSVC VS 2026（构建目录 `build/msvc-vs2026-release` 等，预设见 `CMakePresets.json`）。CLion MCP 经常连不上，诊断只是辅助（记忆规则），连不上就记一句，不当阻塞。
- **WSL**：GCC 15.2、Clang、Ninja、vcpkg 在 `~/vcpkg`。**非交互 shell 里没有 `VCPKG_ROOT`**，要先 `export VCPKG_ROOT=~/vcpkg` 再 `cmake --preset gcc-linux-release` / `clang-linux-asan-ubsan`。主克隆 `~/SeedArc`（本地分支较旧，用 `git fetch` 后基于 `origin/main` 开分离 worktree）。`~/SeedArc` 的 `main` 还停在很早的 `01cce388`，不要在它上面构建。核对改动的做法：在 Windows 侧用临时 index 把工作树快照成临时 ref，WSL 里 `git fetch` 后在分离 worktree（如 `~/rar`）里构建，用完删掉 worktree、WSL 分支和 Windows 侧的临时 ref。WSL 有时起不来，报 `CreateVm/HCS/0x800705aa`；请用户手动打开一个 WSL 终端并开着，之后就能用（2026-12-20 两次都这样解决）。
- **服务器**：AXIS-001 已测完，三台都没有本项目的任务在跑；用前先看一眼。用法看 `remote-servers`、`in-long-task`、`hk-long-task`、`rclone-transfer` 这几个 skill；正式计时只在印度；香港可以直接选用。每次上传 / 下载都要用户逐次同意，并计时、记进 `research/local/transfer-log.jsonl`；本地代理会让上传绕道美国，慢是正常的；大文件分块并行传。

---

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

## 6. 以前踩过的坑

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
- **改文字用 Python 脚本或编辑工具**，每处替换先断言只匹配一次，再按文件原来的换行符写回。
- 界面测试里，无屏幕模式关掉密码框后没有活动窗口，快捷键收不到；发键前先 `activateWindow()` 并等它激活。
- 界面测试默认关动画（`SEEDARC_GUI_NO_ANIMATIONS=1`）；想开着动画跑，把它设成 `0`。两个用真实窗口的测试程序不要同时跑，会抢焦点。
- 沙盒一次只能开一个。脚本只关自己启动的那个，不要改回“全部关掉”，用户可能自己开着一个。
- Windows Sandbox 曾报 `0x800705AA`。2026-12-23 用户同意关闭 WSL 后，几次重试才启动。如果再遇到，先核对 WSL 是否有用户任务，再确认能否关闭。

## 7. 其他待办（第三阶段之外，做之前问用户）

- v1.1.0 于 2026-12-24 发布（E6），其 42 项沙盒测试包含从 1.0.0 升级。同日发布 v1.1.1 和 **v1.1.2**（安装包 SHA256 `f2b2dfcc…`），12 月 27 日发布 **v1.1.3**（`5ebbfa5d…`，用户“提交并发布”）。下一次发布使用新版本号，并保留原安装包供升级对照。
- **打包工具换成 Inno Setup 7**（2026-12-26，用户“换成 7”）：`installer/build.ps1` 默认用 `C:\Program Files\Inno Setup 7`（试的是 7.1.1），`seedarc.iss` 没改，仍打 32 位安装程序（64 位的大约 0.75 MB，用处不大）。同一份 1.1.2 程序打的测试包在沙盒里 42 项全过，从 1.1.0、1.1.1（都是 6 打的）升级正常。已发布的 1.1.2 仍是 6.7.2 打的，下个版本起用 7。在同版本上做升级测试时 `upgrade` 一项必然报 FAIL，因为它要求版本号不同。
- **安装向导的外观**（2026-12-26，用户“优化一下安装页面”）：跟随 Windows 的浅色 / 深色；加了欢迎页、声明页和配图，字体用微软雅黑。声明写在 `installer/notice.txt`（`# ` 开头是小标题，`build.ps1` 转成 RTF），配图由 `installer/images/make_images.py` 按程序图标画出。声明页只告知、不要求同意，因为 GPL 不要求使用者同意。沙盒里 42 项全过，浅色、深色逐页截图看过；测的是 150% 左右的一种缩放，其他缩放和 Windows 11 没看过。随下个版本发布。
- **v1 全面审查（REV-V1-1224）**：[报告](docs/review_results/SeedArc_v1全面审查报告_2026-12-24.md)是只读审查，主要各条已核实，结论在 STATUS 那一行。属实的五处已修，随 v1.1.1 发布（[发布说明](docs/release-notes/v1.1.1.md)，安装包 SHA256 `b72a66d0…`）。再改代码要用新版本号。没做的：密码擦除加固、模糊测试补强、替换同名文件时的空间估算偏少、Medium 里影响小的 21 条（值得修的 6 条已随 v1.1.2 发布，[逐条结论](docs/review_results/SeedArc_v1审查核实_2026-12-24.md)）、没核实的 Low。
- 单个韩文词的文件名会被猜成 GBK（需手选 euc-kr）；少见，未排期。
- 7-Zip 补丁 3、4、5：用户 2026-12-21 决定**先不报上游**，不要自行发帖。
- [精简审查](docs/review_results/SeedArc_代码与体积精简审查报告_2026-12-18.md)第 3、4 批大重构须用户先拍板。`rules.json` 预编译已否决，不要再提；zstd 旧格式暂缓。
- M4 / M5 / M6 与遗留清理（旧留出集、WSL 旧目录、远端旧分支 `gui-ui1` / `gui-ui1b`）见 STATUS；清理须用户同意。

## 8. REV-1226 整改结果

**现状（2026-12-26）**：[审查报告](docs/review_results/SeedArc_全项目审查_2026-12-26.md)的 19 条里，A1–A12 和 B1–B5、B7 已修；B6 不改代码，改了文档。Codex 做了 A1、A4、A8 和 A2 的大半，额度用完后由 v1 会话审查、补完并验收。每条原来的位置、复现和要求见 `git show 70e0a1d:HANDOFF.md` 第 8 节。

### 8.1 改了什么

| 编号 | 改法 | 测试 |
| --- | --- | --- |
| A1 Linux 压错文件、`./` 输出被拒 | 输入按系统的规则解析 `..`，本身是链接的输入仍拒绝；输出接受 `.` 分量，`..` 和链接仍拒绝 | `cli.posix_input_path`、`cli.posix_output_path` |
| A2 确认之后包变了 | 确认绑定包的文件标识和展示过的清单，变了重新问；撤销只认本次换上去的文件 | `gui.archive_change` |
| A3 安装器删掉用户的 PATH 项 | `Software\SeedArc` 的 `PathEntry` 记下安装器自己加的那一项，只删它。1.1.2 及更早没有记录：当时勾了“加入 PATH”就算安装器加的 | 沙盒 |
| A4 替换后压缩方式变了 | 开始时记下最后一代的配方，追加时传入 | `gui.archive_change` |
| A5 内存不足时崩溃 | 解压和创建两侧都先放掉管道读端，再等线程，再报 `resource_limit`；解压中途抛异常也清掉临时文件夹（这一处是新测试查出来的，报告里没有） | `foreign.out_of_memory` |
| A6 密码输入取消不对 | `--password-stdin` 可以取消，两处取消都是退出码 4 | `cli.password_prompt`（Linux）、`cli.password_stdin`（Windows） |
| A7 命名管道卡死 | 不阻塞地打开，确认是普通文件再读；七个读归档的命令都试了 | `cli.posix_fifo` |
| A8 预览、双击、拖出不理会上限 | 用户上限传进去，超过时说明是设置里的上限 | `gui.preview` |
| A9 同一套分卷解压两次 | 没选第一卷时，每套只留一个 | `gui.shell` |
| A10 取消桌面快捷方式后还在 | 重装时删掉，只删指向本程序的 | 沙盒 |
| A11 盖掉别的软件的 DLL | 目标文件夹里有会被盖掉的同名文件、又不是 SeedArc 的目录，就不装；静默安装以退出码 7 停下 | 沙盒 |
| A12 打包覆盖已发布的安装包 | 已有同名安装包就停下，要覆盖须加 `-Overwrite`；核对命令行程序的版本（界面和右键程序里没有版本字样，查不了） | 实际运行 |
| B1–B5、B7 | 模糊测试预设补上 `seedarc_fuzz_foreign`；README 和开发文档照实改；实验记录更正为“长度一致”；坏样本工具在基础包失败时带原因退出；安装包放在会被清空的目录里就停下；批量解压预先算好总量 | 现有测试 |

**B6 已定（用户 2026-12-26“保持合并，改文档”）**：外来包里名字完全相同的文件夹记录照旧合并，代码没动；规则写进了 [ADR-0023](docs/decisions/0023-foreign-archive-formats.md) 的 D5 和 [memory-safety](docs/memory-safety.md)。这个行为用真实程序看过，没有专门的自动测试。

### 8.2 验收

- **Windows**：MSVC GUI Release 0 警告，CTest 54/54。之后只改了测试代码，重编后又跑了 `foreign` 和 `cli` 的 25 项，全过。
- **Linux**（WSL）：GCC Release 50/50，Clang ASan+UBSan 50/50、无报告。TSan 49 项：48 项通过，`codec.boundary` 在三套同时跑时被 60 秒上限截停，单独重跑 18 秒通过。`foreign.out_of_memory` 自己替换 `operator new`，和 TSan 冲突，只在 TSan 构建里不编。
- **模糊测试**：`clang-linux-fuzz` 六个目标都能编；`foreign` 跑了 121 秒、23 654 个输入，没有崩溃。
- **沙盒**：同一套脚本 52 项通过，包括从已发布的 1.1.2 升级。唯一的 FAIL 是 `upgrade`，它要求两个版本号不同，而版本号没改。已发布的 1.1.2 安装包没变（`f2b2dfcc…`）。
- **修之前会失败**：`foreign.out_of_memory` 换回旧代码验过，进程崩溃并留下临时文件夹。A1、A6、A7 修之前用真实程序复现过。其余的测试没有拿旧代码反过来验。

### 8.3 还没验证的，和新发现的

- **7-Zip 编码器里有一处数据竞争，原来就有**：TSan 报 `LzFind.c:168` 写、`LzmaEnc.c:2192` 读同一个 `result`。`foreign.archives` 连跑 100 次，`70e0a1d` 出现 29 次，现在 32 次，所以 TSan 全套有时会因它失败。读代码看影响很小：收尾时还会再查一次读取错误。没有修，要修得给 7-Zip 加补丁，先问用户。
- 7-Zip 有些**很小的**内存分配失败时会直接结束进程（例如 `CHandler::SetProperties`），那是上游的写法。测试因此只让 4 KiB 以上的分配失败。
- `msvc-fuzz` 预设没有编；CLion 诊断没有跑；安装向导里“换一个文件夹”的提示框没有人工看过，沙盒里走的是静默安装。
- 沙盒偶尔第一次启动几秒就退出，过十几秒重试就好。这次 WSL 开着、空闲内存 9 GB，也能跑完。
