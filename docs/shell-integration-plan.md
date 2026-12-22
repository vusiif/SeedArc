# 安装包与资源管理器集成：修改计划（草案）

> 状态：草案，2026-12-15，主 Agent（Claude）。第 5 节第 1 步（GUI 参数与小窗）、第 2 步（`shell/`）与第 3 步（`installer/`）已于 2026-12-22 实现并在沙盒里实测；第 4 步签名**未做**。实际登记写法以 `installer/seedarc.iss` 为准。
> 用户的决定见 [gui-feature-plan.md](gui-feature-plan.md) §5 第 4 问。
> 只针对 Windows，GUI 也只有 Windows 版（Linux 只做 CLI）。
> 2026-12-22：排为下一个任务（SHELL-001）。本计划写于外来格式支持之前；之后的变化、现有代码入口和待定问题见 [HANDOFF.md](../HANDOFF.md) 第 2～4 节。

## 1. 用户已定的范围

| 项 | 决定 |
| --- | --- |
| 安装方式 | Inno Setup。默认按当前用户安装，装到用户文件夹；安装时也可以选按机器安装（全局），装到 Program Files |
| 文件关联 | `.sarc` 关联到 SeedArc GUI，双击即在浏览页打开 |
| 右键菜单 | 只做经典菜单（用户用 Windows 10），不做 Windows 11 的新菜单 |
| 右键压缩 | 学 WinRAR，提供两项：①"直接压缩"，用 GUI 设置里的默认配置；②"压缩…"，先弹出一个小窗 |
| 右键解压 | 解压到与包同名的文件夹 |
| 重名 | 输出的包或文件夹已存在时自动改名：`名字 (2)`、`名字 (3)`…… |
| 多选 | 必须支持：选中多个文件或文件夹，右键一次压缩成一个包 |

## 2. 多选：为什么不能直接用命令行

经典菜单的动词如果写成 `"seedarc_gui.exe" ... "%1"`，资源管理器会**每选中一项就启动一次程序**。另外，默认的多选模型在选中超过 15 项时会把菜单项藏起来。即使把 `MultiSelectModel` 设成 `Player`，命令行动词也还是一项一个进程：选 1 000 个文件就起 1 000 个进程。

可选的做法：

| 方案 | 做法 | 评价 |
| --- | --- | --- |
| A. 单实例汇总 | 每个进程通过本地命名管道（`QLocalServer`）把路径交给第一个实例；第一个实例等最后一个路径到达后再过几百毫秒，凑齐后开压 | 改动小，但要靠时间窗口猜"一批"何时结束；选很多项时仍会起很多进程。**不推荐作主方案** |
| B. 进程外 `DropTarget`（推荐） | 在注册表里给动词登记一个 `DropTarget` 的 CLSID，由一个本地 COM 服务器 exe 实现 `IDropTarget`。资源管理器只调用**一次** `Drop`，在 `IDataObject` 里交出**全部**选中项 | 微软文档里的标准做法，一次拿全，没有时间窗口；COM 服务器跑在自己的进程里，不往资源管理器里注入 DLL；按用户安装时登记在 `HKCU\Software\Classes\CLSID`，不需要管理员权限 |
| C. 进程内外壳扩展 DLL（`IContextMenu`） | WinRAR、7-Zip 的老做法 | 要往资源管理器里加载我们的 DLL，一旦崩溃会连累资源管理器；还牵涉 32/64 位和更新时 DLL 被占用的问题。不做 |

**推荐 B**。COM 服务器可以是一个小的独立程序 `seedarc_shell.exe`（只用 Win32 和 COM，不依赖 Qt）。它收齐路径后，用一个参数文件把路径表交给 GUI 启动，这样就不受命令行约 32 KB 的长度限制。

## 3. 要改什么

### 3.1 新程序 `seedarc_shell.exe`（`shell/`，Windows 专用，不依赖 Qt）

- 一个本地 COM 服务器，同时实现 `IDropTarget` 和 `IClassFactory`。每个动词各登记一个 CLSID：直接压缩、压缩…、直接解压、解压到…（如需要）。
- 在 `Drop` 里从 `IDataObject` 取出 `CF_HDROP`，得到全部路径。然后：
  - 写一个临时参数文件：UTF-8 编码，每行一个路径，放在 `%TEMP%\SeedArc\`，文件名随机，只有当前用户能读；
  - 启动 `seedarc_gui.exe --shell <动作> --list <参数文件>`；
  - 立即返回，不让资源管理器等待。
- 不做任何压缩，也不碰用户的文件。出错时只弹一个原生的错误框。

### 3.2 GUI（`gui/`）

1. 新增命令行参数：
   - `--shell compress-quick|compress-dialog|extract-quick|extract-dialog`；
   - `--list <文件>`：读入后立刻删除这个参数文件，并拒绝不在 `%TEMP%\SeedArc\` 下的路径。
2. **直接压缩**：读取设置里的默认配置（档位、约束、线程数），不显示主窗口，只弹一个小进度窗，带取消按钮。输出位置与命名：
   - 选中单项：`<项名>.sarc`，放在它旁边；
   - 选中多项：`<所在文件夹名>.sarc`，放在这些项所在的文件夹里；
   - 已存在就自动改名为 `(2)`、`(3)`……。改名由 GUI 先挑好一个名字，再交给核心库写出。核心库仍然拒绝覆盖，所以哪怕刚好有人同时建了同名文件，也只会报错，不会盖掉。
3. **压缩…**：弹出一个小窗，复用现有的 `CompressionStrategyWidget` 和输出路径控件。默认值同"直接压缩"，可以改。
4. **直接解压**：解压到 `<包名>` 文件夹，重名时同样自动改名。只弹进度窗。包内若只有一个顶层文件夹，是否省掉一层，留作待定（WinRAR 有"智能解压"）。
5. 设置页新增"右键直接压缩的默认配置"一节。存放在 `QSettings`，按用户保存。
6. **多个请求同时到来**：每次右键都是一个独立的 GUI 进程，各自显示进度窗。不做排队，因为核心库本身已经按内存预算控制并行。
7. 测试（`gui/tests`）：
   - 参数文件的解析：UTF-8、中文、空行，以及不在临时目录下的路径要被拒绝；
   - 重名改名的规则；
   - 单项和多项的输出命名；
   - 直接压缩与直接解压的往返；
   - 中途取消后不留残余文件。

### 3.3 安装包（`installer/seedarc.iss`）

- `PrivilegesRequired=lowest`，加上 `PrivilegesRequiredOverridesAllowed=dialog`：默认按用户安装，装到 `{userpf}`；用户在对话框里选了全局，就装到 `{commonpf}`。注册表写入的位置随之切换：按用户写 `HKCU\Software\Classes`，全局写 `HKLM\Software\Classes`。
- 文件关联：
  - ProgID `SeedArc.Archive`，设置图标，`open` 动词调用 `seedarc_gui.exe --open "%1"`；
  - `ChangesAssociations=yes`，让资源管理器刷新关联；
  - 卸载时删掉我们写入的键；如果 `.sarc` 原来关联着别的程序，不去动它。
- 右键菜单：
  - `Directory\shell`、`*\shell`：两个压缩动词；
  - `SeedArc.Archive\shell`：解压动词；
  - 每个动词都写上 `MultiSelectModel=Player` 和 `DropTarget` 的 CLSID；
  - `seedarc_shell.exe` 登记为 `LocalServer32`。
- 安装的文件：
  - `seedarc.exe`、`seedarc_gui.exe`、`seedarc_shell.exe`；
  - 用 `windeployqt --release` 部署的 Qt；
  - VC 运行库：要么一起打包它的安装器，要么把 CRT 改成静态链接（需要另评估）；
  - 许可文本：SeedArc 的 GPL-3.0、Qt 的 LGPL-3.0、zstd、liblzma、LZMA SDK。
- CLI 是否加进 `PATH` 由用户勾选，默认不加。这会改用户的环境变量，所以必须让用户自己决定。

## 4. 权限与风险

- 打包、写 `.iss`、写 `shell/` 和 GUI 的代码，属于项目内的工作。
- **在用户机器上运行安装包、卸载、写注册表**，按 AGENTS.md 第 3 节属于 C 级操作：要么由用户自己运行，要么逐次征得授权。
- 测试安装最好放进 Windows 虚拟机或沙盒（Windows Sandbox 需要专业版及以上，用户的系统是 Windows 10 Pro for Workstations，可以用）。这样不会弄脏用户自己的注册表。
- 签名：见第 6 节。没有签名的安装包，第一次运行会被 SmartScreen 拦下。

## 5. 建议的顺序

1. GUI 的 `--shell` 和 `--list` 参数、自动改名规则、直接压缩与解压的小窗，以及测试。这一步可以先用命令行手动调用来验证。
2. `seedarc_shell.exe` 和 COM 登记。先在沙盒里用一个手写的 `.reg` 文件验证多选只调用一次。
3. Inno Setup 脚本，在沙盒里分别验证按用户安装、全局安装和卸载。
4. 签名（视第 6 节的选择而定）。

## 6. 签名的可选做法（事实待核，价格和资格以各家当前说明为准）

| 做法 | 说明 |
| --- | --- |
| 不签名 | 能用，但每个新版本第一次运行都会被 SmartScreen 拦，要点"仍要运行" |
| 自签名证书 | 只在导入了这张证书的机器上被信任，适合自用，对外分发无效 |
| 开源项目免费签名（如 SignPath Foundation） | 面向公开仓库、使用 OSI 许可的开源项目，通常要求在 CI 上构建 |
| 低价开源开发者证书（如 Certum Open Source） | 面向个人开源开发者，价格较低，证书放在智能卡或云端密钥里 |
| 微软的托管签名服务（Azure 上的 Trusted Signing） | 按月收费；个人开发者的资格受地区限制，要先核实是否覆盖用户所在地区 |
| 商业 OV / EV 证书 | 每年几百美元起，私钥必须放在硬件里。签名不会立刻消除 SmartScreen 提示，信誉要靠下载量慢慢积累 |
