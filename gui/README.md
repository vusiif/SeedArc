# SeedArc GUI

SeedArc 的桌面界面，基于 C++23 与 Qt 6 Widgets 实现，面向 Windows 平台。设计与决定见[界面重做计划](../docs/gui-redesign-plan.md)；1.0.0 的旧界面已在 2026-12-23 删除，最后一版在提交 `7695657`。所有压缩、解压、校验、列举、追加、整理、拼包、拆包、删文件与约束计算均仅通过公共头文件 `core/include/seedarc/solid_archive.hpp` 与 `core/include/seedarc/error.hpp` 调用 `SeedArc::core`，核心库与 Qt 完全解耦。

## 界面结构与核心能力

### 窗口

- **首页**：拖入文件，或打开、压缩、合并；下面是最近打开的压缩包，可以清空。
- **主窗口**：打开后的压缩包。列表、缩略图、空间图三种看法，旁边是预览；可以查找、双击打开、拖出、解压全部或所选。里层压缩包在同一个窗口里打开，只能看和解压。
- **修改**：打开着 `.sarc` 时，添加（按钮或拖入）、删除和重新压缩直接改这个包：先写好新包再替换，旧包进回收站，可以撤销（[ADR-0025](../docs/decisions/0025-change-open-archive.md)）。其他格式只能看和解压。
- **历史**：看、搜、解压以前每次添加之后的样子。
- **压缩、设置、重新压缩**是对话框，常用的在上面，Seed、配方和各项限制在“更多选项”里。
- **合并、拆分**各开一个窗口，写到新包，改动后自动检查。
- **右键菜单**的操作只开一个小窗口（`quick_window`）。

各文件管什么见 [HANDOFF 第 3 节](../HANDOFF.md)。

### 多输入压缩

- 支持单文件、多文件、单目录及文件与目录混合打包，支持按钮选择与直接拖放，底层调用 `pack_tree(std::span<const std::filesystem::path>, ...)`。
- 命名规则与核心库一致：
  - 仅选单个目录时，以其目录内容作为归档根；
  - 选单个文件或多个输入时，各自以自身名称归档（目录内容位于 `<目录名>/` 下）；
  - 符号链接与 Windows 重解析点（junction 等）会跳过；不区分大小写的顶层重名由核心库拒绝（`ErrorCode::invalid_argument`）。

### 默认设置与单次选择

- **默认与单次**：默认设置通过 `QSettings` 保存（Windows 上在用户注册表，指定路径时用 INI）；加载与保存都会检查每个值，不能用的不保存。压缩窗口从默认值开始，在里面改的只影响这一次；压缩程度例外，见下一条。要压缩的文件可以在压缩窗口里继续添加或移除，来自哪个文件夹都行。
- **压缩程度从哪里开始**（`level_habit.*`，可在设置里关掉）：存成 `.sarc` 时，双轴按已压缩文件的占比和用户上次挪到的位置来摆，不自动停在最快或最小；归档仍只由最后停的点决定。总共不到 1 MiB、不超过 500 个文件时，后台在每个点真打一遍，显示真实大小；更大的抽样试压一次（`fastest`），由它推算各点，写出比均衡大或小百分之几。习惯只存在本机，可以清空。设计见[默认位置](../research/ideas/default-offset-r0.md)。
- **物理分离**：
  - **决定种子与归档字节的压缩配置（`CompressionConfig`）**：档位（`tiers()`）、自定义配方文本或 `0xSeed`、显式约束（`fast-decode`、`max-extract`、`max-decode-memory`、`max-pack-memory`）与修改时间精度（`--exact-times`：1 ns vs 默认 100 ns）。
  - **不影响种子的运行配置与安全限额（`RuntimeConfig`）**：打包线程数（`auto` 或 1–16）、解压/校验线程数（`auto ≤ 8` 或 1–16）、内存预算（`--memory-budget`）、最大文件数（`max_files`）、解压输出字节上限（`max_output_bytes`）与解压落盘重读校验开关（`ExtractOptions::recheck_contents`，默认开启，关闭对应 CLI `--no-recheck`）。

### 外观与命令行参数

- 一套配色，浅色和深色，默认跟随系统；对比度由 `gui.app_window` 的 `paletteIsReadable` 检查。
- `--theme=<dark|light>`：只影响这一次启动，不写入设置。
- `--open=<压缩包>`：启动后直接打开。
- `gui.app_window` 测试设了环境变量 `SEEDARC_GUI_SHOTS=<目录>` 时，会把各个状态存成图片。
- 供资源管理器右键使用的快捷模式（SHELL-001，不建主窗口）：`--shell <compress-quick|compress-dialog|extract-quick|extract-dialog> --list <参数文件>`。参数文件为 UTF-8、每行一个绝对路径，必须直接放在 `%TEMP%\SeedArc\` 下，读完即删；输出重名时改成 `名字 (2)`，从不覆盖。样式与主窗口相同，`--theme` 可用。退出码：0 完成，1 失败或取消，2 参数有误。

## 架构边界与安全约束

- **公共头文件边界**：`Recipe`、`encode_seed` 与 `decode_seed` 尚未在 `core/include/seedarc/solid_archive.hpp` 中公开。GUI 不包含任何 `core/solid/*` 内部头文件，也不硬编码任何 Seed 映射修订的位宽、配方数量或索引公式；全部策略解析与内存估算通过 `tiers()`、`find_tier()`、`constrain_tier()`、`resolve_recipe()`、`recipe_pack_memory()` 与 `recipe_decode_memory()` 完成，并支持直接输入规范配方文本或 `0xSeed`。界面已为 8 项精细参数双向编辑器预留入口，待核心库公开相关 API 后再接入。
- **解压内容复检**：`ExtractOptions::recheck_contents` 默认开启（`true`），可在设置里关闭（对应 CLI `--no-recheck`，写出前仍会校验全部解码字节的 CRC32C，仅跳过写盘后的二次读回校验）。
- **安全与无残留**：不覆盖已有 `.sarc` 输出文件，解压目标必须为尚不存在的新目录；高膨胀归档（`expansion_is_suspicious`）写出前弹出非阻断确认框（若已超 `max_output_bytes` 则直接交由核心库拒绝）；取消或关闭窗口时异步等待工作线程安全退出并清理暂存文件。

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

# Release 构建与 GUI Qt Test（CTest：gui.controller、gui.models、gui.app_window、gui.preview、gui.shell）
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

`dist/`（不入库）是给人试用的目录：把上面部署好的 `seedarc_gui.exe` 及其 Qt 文件，连同 `build\msvc-vs2026-gui-release\cli\Release\seedarc.exe` 一起复制进去，共 9 个文件（Qt 6.12.0）。换了部署参数后要实际启动 `dist\seedarc_gui.exe` 走一遍各窗口。

Debug 构建可替换为 `--debug` 与 `build\msvc-vs2026-gui-debug\gui\Debug\seedarc_gui.exe`。

## 已知限制

- 不包含文件树导出和按预算搜索 Seed（UI-2）。
- 不包含 8 项参数双向 Seed 编辑器（待核心库公开字段查询 API 后启用）。
- 仅支持 Windows 构建与运行（Linux 侧仅提供 CLI）；右键菜单与 `.sarc` 关联由安装包登记（`installer/`，尚未发布），直接运行 exe 时没有；没有自动更新。
