# GUI 首版（UI-1）任务说明：交给外部 Agent

- **日期**：2026-12-12。用户决定："先做基础五项就可以，然后我打算交给外部 agent，我们先专注于功能开发"。
- **任务 ID**：GUI-001（登记在 [STATUS.md](../STATUS.md) 的任务表）。
- **执行者**：外部 Agent；协调者（主会话）负责审查、合并和核心库改动。
- **对应计划**：[开发计划 UI-1](development-plan.md#ui-1按人工交互测试需要启动的轻量-qt-gui)；完整的产品功能清单见 [GUI 功能规划](gui-feature-plan.md)，本任务只做其中"基础五项"。

## 1. 开工前必读

1. [AGENTS.md](../AGENTS.md)：工作约定、权限分级、底线。全部适用。
2. [STATUS.md](../STATUS.md)：当前状态；开始、阻塞、完成时更新你自己的那一行。
3. [docs/users_idea/](users_idea/) 与 [用户思想汇总](user-vision.md)：按 AGENTS.md §1 第 5 条检查有无新增想法。
4. [架构](architecture.md)、[内存安全](memory-safety.md)、[开发环境](development.md)（Windows / MSVC 部分）。
5. 公共 API：[solid_archive.hpp](../core/include/seedarc/solid_archive.hpp)、[error.hpp](../core/include/seedarc/error.hpp)。**GUI 只通过这两个头文件调用核心库。**

## 2. 范围：基础五项

| # | 功能 | 调用 | 要点 |
| --- | --- | --- | --- |
| 1 | 压缩 | `find_tier` / `tiers()` → `PackOptions::recipe` → `pack_tree` | 选输入（文件和目录都可以、可多选、可拖放，多个输入用 `pack_tree` 的 `std::span<const std::filesystem::path>` 重载；命名规则见 `solid_archive.hpp` 里 `pack_tree` 的注释，同名输入由核心库拒绝）和输出 `.sarc` 路径；档位下拉框取自 `tiers()`，默认 `default_tier`（medium）；完成后显示 `PackSummary`（文件数、输入 / 归档字节、档位、线程数）。 |
| 2 | 解压 | `extract_archive(archive, new_directory, paths, ExtractOptions, stop)` | 目标目录必须不存在（核心库会拒绝已有目录，GUI 也要先提示）。用 `on_plan` 和 `expansion_is_suspicious` 在写出前提示可疑的膨胀，用户确认后才继续；拒绝就取消。`decode_jobs` / `write_jobs` 可先固定为与 CLI 默认 `auto` 相近的值（处理器线程数与 8 取小）。`recheck_contents`（2026-12-13 新增，默认 true）对应 CLI 的 `--no-recheck`，首版可以不做成界面选项，保持默认。 |
| 3 | 校验 | `verify_archive(archive, VerifyOptions, stop)` | 显示 `VerifySummary`；失败时显示错误。 |
| 4 | 列表 | `describe_archive` + `list_archive` | 摘要面板（档位 / 配方、Seed、文件数、代数、帧数、字节）；文件表（路径、大小、修改时间、代、帧数、是否别名），可排序。在表里选中若干项后"解压所选"传给第 2 项的 `paths`，属于可选加分项，不是必需。 |
| 5 | 取消与报错 | `std::stop_source` / `std::stop_token`；`Error{code, message}` | 每个长操作都能取消；`ErrorCode::cancelled` 显示为"已取消"，不算失败。其他错误按 `ErrorCode` 给出可读的标题，再附核心库的原始 `message`。 |

**不在本任务内**：包内浏览器式导航、追加 / 合并（append / consolidate）、拼包拆包、Seed 相关界面、导出文件树、其他格式、资源管理器右键菜单 / 文件关联（改注册表，系统级）、安装包、自动更新、主题定制。

## 3. 硬性约束

- **写入范围**：只新建 `gui/`（源码、资源、它自己的测试），以及在顶层 `CMakeLists.txt` 加一个默认关闭的开关 `option(SEEDARC_BUILD_GUI ...)` 和对应的 `add_subdirectory(gui)`。可以在 `CMakePresets.json` **追加**一个 GUI 预设，但不改已有预设。STATUS 只改你自己的任务行和交接条目。
- **不改**：`core/`、`cli/`、`tests/`、`fuzz/`、`research/`、`third_party/`、归档格式、种子映射、ADR。需要核心库新能力（见第 4 节）时，写进 STATUS 的阻塞说明交给协调者，不要自己改核心库。
- **核心库保持不依赖 Qt**（AGENTS.md §2）。Qt 类型不能出现在 `core/` 的任何头文件里。
- **不弱化安全**：不绕过核心库的检查，不自己写文件到输出位置，不覆盖用户文件；所有写盘都经核心库完成。
- **界面不能卡**：核心调用放到工作线程（`QThread` 或 `QtConcurrent`），结果通过信号回到界面线程。同一时间只允许一个长操作，或者为每个操作单独管理它的 `stop_source`。
- **不显示伪进度**（开发计划 UI-1）：百分比只能来自核心库的进度回调（第 4 节），不要按时间或文件数自己估算。回调给出总量为 0（不知道总量，例如压缩的“准备”阶段）时显示不确定进度（忙碌指示 + 已用时间）。
- **路径与中文**：Windows 上用 `QString::toStdWString()` → `std::filesystem::path`，不经过本地代码页；中文路径、文件名必须能压缩、解压、列表正确显示（用户要求中文支持）。
- **构建**：
  - C++23，MSVC（VS 2026，与 `msvc-vs2026-*` 预设相同的工具链），Qt 6 Widgets。
  - 本机已装 Qt 6.12.0 `msvc2022_64`。安装路径**不要写进提交的文件**：用环境变量（例如 `SEEDARC_QT_ROOT`）或用户自己的 `CMakeUserPresets.json` 传给 `CMAKE_PREFIX_PATH`。
  - GUI 目标沿用项目的警告设置（`seedarc_target_defaults`），**0 警告**。
  - `SEEDARC_BUILD_GUI=OFF` 时，现有构建和 CTest 完全不受影响。
- **依赖**：不新增 vcpkg 依赖或其他第三方库（B 级，需协调者同意）。Qt 不随仓库保存，动态链接；运行时部署只用 `windeployqt` 做本地运行，不做安装包。
- **许可**：项目是 GPL-3.0-or-later，使用 Qt 的开源许可（LGPLv3 / GPL）兼容；在 `gui/README.md` 里写明所用 Qt 版本和模块。
- **Git**：在自己的分支 `gui-ui1` 上工作，不推送到 `main`，不强制推送，不改写历史。不提交 `.in-tasks/`、`.sandbox-test/`、本机路径、凭据。提交信息写清改了什么；完成后交给协调者审查和合并。

## 4. 与核心库的接口约定

- 首版只用第 2 节列出的现有 API；`seedarc::experimental` 命名空间里的接口没有冻结，但本任务期间协调者不会无故改动它们。
- **进度**（已加入核心库，2026-12-12）：`PackOptions`、`ExtractOptions`、`VerifyOptions` 都有 `on_progress`（`ProgressCallback`，接收 `Progress{phase, done, total}`）；完整约定见 `core/include/seedarc/solid_archive.hpp` 里 `ProgressPhase` 和 `ProgressCallback` 的注释。接入要点：
  - 阶段依次是：压缩为 `preparing`（总量 0）→ `encoding` → `checking`；解压为 `decoding` → `checking`；校验只有 `decoding`。每个阶段从 `done = 0` 开始，完成时报 `done = total`。可以按阶段显示文字（“准备中 / 压缩中 / 检查中”），百分比只算当前阶段。
  - 回调**不在界面线程**上调用（可能是核心库的工作线程），一次只来一个。回调里只把数值交给界面（例如 `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` 或原子变量加定时器），不要在里面碰窗口部件，也不要阻塞或回调核心库。
  - 回调抛出的异常会被核心库吞掉，之后不再上报进度，操作本身继续。取消仍然只走 `std::stop_source`。
  - 上报频率已在核心库里限流（大约每 0.1% 或每 1 MiB 一次），界面不用再自己合并。
  - 控制层仍按“开始操作 / 取消 / 完成 / 失败”与窗口分离（例如 `OperationRunner`），进度是这一层多出的一个信号。
- **配方与 0xSeed**（已加入核心库，2026-12-13）：`resolve_recipe(text)` 接收规范配方文本或 `0x` Seed，返回 `ResolvedRecipe{recipe, recipe_seed, given_seed}`。它和 `pack_tree` 用同一套解析，结果与打包后 `PackSummary` 里的配方和 Seed 一致。
  - 切换档位时，把 `find_tier(name)->recipe` 交给它；有约束时，把 `constrain_tier(tier, constraints)->recipe` 交给它。得到的 `recipe_seed` 显示成 `0x` 加小写十六进制。
  - 用户在输入框里填的配方或 Seed 也交给它做实时规范化。`given_seed` 与 `recipe_seed` 不同，说明填的不是规范值，可以提示"规范值为 0x…"。返回 `invalid_argument` 就说明输入无效。
  - **GUI 里不要写任何映射公式或配方数量**（修订 4、修订 5 都不行），一律通过这个接口查询。
- 发现核心库的 bug 或缺口时：写最小复现，记进 STATUS 的阻塞说明，交给协调者。

## 5. 验收（UI-1）

必须实际运行，并在交接里写明命令和结果；没跑的明确写"未运行"及原因。

1. **往返**：通过 GUI 的控制层（不经过窗口点击也可以，但走的必须是 GUI 调用核心库的同一套代码）压缩一个含中文文件名、空目录、多层子目录的测试树，再解压，**逐字节**与源一致，修改时间按 100 ns 取整后一致。写成 `gui/tests/` 下的自动测试（Qt Test），接进 CTest（只在 `SEEDARC_BUILD_GUI=ON` 时注册）。
2. **报错显示**：
   - 输出冲突：输出 `.sarc` 已存在、解压目标目录已存在；
   - 坏包：用 `tests/golden/v1-bad/` 里的样例，列表、校验、解压都要显示错误，不崩溃、不写出东西。
3. **界面响应**：一个耗时至少几秒的压缩 / 解压期间，窗口能拖动、能点取消。手动检查即可，写明用的数据大小和观察结果。
4. **取消清理**：压缩、解压中途取消后，输出位置和暂存目录都没有残留（核心库保证这一点，GUI 要验证并显示"已取消"）。
5. **构建**：GUI 目标 0 警告；`SEEDARC_BUILD_GUI=OFF` 时现有全量 CTest 结果不变（至少跑 `cli.*`、`solid.archive`、`golden.*`）。

## 6. 交付物

- `gui/` 源码、`gui/README.md`（构建、运行、Qt 版本、已知限制）、`gui/tests/`。
- 顶层 `CMakeLists.txt` 的开关；可选的 GUI 预设。
- STATUS 的任务行与交接条目：做了什么、实际运行的命令和结果、没验证的、已知问题、需要协调者在核心库补的东西。
- 不做：截图以外的二进制产物进仓库（构建输出、Qt DLL、安装包都不提交）。
