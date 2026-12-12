# SeedArc GUI（UI-1）

SeedArc 首版轻量桌面界面（任务 `GUI-001`），基于 C++23 与 Qt 6 Widgets 实现，核心压缩/解压/校验/列举逻辑全部通过公共头文件 `core/include/seedarc/solid_archive.hpp` 与 `core/include/seedarc/error.hpp` 调用 `SeedArc::core`（核心库与 Qt 完全解耦）。

## 环境与 Qt 版本

- **工具链**：Windows x64，MSVC（Visual Studio 18 2026，与项目 `msvc-vs2026-*` 预设一致），C++23，`/W4 /permissive- /Zc:__cplusplus /utf-8`。
- **Qt 版本**：Qt 6.12.0 `msvc2022_64`（通过环境变量 `SEEDARC_QT_ROOT` 传入，不硬编码本机路径）。
- **使用的 Qt 模块**：
  - `Qt6::Core`
  - `Qt6::Gui`
  - `Qt6::Widgets`
  - `Qt6::Test`（仅在 `BUILD_TESTING=ON` 且非 fuzz 构建时用于 `gui/tests/`）

## 构建与测试

GUI 默认关闭（`SEEDARC_BUILD_GUI=OFF`），不影响现有 CLI 与核心库的构建和测试。使用预设开启 GUI 构建前，请先设置 `VCPKG_ROOT` 与 `SEEDARC_QT_ROOT`：

```powershell
$env:VCPKG_ROOT = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\vcpkg'
$env:SEEDARC_QT_ROOT = 'C:\Qt\6.12.0\msvc2022_64'

# Release 构建
cmake --preset msvc-vs2026-gui-release
cmake --build --preset msvc-vs2026-gui-release --target seedarc_gui --parallel

# Debug 构建与 Qt Test（CTest）
cmake --preset msvc-vs2026-gui-debug
cmake --build --preset msvc-vs2026-gui-debug --parallel
ctest --preset msvc-vs2026-gui-debug -R "^gui\." --output-on-failure
```

## 本地运行时部署（不提交 DLL）

Qt 以动态链接方式使用，仓库内不保存任何 Qt DLL、插件或安装包。本地运行编译出的 `seedarc_gui.exe` 时，请在 `build/` 输出目录中执行 `windeployqt`：

```powershell
# Release 示例（仅部署到 build/ 目录下）
& "$env:SEEDARC_QT_ROOT\bin\windeployqt.exe" --release build\msvc-vs2026-gui-release\gui\Release\seedarc_gui.exe
.\build\msvc-vs2026-gui-release\gui\Release\seedarc_gui.exe
```

Debug 构建可替换为 `--debug` 与 `build\msvc-vs2026-gui-debug\gui\Debug\seedarc_gui.exe`。

## 许可说明

- SeedArc 本体采用 **GPL-3.0-or-later** 许可。
- GUI 链接 Qt 6 开源版本（**LGPLv3 / GPL**），与 GPL-3.0-or-later 兼容。

## UI-1 功能范围与已知限制

### 已包含（基础五项）

1. **浏览与列表**：读取归档摘要（档位/配方、规范 Seed、格式版本、文件/空目录/别名数、代数、帧数、展开与归档大小及压缩比）与可排序、可按路径筛选的文件表。
2. **压缩目录**：选择源目录、输出 `.sarc` 路径（不覆盖已有文件）与来自 `seedarc::experimental::tiers()` 的压缩档位（默认 `medium`），完成后展示 `PackSummary`。
3. **安全解压**：支持全部解压与按表内选中项部分解压；目标目录必须为尚不存在的新目录（GUI 与核心库双重校验）；遇到可疑高膨胀率（`expansion_is_suspicious`）时弹窗确认，拒绝即取消。
4. **校验归档**：执行完整帧解码与文件 CRC32C 校验并显示 `VerifySummary`。
5. **后台执行、真实进度、取消与报错**：所有耗时操作均在后台线程执行，界面不卡顿；进度严格来自核心库进度回调（总量未知时显示不确定忙碌指示与已用时，不伪造百分比）；取消后清理临时目录并显示“已取消”（非失败）；错误按 `ErrorCode` 显示中文标题与核心库原始信息。

### UI-1 已知限制（不在本版范围）

- 不包含包内目录树/浏览器式导航。
- 不包含追加（append）、合并整理（consolidate）、拼包/拆包、Seed 调试界面与文件树导出。
- 不包含自定义约束高级参数面板、资源管理器右键菜单/文件关联（涉及系统注册表）、安装包、自动更新或主题定制。
- 解压与校验并发度默认采用 `std::clamp(hardware_concurrency, 1, 8)`，暂未提供 UI 线程数调节项。
