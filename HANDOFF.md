# SeedArc 交接快照

更新于 2027-01-01。**最新已发布版本为 v1.1.5**（标签 `v1.1.5`）。当天先对 v1.1.4 做了只读全项目审查（REV-0101，基线 `bc1a343`），没有新的 Critical / High；核实后该修的已修好并随 v1.1.5 发布，见 [第 10 节](#10-rev-0101-全项目审查2027-01-01)。12 月 27 日的全项目审查（REV-1227，基线 `6e36bdb`）报了 43 条，v1 会话逐条核实后定下第一批先修 9 条（M7、M8、M9 不成立）。**两批都已修复、验收并提交，结果见[第 9 节](#9-rev-1227-整改任务与结果)，随 v1.1.4 发布**，见 [STATUS.md](STATUS.md) 的 REL-114 行。此前 12 月 26 日全项目审查（REV-1226）的 19 条已修 18 条并随 v1.1.3 发布（B6 保持现状、改了 ADR），结果见[第 8 节](#8-rev-1226-整改结果)。

12 月 24 日已完成界面重做（GUI-006）的三个阶段、双轴选档（AXIS-001）和进度详细信息（PROG-001），并发布 v1.1.0。基线 `a37d47a` 的 [REV-V1-1224 审查](docs/review_results/SeedArc_v1全面审查报告_2026-12-24.md)有部分发现经复核调整。五处确认问题随 v1.1.1 修复，另六条 Medium 随 v1.1.2 修复，逐条结论见 [STATUS.md](STATUS.md) 的 REV-V1-1224 行和[核实记录](docs/review_results/SeedArc_v1审查核实_2026-12-24.md)。

**两条线（用户 2026-12-23）**：v1 的双轴选档、服务器上的测试和 1.1.0 发布归原来的会话，看本文件；**v2 归新会话，看 [HANDOFF-v2.md](HANDOFF-v2.md)**，分工也写在那里。

**当前进度的唯一入口是 [STATUS.md](STATUS.md)**，本文件只是快照：领任务、记结果、记阻塞都写进 STATUS 任务表。上一版快照（右键集成 SHELL-001 的细节）：`git show 3abd32b:HANDOFF.md`。

---

## 0. 五分钟上手

1. 读 [AGENTS.md](AGENTS.md)、[STATUS.md](STATUS.md)、[第 10 节的 REV-0101 审查](#10-rev-0101-全项目审查2027-01-01)和[第 9 节的整改结果](#9-rev-1227-整改任务与结果)（前序 v1.1.3 变更见[第 8 节](#8-rev-1226-整改结果)）。接手界面任务时再读[界面重做计划](docs/gui-redesign-plan.md)第 1、2、6 节和第 7 节的“第三阶段”，界面原型见 [HTML 原型](docs/ui-prototypes/index.html)的“合一”。
2. 用 `git log -5 --oneline` 和 `git status --short --branch` 确认当前检出和工作区。`bc1a343`（`v1.1.4`）是 REV-0101 审查基线，后续修改以实际 Git 状态为准。
3. 核对 `docs/users_idea/` 两份原稿的 SHA256 是否仍是 `368ad5b9…`、`550dd2ba…`（2026-12-26 复核，与 STATUS 的已读快照一致）。变了先读新内容。
4. 构建与测试使用已有的 `build/msvc-vs2026-gui-release`。新检出先设置下列环境变量，再运行 `cmake --preset msvc-vs2026-gui-release` 配置。

```powershell
$env:SEEDARC_QT_ROOT = 'C:\Qt\6.12.0\msvc2022_64'
$env:VCPKG_ROOT = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\vcpkg'
$env:PATH = "$env:SEEDARC_QT_ROOT\bin;$env:PATH"
cmake --build build/msvc-vs2026-gui-release --config Release --parallel 4
```

GUI Release 构建现在注册 56 项测试。使用普通 Windows 用户权限从同一个 CTest 进程运行全套，避免不同批次同时写入 GUI 日志。`gui.controller` 的事件循环门槛在机器忙时可能失败，先单独重跑再下结论。

```powershell
ctest --test-dir build/msvc-vs2026-gui-release -C Release --parallel 2 --output-on-failure --no-tests=error
```

看实际画面：给测试程序 `seedarc_gui_app_window_tests` 设 `SEEDARC_GUI_SHOTS=<文件夹>` 和 `QT_QPA_PLATFORM=windows`，每个值得看的状态会存成图片。直接运行 exe 需要把 Qt 的 `bin` 加进 PATH。

---

## 1. 项目现在在哪里

- **v1.1.5 已发布**（2027-01-01），格式 v1 已冻结。2026-12-23 起 v2 由另一会话并行推进，见 [v2 交接](HANDOFF-v2.md)。
- **v1.1.0 里的新东西**：外来格式的解压与压缩（FMT-001～004）、右键菜单和安装包（SHELL-001）、界面重做的第一和第二阶段（GUI-006）。
- **只有新界面**：旧界面 3.5 已删，最后一版在 `7695657`；它有而新界面没有的列在计划 3.5：第 4 点（压缩窗口里陆续添加文件）已补，其余等用户说要不要补。v2 的想法是插件式界面，同时维护简约版和详细版（[用户思想](docs/user-vision.md)第 12 节），归 v2 会话。能做的：浏览（列表、缩略图、空间图）、看以前每次添加后的样子、搜索、预览、双击打开、拖出、解压、压缩、直接添加和删除（旧包进回收站，可撤销）、设置、过渡动画、在原窗口里打开里层压缩包。
- **本地最新发布包**为 `build/installer/SeedArc-1.1.5-x64-setup.exe`，12,698,114 字节，SHA256 前缀为 `6406828c…`，见[发布说明](docs/release-notes/v1.1.5.md)。同目录保留旧版安装包供升级测试。Windows Sandbox 启动故障见第 6 节。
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
- **服务器**（用户 2026-12-28 重写了 skill，以 skill 为准）：选机器先看 `remote-servers`，跑任务用 `long-task`，传文件用 `rclone-transfer`；原来的 `in-long-task`、`hk-long-task` 已经没有了。
  - 基准和正式计时只用 in1；普通长测试、构建、Sanitizer、模糊测试用 us2 或 rocky9；hk1 只跑低内存的小任务。jp1 只放网站，不跑测试；us1 不许碰。
  - 用 `rclone-transfer` 传文件每次都先问用户，往 rocky9 上传（包括 `long-task prepare`）也一样。计时记进 `research/local/transfer-log.jsonl`。
  - 现在走 Tailscale 直连，不再绕道美国；往 in1、us2 单流上传仍然慢，大文件分块并行传。
  - in1 上的工具链目录 `20261123T123105Z-d5596074` 不要清理。不要显示或提交服务器的真实地址。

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

- v1.1.0 于 2026-12-24 发布（E6），其 42 项沙盒测试包含从 1.0.0 升级。同日发布 v1.1.1 和 **v1.1.2**（安装包 SHA256 `f2b2dfcc…`），12 月 27 日发布 **v1.1.3**（`5ebbfa5d…`，用户“提交并发布”），12 月 31 日发布 **v1.1.4**（`1938fa8c…`），2027 年 1 月 1 日发布 **v1.1.5**（`6406828c…`）。下一次发布使用新版本号，并保留原安装包供升级对照。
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

---

## 9. REV-1227 整改任务与结果

**现状（2026-12-27）**：[审查报告](docs/review_results/SeedArc_全项目审查_2026-12-27.md)共 43 条，v1 会话对着 `6e36bdb`（v1.1.3）核实后定下第一批 9 条、第二批延后、M7/M8/M9 不修。
- **第一批 9 条**：已按序全部修完、全量验证并提交为 `35da05f`（`Fix batch 1 of the 2026-12-27 review (REV-1227)`，未改版本号）。
- **第二批（用户授权“提交并继续吧”）**：已在工作区完成全部可执行项与全量跨平台验证（已提交 `bc044df`，未改版本号），任务登记在 [STATUS.md](STATUS.md) 的 `REV-1227-FIX`。未动公共头 `core/include/seedarc/`、冻结格式 v1、`third_party/unrarun/`、`docs/users_idea/` 与已发布安装包 `build/installer/SeedArc-1.1.3-x64-setup.exe`。

### 9.1 第一批 9 条修复与验证对照

| 顺序 | 编号 | 改动文件与改法 | 新增测试与旧代码失败证据 |
| --- | --- | --- | --- |
| 1 | **H3** | `gui/src/compress_dialog.{hpp,cpp}`：增加三态 `EncryptionDrop`（`None`/`StopNextStart`/`Shown`），在 `takeExtensionFromName()` 捕获改名前的 `wasEncrypted` 并在切到不可加密格式时置 `StopNextStart`、`refresh()` 底栏红色说明原因；首次 `start()`（无论回车还是点按钮失焦先触发 `editingFinished`）拦截并转 `Shown` 保持提示可见，再点一次才发出无密码请求；手动切回可加密格式或重新编辑名称时清状态 | `gui.app_window::compressDialogStopsOnEncryptionDrop`（覆盖回车、点按钮失焦与切回 `.7z` 恢复加密）。旧代码失败：`Actual (spy.size()): 1, Expected: 0` |
| 2 | **H1** | `core/solid/encode.cpp`：将 `if (joined.empty()) joined.push_back(std::byte{0});` 移至 `if (is_store)` 之前，使全别名 `store_group` 帧写出 `stored == raw == 1`，不改 v1 格式 | `solid.archive`（`solid_store_tests.cpp::all_alias_store_frame_tests`，覆盖 `pack_tree`/`append_tree`/`consolidate_archive`/`remove_from_archive` 与默认 `medium`）。旧代码失败：`FAIL: alias-store: pack_tree succeeds`。跨版本核对：新程序以 `medium`/`faster`/`fastest` 打出的 18 MiB `.gz` 包，均经**已发布 `v1.1.3` `seedarc.exe`** `verify` 与 `extract` 逐字节通过 |
| 3 | **H2** | `core/foreign/create.cpp`：`ItemsCallback` 改为按 `listing.trees.size()` 持有 `std::vector<internal::DirectoryCache> caches_`；`core/filesystem/input_tree.cpp` 与 `input_tree_posix.cpp`：`DirectoryCache::Impl` 记录不透明 `const void *owner`，换树时自动清空缓存 | `foreign.archives`（`A/sub/a.txt` + `B/sub/b.txt` 打 `.zip`/`.7z`/`.tar`/`.tar.gz`，及 `A/sub/a.txt` + `C/sub/a.txt` 打 `.zip`）与 `solid.archive`（`directory_cache_owner_tests`）。旧代码 `foreign.archives` 5/5 失败 |
| 4 | **M12** | `gui/src/archive_browser_model.cpp`：`itemsUnder()` 用 `nextNumber` 哈希表实现 O(M) 同名编号；按 `parentIndex` 链过滤已选父目录下的嵌套目录，并用 `covered` 标记跳过已选目录覆盖的单文件（`filesUnder()` 一并受益） | `gui.models::itemsUnderDeduplicatesNestedAndStaysLinear`（嵌套目录+文件、已有 `dup (2).txt` 碰撞、4000 同名文件）。旧代码失败：`Actual (itemFiles) size: 5, Expected: 2`；修复后整项测试耗时 **16 ms** |
| 5 | **M10** | `gui/src/preview_pane.cpp`：不改 `kImagePixels` 与 Qt 默认 `allocationLimit()`；对不支持 `QImageIOHandler::ScaledSize` 的格式在解码前按 `allocationLimit()`（至少 4 B/px）拦截并提示“图片太大，不在这里预览。”，`read()` 失败分支亦补超限识别 | `gui.preview::largePngSaysTooLargeNotDamaged`（8000×9000 彩色/灰度 PNG 报太大，7000×9000 PNG 与 9000×9000 JPG 仍正常预览）。旧代码失败：`Actual: "图片读不出来，可能已损坏。"` |
| 6 | **M3** | `core/foreign/create.cpp`、`core/foreign/foreign_archive.cpp`：创建 7z 校验与外来格式读取入口（`read_all` 及 `password_for`）统一拒绝含 `'\0'` 的密码，返回 `ErrorCode::invalid_argument` | `foreign.archives`（7z 创建含 `'\0'` / 首字节 `'\0'` / 加密文件名含 `'\0'`，以及 7z/zip 用 `"ab\0cd"` 读取密码 `"ab"` 的包）。旧代码 6/6 失败（均 `got success`） |
| 7 | **M6** | `gui/src/app_window.{hpp,cpp}`、`app_window_inner.cpp`、`app_window_items.cpp`：`fetchPreview()` 增加 `runner_->isRunning() || archivePath_.isEmpty()` 守卫；`stopOpening(bool resumePreview)` 在 `onRunningChanged(true)`/`showHome()`/`leaveTo()` 传 `false` 并取消 `previewId_`（主操作保留 `previewPath_`，结束后在 `onRunningChanged(false)` 自动补取；`showHome()` 先清 `previewPath_`/`archivePath_` 再停） | `gui.app_window::previewWaitsWhileOperationRuns`（后台打包运行中选文件不读取，取消后自动补取显示）。旧代码失败：`Actual (fetchedWhileRunning): 1, Expected: 0` |
| 8 | **M14** | `shell/main.cpp`：在 STA 主线程注册并创建 `HWND_MESSAGE` 隐藏窗口 `g_window`，错误通过 `PostMessageW` 投递至窗口过程并入 `std::deque<std::wstring> g_errors` 顺序弹 `MessageBoxW`，空闲定时器亦挂到 `g_window` | 自动测试 `shell.server` 通过；逐行审查确认每条 `addServerReference()` 均与 `releaseServerReference()` 成对（含投递失败、顺序消费及退出前 `PeekMessageW` 排空） |
| 9 | **H7** | `tests/cli_prompt_posix_tests.cpp`：`interrupted_prompt()` 与 `interrupted_stdin()` 均在 `child < 0` 时立即关闭 FD 并返回 `false`；同时补全 `interrupted_prompt()` 早退关 `master` 与子进程 `execv` 前关闭继承的 `master`/`terminal` FD | 未人为制造 `fork()` 失败（按要求）；代码审查确认 `child < 0` 绝不调用 `kill(-1)`，WSL 下 `cli.password_prompt` 在 GCC Release / ASan+UBSan / TSan 全部通过 |

### 9.2 第一批验收证据

- **格式与边界**：20 个改动 C++ 文件 `clang-format --dry-run --Werror` 全通过，原 CRLF/LF 行尾均保持不变；未改动公共头、`third_party/`、`installer/` 与版本号；`docs/users_idea/` 两份原稿 SHA256 未变（`368ad5b9…`、`550dd2ba…`）。
- **Windows**：MSVC VS 2026 GUI Release 全目标构建 **0 警告**；全量 CTest **54/54 通过**（177.00 s，含 `golden.v1.decode`、`golden.v1.reproduce`、`shell.server` 与全部新增测试）；H1 新包经已发布 `v1.1.3` CLI `verify` + `extract` 逐字节通过。
- **Linux（WSL，经临时 ref 与分离 worktree `~/rev1227-check` 构建，用完已清理）**：
  - `gcc-linux-release`（GCC 15.2）：**0 警告**，CTest **50/50 通过**（30.77 s）；
  - `clang-linux-asan-ubsan`（Clang 21.1.8）：**0 警告**，CTest **50/50 通过**，0 Sanitizer 报告（989.02 s）；
  - `clang-linux-tsan`（Clang 21.1.8）：**0 警告**，CTest **49/49 通过**，0 竞态报告（227.59 s；`foreign.out_of_memory` 按约定不编入 TSan）。
- **未运行项**：CLion MCP 诊断（仅辅助）；`installer/sandbox-test.ps1`（第一批未改动 `installer/`）；新 libFuzzer 长时间运行；人工桌面点击复核。

### 9.3 第二批修复与验证对照

| 分组 | 编号 | 改动文件与改法 | 验证情况 |
| --- | --- | --- | --- |
| OOM 安全与单测 | **H4、M1、M4、M5、H6** | `core/solid/{worker_errors.hpp,input_source.cpp,encode.cpp,decode.cpp,staging.hpp,extract.cpp}`：`noexcept` 回调内嵌 `try/catch` 兜底避免 `std::terminate`；`decode` 并行任务统一走 `catching()`；`Staging` 增加 `active_` RAII 析构回滚，并将 `rollback()` 改为逆序索引零堆分配删除；`ParallelWrite::push` 与 `extract`/`consolidate` 补齐 OOM 守卫。<br>`core/foreign/{output_tree.cpp,create.cpp,foreign_archive.cpp}`：`OutputTree::directory` 增加 `UndoChild` 与预留（`siblings` 在 `children_.reserve` 之后绑定防悬垂引用）；`create`/`with_stream` 补齐 `catch(...)` 与句柄释放保证。<br>`tests/foreign_alloc_tests.cpp`：`countdown` 由 `thread_local` 改为 `std::atomic<long>`（保留 4 KiB 下限），补充对齐 `operator new/delete`，不再吞掉逃逸的 `std::bad_alloc` | `foreign.out_of_memory` 在 Windows Release（0.38 s）、WSL GCC Release（0.18 s）与 Clang ASan+UBSan 全部通过，0 残留、0 逃逸异常 |
| POSIX FIFO 与核心/CLI/Shell 清理 | **H5、M2、L1、L2、L3、L5、L11、L12、L13** | `core/foreign/sevenzip.{hpp,cpp}`（**未改 `unrarun`**）：POSIX 下改用 `O_RDONLY \| O_NONBLOCK \| O_NOCTTY \| O_CLOEXEC` + `fstat(S_ISREG)` + `pread` 消除检查到打开之间的 FIFO 竞态；`core/solid/decode.cpp` 去掉 `/proc/self/fd` 失败后回退阻塞 `open(path)`。<br>`core/solid/{solid_archive.cpp,remove.cpp,recipe.hpp,staging.hpp}`：`pack_tree_with` 编码前预检 `check_index_limits`；`plan_removal` 校验 `new_directories <= max_archive_files`；`remove.cpp` 解码预算透传 `memory_budget_percent`；修正 `recipe.hpp` 尾部级别过时注释；`Staging::verify_file` 进度上报完整归档路径。<br>`core/kind/{json_reader.cpp,kind_probe.cpp}`：增加 `32 MiB` / `2,000,000` 值上限、大对象哈希判重与 `formats <= max_rules`。<br>`core/filesystem/safe_output_directory.inc`：Windows 端跳过 `.` 分量与 POSIX 对齐。<br>`cli/{main.cpp,password.cpp}`：`consolidate` 的 `leftover` 走 `terminal_text()`、`list`/`foreign_list` 饱和累加字节、`append --into` 捕获 `std::system_error`；终端回显恢复改 RAII，POSIX 密码与 `--password-stdin` 增加 64 KiB 行上限。<br>`shell/main.cpp` 与 `installer/sandbox-test.ps1`：`GetTempPathW` 判 `>=`、`startGui` 判空目录、`.wsb` `<HostFolder>` 增加 XML 转义 | Windows MSVC Release 55/55、WSL GCC 51/51、ASan+UBSan 51/51、TSan 50/50 全部通过；扩充后的 `cli.posix_fifo` 与 `cli.posix_output_path` 在 Linux 三套环境均通过 |
| GUI 清理 | **M11、M13、M19、L6、L7、L9、L10、L15** | `gui/src/settings_dialog.cpp`：`shellSeed_` 写入增加 `sarc &&` 守卫（M11）。<br>`gui/src/{compress_dialog.{hpp,cpp},form_fields.{hpp,cpp},recompress_dialog.cpp,tool_window.cpp}`：按 `(folder, name[, format])` 缓存输出路径探测，启动与写入后显式失效重探（M13）。<br>`gui/src/item_fetcher.cpp`：`defaultRoot()` 支持 `SEEDARC_GUI_TEMP_ROOT` 环境变量覆盖（M19），全路径/异常分支 RAII 擦除密码（L15）。<br>`gui/src/take_out.cpp`：`takeOutForeign` 仅在确实命中输出字节上限时替换为“超过一次最多解压出多少”并保留 `details`（L6）。<br>`gui/src/app_window_change.cpp`：`undoLastChange()` 增加 `!canChange()` 守卫（L7）；`onChanged()` 在 `outcome.waiting` 返回前先展示 `outcome.leftover`（L9）。<br>`gui/src/{progress_details.cpp,form_fields.cpp,motion.cpp,space_map.cpp}`：进度比例 clamp 到 `[0, 1]` 且 `reset()` 缩行发 `heightChanged()`；`window->screen()` 判空回退；`SpaceMap::fill` 在 `left == 0` 时不追加空余块（L10）。<br>`gui/src/{level_field.cpp,archive_change.cpp,operation_runner.cpp,extract_target_dialog.cpp,theme_icons.cpp,shell_request.cpp}`：负值守卫、临时文件名判空、`startChange`/`startUndoChange` 补 `catch(...)`、清理无用常量与包含、明文注明 RAR4 `.r00` 分卷按 ADR-0024 刻意排除（L15/M19） | 新增 `gui.app_window::settingsKeepsShellSeedForOtherFormats`（M11）与 `progressDetailsClampsAndShrinksOnReset`（L10）；Windows `-j 4` 并行 CTest 全部 GUI 项通过 |
| 安装器、构建、测试与 Fuzz | **M15、M16、M17、M18、M19、H8、L14、L16** | `installer/seedarc.iss`：`ssInstall` 读取旧 `InstallLocation` 至 `PreviousDir`，跨目录从 `<= 1.1.2` 升级时正确清理旧 PATH 与旧桌面快捷方式（M15）。<br>`gui/tests/CMakeLists.txt`、`shell/CMakeLists.txt`：保留 `-o` 文件输出，为全部 GUI 测试与 `shell.server` 增加 `TIMEOUT 300`，并为各 GUI 测试注入独立 `SEEDARC_GUI_TEMP_ROOT`（M16/M19）。<br>`core/CMakeLists.txt`：拆分 `seedarc_decoder_alloc` 静态库，恢复 C++23 与项目警告选项（M17）。<br>`CMakeLists.txt`：`/guard:cf` 增加 `AND NOT SEEDARC_BUILD_FUZZERS`（L14）。<br>`tests/cli_stdin_windows_tests.cpp`、`tests/check_cli.cmake`：Windows `cli.password_stdin` 扩展 `extract` 与 `compress --encrypt` 中断验证；`cli.posix_fifo` 扩展 `consolidate`/`split`/外来 FIFO/FIFO 输出、stderr 与无残留断言且单项超时降至 20 s；`cli.posix_output_path` 增加 `..` 与符号链接父目录拒绝用例（M18/L14）。<br>`fuzz/{foreign_fuzz.cpp,solid_fuzz.cpp,kind_fuzz.cpp,CMakeLists.txt}`、`fuzz/corpus/kind/minimal.json`、`CMakePresets.json`、`docs/testing.md`：`foreign_fuzz` 改为输入派生密码/编码并断言 `detect`/`list` 一致及 `remove_all` 错误码；`solid_fuzz` 增加双包 `splice` 与 `plan_removal`；新增 `kind` fuzz 目标与回放测试（H8）。<br>`third_party/README.md`：更新 7-Zip 为“解压与压缩、带 8 处本地补丁”（L16） | Windows 55/55、WSL GCC 51/51、ASan+UBSan 51/51、TSan 50/50 均通过；WSL `clang-linux-fuzz` 0 警告编译全部 7 个目标，`kind`（5,738 次/6 s）、`foreign`（1,787 次/6 s）、`solid`（449 次/6 s）冒烟 0 崩溃；`installer/build.ps1` 编译出测试安装包 `build/installer-rev1227-b2/SeedArc-1.1.3-x64-setup.exe`（12,699,877 B，未动已发布包） |
| 刻意延后 / 未改动 | **L4、L8、L14（局部）、L16（局部）** | `L4`（密码擦除强化）为已知延后项；`L8` 核实未复现且暂不动多句柄拖出结构；`L14` 的 `.sandbox-test` 与 `realRecycleBin` 重构及 `L16` 的 `VS_VERSION_INFO` 资源按范围未动 | — |

### 9.3.1 第二批验收证据与未验证项

- **格式与边界**：45 个改动/新增 C++ 文件 `clang-format --dry-run --Werror` 全通过；`core/include/`、`third_party/unrarun/`、`docs/users_idea/` 0 改动；版本号仍为 `1.1.3`。
- **Windows**：MSVC VS 2026 GUI Release 全目标构建 **0 警告**；全量 CTest（`-j 4`）**55/55 通过**（154.37 s，含 `fuzz.replay.kind`、`cli.password_stdin` 3 场景、金样本 `decode`+`reproduce`、`shell.server` 与全部 GUI 项）。
- **Linux（WSL，经临时 ref 与分离 worktree `~/rev1227-b2` 构建，用完已清理）**：
  - `gcc-linux-release`（GCC 15.2）：**0 警告**，CTest **51/51 通过**（40.13 s）；
  - `clang-linux-asan-ubsan`（Clang 21.1.8）：**0 警告**，CTest **51/51 通过**，0 Sanitizer 报告（1054.91 s）；
  - `clang-linux-tsan`（Clang 21.1.8）：**0 警告**，CTest **50/50 通过**，0 竞态报告（219.87 s）；
  - `clang-linux-fuzz`（Clang 21.1.8）：**0 警告**编完 7 个 fuzz 目标，`kind` / `foreign` / `solid` 各跑 5 s 冒烟（共 7,974 次），0 崩溃。
- **安装包编译与沙盒验证**：`installer/build.ps1` 在独立目录 `build/installer-rev1227-b2` 编译测试安装包通过（`SeedArc-1.1.3-x64-setup.exe`，12,699,877 B，未动已发布包）；`installer/sandbox-test.ps1` 实跑 `SeedArc-1.1.2-x64-setup.exe -> build/installer-rev1227-b2/SeedArc-1.1.3-x64-setup.exe` **53/53 全部通过**（3 分 53 秒，0 FAIL / 0 ERROR，含 `1.1.2 -> 1.1.3` 升级、PATH 去重与恢复、桌面快捷方式取消清理、冲突目录退出码 7、全用户与标准用户安装卸载；注：`sandbox-run.ps1` 升级用例走默认安装目录，M15 跨 `/DIR=` 路径分支由静态核查覆盖）。**未验证项**：M15 跨 `/DIR=` 实机沙盒用例、CLion MCP 诊断、长时 libFuzzer 与人工桌面点击复核。

### 9.4 不成立，不要修

- **M7**：报告举的 `\\x\..\?\GLOBALROOT\x`，经 `QDir::cleanPath` 得到 `//x/../?/GLOBALROOT/x`，仍是普通网络路径，没有变成 `//?/`。另外两种写法也试过，一样。
- **M8**：重新压缩的对话框打开时，“合并”“拆分”窗口是同一个主窗口的子窗口，也被挡住。实测对话框开着时点不动，关掉后可以点，所以报告说的误改走不通。
- **M9**：要靠文件名里的 `<`、`>`，Windows 文件名不允许这两个字符，而图形界面只在 Windows 上发布。

### 9.5 验收

- 第一批每条都要有回归测试，并写明它在旧代码上确实失败。做不到自动测的（M14、H7）写清怎么检查的。
- **Windows**：MSVC GUI Release 0 警告，全套 CTest 通过（现在 54 项，加上新增的）；金样本逐字节不变。
- **Linux（WSL）**：动了 `core/`、`cli/` 或 POSIX 测试，要跑 GCC Release、Clang ASan+UBSan 和 TSan。`foreign.out_of_memory` 不编进 TSan（见 8.2）；三套同时跑时 `codec.boundary` 可能碰到 60 秒上限，单独重跑。
- 动了 `installer/`，用 `installer/sandbox-test.ps1` 在沙盒里跑；测试安装包放单独的 `-OutputDir`，不要盖掉已发布的。
- 测试不能碰用户真实的设置；直接运行 `seedarc_gui.exe` 时不要压缩东西，会记进“最近打开”。两个用真实窗口的测试程序不要同时跑。
- 中途停下也要更新 STATUS：哪几条做完了、跑过什么、什么没跑。

### 9.6 还没验证的

- 核实时没有重跑全套测试、Sanitizer、模糊测试、安装器沙盒和 CLion 诊断。54/54 是审查方报告的结果。
- 界面的复现用离屏方式跑的（临时程序链接现成的 Release 库，已删除），没有在真实窗口里点。

### 9.7 验收结果（2026-12-30）

v1 会话验收，对象是 `35da05f`、工作区里的第二批和远端 `ff5c74a` 合并后的临时副本。验收时没有改产品代码，临时副本已删除。

**第一批通过。** 新测试放到 v1.1.3 的代码上确实失败（H1、H2、H3、M3、M6、M10、M12；第二批的 M11、L10 也是）。M14、H7 只读了代码。

**第二批有一处退步，v1 会话已改好（用户 2026-12-30“你来改”，已随第二批提交）：**

- `core/foreign/output_tree.cpp` 的 `OutputTree::directory` 每建一个目录就 `reserve(size() + 1)`，数组不再成倍扩容，耗时随目录数平方增长。解压只含空目录的 tar（WSL，GCC Release，各测一次）：8 万个目录的处理器时间从 3.5 秒变成 72 秒，总时间从 79 秒变成 158 秒；2 万个从 1.2 秒变成 5.8 秒。现在仍先留好位置再记录，但容量不够时按倍数扩。改后重测，8 万个目录的处理器时间 1.1 秒、总时间 33 秒，2 万个是 0.9 秒。

**可以以后再说：**

- 内存不足（H4、M1、M4、M5）：`.sarc` 这边没有自动测试，`foreign.out_of_memory` 只测外来格式。临时程序让每次分配依次失败：解压、合并、删除残留临时文件夹的情况大幅减少，512 字节以上的分配失败时已经没有残留；更小的分配失败时仍有少数残留。打包、追加、列表、校验等入口仍可能直接抛出 `std::bad_alloc`，新旧代码都一样。
- M13 只解决了一部分：改密码、档位时不再查磁盘，但改名称或文件夹时每按一个键仍在界面线程查一次。
- M2 的改法让没有 `/proc` 的 Linux 环境完全打不开 `.sarc`，以前可以。发布说明里要写。
- `codec.boundary` 和 `codec.dictionary_research` 的 60 秒上限太紧：`ff5c74a` 加了 26 MiB 的用例，机器忙时会超时。已改成 300 秒。

改后对同样合并的代码重跑：Windows 55/55、GCC Release 51/51、ASan+UBSan 51/51（0 报告），0 警告。TSan、模糊测试和沙盒没有重跑。

**没有验证**：M14 连续弹出两个错误框、H5 在检查和打开之间换掉文件、CLion 诊断、人工点击。

---

## 10. REV-0101 全项目审查（2027-01-01）

用户要求完整审查项目，把报告放进 `docs/`，并更新交接。对象是已发布的 v1.1.4（`bc1a343`），只读产品代码。报告：[SeedArc_全项目审查_2027-01-01.md](docs/review_results/SeedArc_全项目审查_2027-01-01.md)。任务表：STATUS 的 REV-0101。

**结论**：没有新的 Critical / High。REV-1227 已修项在源码里仍在。软件仍是 Alpha。Medium 四条：

1. Windows `open_archive` 不检查普通文件。`list` / `extract` 会先经 `FileInStream` 拒绝非普通文件；`describe` / `verify` 等直接打开。本轮对 `CON` / `NUL` / 命名管道限时探测，5 s 内返回，没有复现挂死。
2. Windows `FileInStream::open` 仍是先 `is_regular_file` 再 `ifstream::open`。
3. unrarun `FileStream::open` 仍阻塞打开；按 ADR-0024 应先修上游。
4. 正式发布门槛未达到：完整威胁模型、公开不可信输入审查、安装包签名都还没有。

**本轮跑过的**：MSVC GUI Release 重建；Windows 全量 CTest 并行 2 为 54/55（398.63 s），`gui.controller` 事件循环门槛失败后单独重跑通过；CLI 小往返；安装包哈希与发布说明一致；WSL GCC 15.2 Release 构建完成。用户随后要求停止继续跑命令，因此 **Linux CTest 没有跑**。Sanitizer、新 fuzz、沙盒、CLion、正式性能基准也没有跑。WSL 分离 worktree `~/rev0101` 还在，没有删。

**核实**（v1 会话，同日）：四条 Medium 都写重了，没有影响日常使用的问题。M1、M2 在 Windows 上试了命名管道（有数据、没数据、多实例）、`NUL` 和 `CON`，都在 0.2 秒内报错，降为 Low；`is_regular_file` 在 Windows 上会放过命名管道，所以不能照报告的写法修。M3 在 Linux 上不断换文件时约 120 次里卡住 3 次；直接给 FIFO，或某个分卷是 FIFO，都正常报错。L3、L4 不成问题。

**已修**（用户“修这几条”）：

| 编号 | 怎么修的 | 测试 |
| --- | --- | --- |
| M1、M2 | `core/filesystem/held_file.hpp` 的 `hold_archive_file`：打开后查句柄类型，只接受磁盘文件；占着句柄再开流，期间文件不能被改名、替换或删除 | `solid.archive`：管道和 `NUL`，describe / verify / detect / list |
| L5 | 读帧也放进 `catching`；解好的帧用指针交回，因为 MSVC 移动 `std::map` 要申请内存，**这里申请失败一次就会直接退出** | 新的 `solid.out_of_memory` |
| L8 | 删除确认框标题改为“确认删除” | `gui.archive_change` |
| L9 | 取出失败时正文只说中文，核心的英文放进详细信息；预览只显示中文 | `gui.preview` |
| L10 | `foreign.out_of_memory` 加了 zip 和 7z 创建，单线程 | 同左 |
| 新发现 | Linux 上列文件夹时内存不足，打开的目录流没有关（`input_tree_posix.cpp`、`safe_output_posix_tools.inc`），改成离开作用域必关 | 扩充后的 `foreign.out_of_memory` 在 ASan 下查出 |
| L11–L13 | 改了 `docs/architecture.md`、README、`docs/testing.md` | 无 |

**没修**：M3 要先修 unrarun 上游（用户的仓库）。L1、L2、L7、L15 维持原状。L14 的 `HANDOFF-v2.md` 归 v2 会话，`v2` 分支上已重写。补 L10 时又确认一处：多线程创建 zip 时，7-Zip 自己的线程申请不到内存会让程序直接退出（`ZipUpdate.cpp` 的 `CoderThread` 不接 `bad_alloc`）。这是发布说明里写过的已知限制，要给 7-Zip 打补丁，先问用户。

**验证**：MSVC Release 56/56；Linux GCC 52/52、ASan+UBSan 52/52、TSan 50/50，0 报告、0 警告。新测试在旧代码上都先失败过（Linux 的目录流是 ASan 报出来的）。沙盒、模糊测试和 CLion 没有重跑，也没有在 Windows 上实际做过“打开时中途换文件”。随 v1.1.5 发布。
