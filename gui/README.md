# SeedArc GUI

> 2026-12-22 起默认打开重做后的窗口（GUI-006，见[实施计划](../docs/gui-redesign-plan.md)）。旧界面用 `--old-ui` 打开，第三阶段末删除；下面“三区桌面布局”和“主题配色”两节讲的是旧界面。

SeedArc 轻量桌面界面（任务 `GUI-001`、`GUI-002` 阶段 A / B 与 `GUI-003` v1 功能补齐与视觉打磨），基于 C++23 与 Qt 6 Widgets 实现，面向 Windows 平台。所有压缩、解压、校验、列举、追加、整理、拼包、拆包、删文件与约束计算均仅通过公共头文件 `core/include/seedarc/solid_archive.hpp` 与 `core/include/seedarc/error.hpp` 调用 `SeedArc::core`，核心库与 Qt 完全解耦。

## 界面结构与核心能力

### 三区桌面布局

- **左侧 60px 模块导航栏**：切换「浏览」（Browse）、「打包」（Pack）、「追加」（Append）、「整理」（Consolidate）、「拼包」（Splice）与底部「设置」（Settings）。
- **中间控制区（固定顶部操作区 + 可滚动配置区）**：各模块的主操作按钮与当前摘要置顶固定，详细选项在下方独立滚动，不挤占右侧工作区。
- **右侧通高画布区**：
  - **浏览（含代的历史、多选拆包、删文件与快捷交互）**：支持包内资源管理器式多级目录导航（面包屑折叠、双击进入、`..` / `Backspace` 返回上级）、全归档有界筛选（防抖、`Ctrl+F` 聚焦筛选框）与数值排序（文件夹置顶、`..` 固定首行），支持选中单个或多个文件/目录进行选择性解压，文件行提示中附带 `单独提取需解码`（`decode_bytes`）开销提示，并提供右键上下文菜单（解压所选、从归档中删除所选、复制归档路径）与快捷键（`Delete` 触发删文件、`Ctrl+C` 复制路径）。文件表上方提供可折叠的**代的历史**面板（多代包自动展开，展示每代的代号、文件数、帧数、原始大小、规范 `0xSeed` 与规范配方）；点选某一代时文件表仅显示该代新增的文件，点击「全部代」或再次点击当前代恢复完整目录树。支持勾选任意一代或多代后点击「拆包另存为新包…」，弹出拆包预检对话框（自动调用 `check_split`，明确告知 ADR-0020 第 5 条空目录保留规则与“预检不解码帧”边界，仅预检通过后允许开始，原样搬运帧字节不重压）。左侧 3×2 操作区另提供「删除所选…」（ADR-0021：弹出 `RemoveArchiveDialog`，自动调用 `check_remove` 只读预检并展示逐代 `copy`/`rebuild`/`drop` 策略、暂存空间估算与 D2 空目录保留说明，写出新 `.sarc` 不改原包）及「追加…」「整理…」快捷跳转，直接带入当前打开的归档路径；规范 Seed 摘要与压缩策略区同步展示基于规范配方文本的能力摘要（如 `已压缩直存 (rev 6) · x86 过滤 · 整文件去重`）。
  - **打包**：多输入打包队列（支持拖放、来源去重、可取消后台目录统计、归档内路径实时预览、Simple Case Folding 大小写冲突行内标记与 `Delete`/`Backspace` 快捷移除）。
  - **追加（A1）**：选择一个已有 `.sarc` 包与待追加的文件/目录队列，写出**新的**归档文件（不修改原包，不覆盖已有文件）。默认勾选「沿用上一代压缩策略」（传空 `PackOptions::recipe` 并展示原包末代配方与规范 `0xSeed`），也可取消勾选改选档位、约束或自定义配方/Seed（全部经 `resolve_recipe` 规范化）。与原包已有条目的路径/大小写冲突由核心库拒绝（`ErrorCode::output_conflict`），GUI 完整展示核心返回的冲突信息。完成后显示新增代摘要（代号、文件数、帧数、配方、规范 Seed 及新旧包体积对比）。
  - **整理（A2）**：将多代归档重新压缩为单代新包（原包不变，不覆盖已有文件）。默认「沿用最后一代压缩策略」，也可另选策略；整理始终保留归档原记录的修改时间（隐藏不适用的 `--exact-times` 项）。开始前明确提示输出目录旁需预留至少 `expanded_bytes` 的临时解压空间，以及全量重压的耗时特性；前置解压阶段核心不上报进度时，底栏严格保持不确定忙碌指示与已用时间（不估算百分比）。当 `ConsolidateSummary::leftover` 非空时视为成功并原样提示暂存目录残留信息。
  - **拼包（B1）**：选择两个或更多 `.sarc` 归档（支持按钮添加、拖放、上移/下移调整顺序；空队列时隐藏失效的列表项管理按钮），按给定顺序原样拷贝每代帧合并为新包（不重压，原包不变）。输入列表、顺序或输出路径变化后自动触发只读预检（`check_splice`），集中列出全部问题与总冲突路径数（`path_conflicts`），仅 `ok()` 为真时启用「开始拼包」，并明确提示预检不解码帧；完成后按 `GenerationsSummary::generations` 逐代展示来源输入包与原代号。
  - **设置**：响应式双栏/单栏分区展示全局默认配置与外观主题选择（窗口窄于双栏阈值时自动堆叠为单栏防止裁剪）。
- **底部状态进度栏与可折叠详情抽屉**：实时展示核心库回调进度（总量未知或整理前置解压期显示不确定忙碌指示与已用时，未完成前不提前进位显示 100%，完成态保留总用时）、可随时取消，并按需展开操作摘要、警告或错误详情。

### 多输入打包（同步自 `origin/main` `aa4a416`）

- 支持单文件、多文件、单目录及文件与目录混合打包，支持按钮选择与直接拖放，底层调用 `pack_tree(std::span<const std::filesystem::path>, ...)`。
- 队列实时预览与核心库命名规则一致：
  - 仅选单个目录时，以其目录内容作为归档根；
  - 选单个文件或多个输入时，各自以自身名称归档（目录内容位于 `<目录名>/` 下）；
  - 符号链接与 Windows 重解析点（junction 等）在入队时显式跳过并给出行内提示；不区分大小写的顶层重名冲突会在队列中预先标出 `[冲突]`，并由核心库最终校验拒绝（`ErrorCode::invalid_argument`）。

### 全局默认与单次覆写 · 决定种子与运行配置物理分离

- **全局默认 vs 单次覆写**：全局默认配置通过 `QSettings` 持久化（Windows 默认写入用户注册表，指定路径时使用 INI 格式；加载与保存均对不可信配置做零值、长度、范围、控制字符、配方校验与严格布尔消毒，非法输入不持久化）；打包页启动时继承全局默认，在打包页做的局部修改仅作用于本次任务并高亮提示「本次已覆盖默认」；修改全局默认或确认恢复出厂默认时，仅同步打包页中尚未覆写的部分，保留已手动覆写的参数。
- **物理分离**：
  - **决定种子与归档字节的压缩配置（`CompressionConfig`）**：档位（`tiers()`）、自定义配方文本或 `0xSeed`、显式约束（`fast-decode`、`max-extract`、`max-decode-memory`、`max-pack-memory`）与修改时间精度（`--exact-times`：1 ns vs 默认 100 ns）。
  - **不影响种子的运行配置与安全限额（`RuntimeConfig`）**：打包线程数（`auto` 或 1–16）、解压/校验线程数（`auto ≤ 8` 或 1–16）、内存预算（`--memory-budget`）、最大文件数（`max_files`）、解压输出字节上限（`max_output_bytes`）与解压落盘重读校验开关（`ExtractOptions::recheck_contents`，默认开启，关闭对应 CLI `--no-recheck`）。

### 主题配色与命令行预览参数

- 内置 **5 套 QSS 配色方案 × 深色 / 浅色** 共 10 套主题（全套通过 WCAG 2.1 AA 对比度校准），默认为 **曜石蓝深色（Cobalt Dark）**：
  - `cobalt`（曜石蓝）、`pine`（森林松青）、`amber`（暖岩琥珀）、`ink`（极简水墨）、`nord`（深海青蓝）。
- 支持无侵入命令行预览参数（仅覆写当次启动状态，不写入 `QSettings`；`--palette` 和 `--page` 只对旧界面有用，要和 `--old-ui` 同用）：
  - `--palette=<cobalt|pine|amber|ink|nord>`
  - `--theme=<dark|light>`
  - `--page=<browse|pack|append|consolidate|splice|settings>`
  - `--open=<archive.sarc>`（启动后直接打开指定归档，新旧界面都可用）
- 新窗口里打开着 `.sarc` 时，拖入文件、按“添加”或“删除”会直接改这个包：先写好新包再替换，旧包进回收站，可以撤销（[ADR-0025](../docs/decisions/0025-change-open-archive.md)）。
- `--old-ui`：打开旧界面。默认的新窗口可用 `--open`、`--theme`，只用一套配色，外观可跟随系统，设置窗口从首页的齿轮或“更多”菜单打开，与旧界面共用设置和最近打开的记录。打开 `.sarc` 后，“更多”菜单里有重新压缩（对话框，做完替换原包，可撤销）、合并压缩包和拆分压缩包（各开一个窗口，写到新包）；合并也能从首页进去。`gui.app_window` 测试设了环境变量 `SEEDARC_GUI_SHOTS=<目录>` 时，会把各个状态存成图片。
- 供资源管理器右键使用的快捷模式（SHELL-001，不建主窗口）：`--shell <compress-quick|compress-dialog|extract-quick|extract-dialog> --list <参数文件>`。参数文件为 UTF-8、每行一个绝对路径，必须直接放在 `%TEMP%\SeedArc\` 下，读完即删；输出重名时改成 `名字 (2)`，从不覆盖。样式随新窗口（只有一套配色，`--palette` 在这里不起作用，`--theme` 可用）。退出码：0 完成，1 失败或取消，2 参数有误。

## 架构边界与安全约束

- **公共头文件边界**：`Recipe`、`encode_seed` 与 `decode_seed` 尚未在 `core/include/seedarc/solid_archive.hpp` 中公开。GUI 不包含任何 `core/solid/*` 内部头文件，也不硬编码任何 Seed 映射修订的位宽、配方数量或索引公式；全部策略解析与内存估算通过 `tiers()`、`find_tier()`、`constrain_tier()`、`resolve_recipe()`、`recipe_pack_memory()` 与 `recipe_decode_memory()` 完成，并支持直接输入规范配方文本或 `0xSeed`。界面已为 8 项精细参数双向编辑器预留入口，待核心库公开相关 API 后再接入。
- **解压内容复检**：`ExtractOptions::recheck_contents` 默认开启（`true`），可在「设置」页按需关闭（对应 CLI `--no-recheck`，写出前仍会校验全部解码字节的 CRC32C，仅跳过写盘后的二次读回校验），浏览页运行参数摘要实时反映该开关状态。
- **安全与无残留**：不覆盖已有 `.sarc` 输出文件，解压目标必须为尚不存在的新目录；高膨胀归档（`expansion_is_suspicious`）写出前弹出非阻断确认框（同时允许点击底栏取消，若已超 `max_output_bytes` 则直接交由核心库拒绝）；取消或关闭窗口时异步等待工作线程安全退出并清理暂存文件。

## 环境、Qt 版本与许可

- **工具链**：Windows x64，MSVC（Visual Studio 18 2026，C++23，`/W4 /permissive- /Zc:__cplusplus /utf-8`）。
- **Qt 版本**：Qt `6.12.0` `msvc2022_64`（通过环境变量 `SEEDARC_QT_ROOT` 传入，不硬编码本机路径）。
- **使用的 Qt 模块**：
  - `Qt6::Core`
  - `Qt6::Gui`
  - `Qt6::Widgets`
  - `Qt6::Test`（仅在 `BUILD_TESTING=ON` 且非 fuzz 构建时用于 `gui/tests/`；`seedarc_gui_tests` 与 `seedarc_gui_models_tests` 仅链接 `seedarc_gui_core` 与 `Qt6::Test`，不依赖 `Qt6::Widgets`）
- **许可说明**：
  - SeedArc 本体采用 **GPL-3.0-or-later** 许可；
  - GUI 动态链接 Qt 6 开源版本（**LGPLv3 / GPL**），与 GPL-3.0-or-later 兼容。

## 构建与测试

GUI 默认关闭（`SEEDARC_BUILD_GUI=OFF`），不影响现有 CLI 与核心库构建及测试。使用预设构建前设置 `VCPKG_ROOT` 与 `SEEDARC_QT_ROOT`：

```powershell
# Set both to your own install locations (not recorded in the repository):
$env:VCPKG_ROOT = '<vcpkg root>'
$env:SEEDARC_QT_ROOT = '<Qt 6.12.0 msvc2022_64 root>'

# Release 构建与 GUI Qt Test（CTest：gui.controller、gui.models、gui.widgets、gui.app_window、gui.preview、gui.shell）
cmake --preset msvc-vs2026-gui-release
cmake --build --preset msvc-vs2026-gui-release --parallel
ctest --preset msvc-vs2026-gui-release -R "^gui\." --output-on-failure

# Debug 构建与 GUI Qt Test
cmake --preset msvc-vs2026-gui-debug
cmake --build --preset msvc-vs2026-gui-debug --parallel
ctest --preset msvc-vs2026-gui-debug -R "^gui\." --output-on-failure
```

## 本地运行时部署（不提交 DLL）

Qt 采用动态链接，仓库内不保存任何 Qt DLL、插件或安装包。本地运行 `seedarc_gui.exe` 前，仅在 `build/` 输出目录中执行 `windeployqt`：

```powershell
# Release 示例（仅部署到 build/ 目录下）
& "$env:SEEDARC_QT_ROOT\bin\windeployqt.exe" --release `
  --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler `
  --no-translations --no-network --no-svg `
  --skip-plugin-types generic,networkinformation,tls,iconengines,styles `
  build\msvc-vs2026-gui-release\gui\Release\seedarc_gui.exe
.\build\msvc-vs2026-gui-release\gui\Release\seedarc_gui.exe
```

只部署 `Qt6Core`、`Qt6Gui`、`Qt6Widgets`、`platforms/qwindows.dll` 与预览图片用的 `imageformats/{qjpeg,qgif,qico}.dll`。其余默认部署项都用不上：界面是纯 Widgets 光栅绘制（不需要 `opengl32sw` / D3D 编译器），图标由 `theme_icons.cpp` 代码绘制、应用图标在 `.rc` 里（不需要 SVG），样式固定为内置于 Qt6Widgets 的 Fusion（不需要 `styles` 插件），也不联网（触摸插件会连带拖入 Network / TLS）。以后若用到这些功能，要同时放开对应参数。

`dist/`（不入库）是给人试用的目录：把上面部署好的 `seedarc_gui.exe` 及其 Qt 文件，连同 `build\msvc-vs2026-gui-release\cli\Release\seedarc.exe` 一起复制进去，共 9 个文件（Qt 6.12.0）。换了部署参数后要实际启动 `dist\seedarc_gui.exe` 走一遍各页面。

Debug 构建可替换为 `--debug` 与 `build\msvc-vs2026-gui-debug\gui\Debug\seedarc_gui.exe`。

## 已知限制（不在 UI-1 / UI-1b / GUI-003 范围）

- 不包含文件树导出、按预算搜索 Seed（UI-2）与其他格式压缩包支持。
- 不包含 8 项参数双向 Seed 编辑器（待核心库公开字段查询 API 后启用）。
- 仅支持 Windows 构建与运行（Linux 侧仅提供 CLI）；右键菜单与 `.sarc` 关联由安装包登记（`installer/`，尚未发布），直接运行 exe 时没有；没有自动更新。
