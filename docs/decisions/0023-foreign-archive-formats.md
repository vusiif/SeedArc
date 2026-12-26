# ADR-0023：常规压缩格式经 7-Zip 源码子集接入

- 状态：**已接受（2026-12-19，用户"批准 ADR-0023，开始做解压"）**，已实施：FMT-001 第 ② 阶段（解压）、第 ③ 阶段（GUI 浏览与整包解压）与第 ④ 阶段（压缩）都已实现，之后又补上旧编码 zip 文件名与进度报告，解码内存上限、CLI 密码与列表进度，以及网络标记传递、可执行位、目录时间、总解码内存与压缩加密（FMT-002），带前缀的包（图种、自解压，FMT-003），以及 tar 的旧编码文件名与 cp437（FMT-004），见文末八节“实现记录”。属 **B 级**：引入新的随仓库第三方源码、新增公共 API 与 CLI / GUI 入口（AGENTS §3）。不改变 `.sarc` 格式 v1 和种子映射。
- 日期：2026-12-19
- 起草：主 Agent（Claude）
- 决定人：用户
- 依据：
  - 设计稿：[foreign-formats-r0](../../research/ideas/foreign-formats-r0.md)
  - 方向：[gui-feature-plan §2.6](../gui-feature-plan.md)
  - 源码审查：7-Zip 26.06 源码包，下载与核对见下文
- 用户已决定：
  - 2026-11-28："直接抄7z的应该就够了"；"RAR最后再考虑……解压可以支持，压缩肯定不能做"。
  - 2026-12-19：
    - "先做格式支持"；
    - 接入方式选"7-Zip 源码子集"；
    - 同意下载源码；
    - 链接与特殊文件选"跳过并列出"。
- 用户想法原稿复核（2026-12-19）：两份 SHA256 仍是 `368ad5b9…`、`550dd2ba…`，没有变化。

## 背景

用户要求 SeedArc 能解开、也能压缩常见的压缩包，闭源格式除外。

7-Zip 26.06 源码包：
- 来源：`7z2606-src.7z`，GitHub `ip7z/7zip` 的 26.06 发布页。
- 大小 1,554,409 B，SHA256 `e0364d39e8208557d939472c9a12d02ed1c12f45ca402e3b408bcaa63b36dd93`，与发布页登记的值一致。
- 用户 2026-12-19 同意下载。
- 解开前用 7-Zip 26.00 逐条列出 1,292 个条目：没有绝对路径、`..` 或链接。
- 只在 `research/local/` 里，不入库。

## 决定

### D1 接入方式

- 把 7-Zip 26.06 的一个源码子集随仓库编译，通过它自己的 `IInArchive` / `IOutArchive` 接口接入。
- 不调用 7z 命令行，不用 libarchive。
- 写盘一律经过我们自己的安全输出层。

### D2 编入的格式

- 以 7-Zip 自带的 `Bundles/Alone`（7za，194 个目标文件）为底，去掉控制台界面（`UI/Console`，32 个）。
- 编入：7z、zip、tar、gzip、bzip2、xz、zstd。zstd 只解压，7-Zip 不能写 zstd。
- 去掉：
  - CAB，连同它专用的 LZX / Quantum 解码器；
  - Split、`.lzma`。
- 不编入的：
  - RAR：`CPP/7zip/Compress/Rar*` 的 11 个文件带 unRAR 附加限制，按 `DOC/License.txt` 逐文件核对过；对应 7-Zip 的 `DISABLE_RAR`。
  - Format7zF 里的其余格式，比如 NTFS、UDF、WIM、ISO、SquashFS。近两年 CVE 最集中的就是这些处理器。
- 准确的文件清单在实现时确定，记录到 `third_party/7zip/UPSTREAM.md`。

### D3 第三方源码的存放

- `third_party/7zip/` 存放选中的 `CPP/`、`Asm/`（如果用到）文件、`DOC/License.txt`、`copying.txt` 和 `readme.txt`，按 [third_party 规范](../../third_party/README.md) 登记。
- 7-Zip 的 `C/` 目录与现有的 `third_party/lzma-sdk/C/` 是同一份上游代码：
  - 现有的 25 个文件里，22 个逐字节相同；
  - 其余 3 个正是本地打过补丁的 `LzFindMt.c`、`CpuArch.h`、`LzFindOpt.c`。
- 两份同名 C 函数链进同一个程序会冲突，所以 **只保留一份 C 源码**：把 7-Zip 子集需要的其余 C 文件补进 `third_party/lzma-sdk/C/`。
  - 版本相同，现有补丁照样适用；
  - 补完以后，现有的 LZMA2 编码输出必须不变，由金样本测试确认。
- 许可：
  - 编入的部分是 LGPL-2.1 或更新版本、BSD 3-clause（`C/ZstdDec.c`）、BSD 2-clause（`C/Xxh64.c`），以及 public domain 的 SDK 文件，都与本项目的 GPL-3.0-or-later 相容。
  - 分发的程序要附上这些许可声明。

### D4 模块与接口

- 新增 `core/foreign/`；7-Zip 的头文件只在这个适配层出现。
- 公开头文件 `core/include/seedarc/foreign_archive.hpp` 提供：识别、列出、按条目解压到新目录、从文件树创建。
- 上层拿不到 7-Zip 的类型、HRESULT 或 PROPVARIANT。
- 与 Qt 无关，Windows 与 Linux 都能编。
- 先用纯 C 版本的实现，不用汇编：Linux 上的汇编要用 asmc / UASM，Windows 要 ml64。要提速时另行测量、另行决定。

### D5 解压的安全规则

- 写盘只经 `SafeOutputDirectory`：新目录、暂存、核对后启用、失败清理、不覆盖。
- 条目名：
  - 拒绝绝对路径、盘符、`..`、空名；
  - Windows 上处理保留名、结尾的点和空格、`:`；
  - 只差大小写或 Unicode 规范化后重名的，视为冲突，整包拒绝；文件路径重复，或同一路径既是文件又是文件夹，也拒绝。
  - 名字完全相同的文件夹记录出现多次时合并成一个，后一条带修改时间的以它的时间为准（用户 2026-12-26“保持合并，改文档”，审查 REV-1226 的 B6）。文件夹记录没有内容，合并不会丢数据；拒绝会让一些正常的包解不开。
- **链接与特殊文件**：符号链接、硬链接、设备文件、FIFO、套接字一律不创建。跳过它们，其余文件照常解压，结果里列出跳过了哪些（用户 2026-12-19 选定）。
- 资源上限：
  - 总输出字节、条目数、单条目大小，默认值在实现时定；
  - 实际解出的字节超过条目声明的大小，算作错误；
  - 包里套的包不自动解开。
- 格式自带校验（CRC、xz 校验）的，必须核对，不一致就失败。
- Windows 上，源压缩包带 `Zone.Identifier`（来自网络标记）时，解出的文件也加上。
- 加密包：只在用户给了密码时尝试。密码不落盘、不进日志，用完清零。CLI 从终端读，不从参数读。
- 旧编码文件名（zip 里非 UTF-8 的名字）：用用户 `lolicon-toolbox` 里的编码猜测逻辑，照搬时按 third_party 规范登记。GUI 允许手动选编码。

### D6 压缩

- zip、7z、tar、gzip、bzip2、xz 用 7-Zip 的写入接口。
- tar.zst / .zst 用 7-Zip 写 tar，再接项目已有的 libzstd 流。
- 输入沿用 SeedArc 现有的枚举与安全读取。
- 各格式的压缩级别怎样对应五档，在实现第 ④ 阶段时另行提议（已提出，见“实现记录：第 ④ 阶段”）。

### D7 测试与验收

- 每种格式都要有负面样本：路径穿越、链接、解压炸弹、截断、校验错、超长名、重名，以及加密包给错密码。
- 每种格式一个 libFuzzer 目标；7-Zip 子集要在 ASan / UBSan / TSan 下跑。
- 正面样本和官方 7-Zip、GNU tar 逐文件对比。
- 现有的全量 CTest 和金样本保持通过，包括 D3 补进 C 文件之后。
- 跟进上游：每次升级 7-Zip，对照上游 `history.txt` 里的安全修复，重新核对文件清单与许可。

## 实现记录：第 ② 阶段（解压，2026-12-19）

按上文实施，以下几处与原文不同或需要补充，都没有降低安全规则：

- **D3 目录**：没有把 C 文件补进 `third_party/lzma-sdk/C/`，而是把整个目录改名为 `third_party/7zip/`（`git mv`），C 与 C++ 都放在里面，仍然只有一份 C 源码。打过补丁的 3 个文件原样保留；LZMA2 编码器的字节不变，金样本通过。清单 `sources.txt`、复制脚本 `vendor.py`、来源与哈希见 [UPSTREAM.md](../../third_party/7zip/UPSTREAM.md)。
- **D4 接口**：`detect_foreign_archive`、`list_foreign_archive`、`extract_foreign_archive`（`core/include/seedarc/foreign_archive.hpp`）。“从文件树创建”属第 ④ 阶段，尚未提供。CLI 的 `list` / `extract` 遇到外来格式时自动走这条路径；`extract` 对外来格式不接受选定路径、`--jobs`、`--memory-budget`，也还没有密码输入（库接口已有 `password`，从不保存或记录）。
- **D5 条目名**：
  - 开头的 `/` 去掉并给出警告，不拒绝（GNU tar 的做法）；`./`、空分量同样去掉。`..` 拒绝。
  - 名字只认 UTF-8：zip 与 tar 强制按 UTF-8 解读，7-Zip 用来转义非法字节的 U+EF80–U+EFFF 和 U+FFFD 都拒绝。旧代码页的 zip 名字（比如 GBK）当时拒绝；2026-12-20 已支持，见文末“旧编码文件名与进度”一节。
  - 名字先转 NFC，再走归档路径规则（ADR-0005）：保留名、尾随点和空格、单个分量超过 255 字节、超过 64 层都拒绝。
  - 完全重名的文件和只差大小写的名字都拒绝（`unsafe_path`），不取后一个覆盖前一个。名字完全相同的文件夹记录合并，见 D5（2026-12-26 更正：原文没有把文件夹除外，与实现不符）。
- **D5 资源上限**：默认最多 1 000 000 个条目；总输出字节默认不设上限（CLI 的 `--max-output` 可设）。单条目写出超过它在包里登记的大小算 `malformed_archive`；实测 7-Zip 的处理器会先在登记的大小处停下、再报 CRC 错，所以这条检查目前只是第二道防线。
- **D5 未做**：`Zone.Identifier` 的传递（`SafeOutputDirectory` 发布前会核对目录内容，不接受命名流，要先改安全输出层）；权限与可执行位；目录的修改时间。7z 的字典大小没有单独的内存上限（子集里没有处理器用 `IArchiveRequestMemoryUseCallback`），只受分配失败约束，已知限制（2026-12-20 已补上，见文末“解码内存上限、CLI 密码与列表进度”一节）。前三项和多线程解码的总内存也已在 2026-12-20 补上，见文末“标记传递、权限、目录时间、总内存与压缩加密”一节。
- **单流格式**：.gz / .bz2 / .xz / .zst 里不是 tar 时，解出一个文件，名字取压缩包文件名去掉最后一个扩展名（与 gunzip 相同），不用 gzip 头里记录的名字。
- **D7 fuzz**：一个 libFuzzer 目标 `foreign` 覆盖全部格式（格式由输入字节识别），不是每种格式一个；语料是两个空包加 `tests/foreign/fixtures` 的全部样本。
- **D7 对比**：样本由 `tests/foreign/make_fixtures.py`（Python 标准库，可逐字节重现）和官方 7-Zip 26.00（7z 与加密 zip / 7z，命令见 `tests/foreign/README.md`）生成；早先的手工样本由 GNU tar、gzip、bzip2、xz 生成，与 7z / zip 解出的文件逐个核对哈希和时间，一致。

## 实现记录：第 ③ 阶段（GUI 浏览与整包解压，2026-12-20）

GUI 交互按“不在本 ADR 内”的约定在实现时提议，内容如下：

- **打开**：浏览页的打开对话框、拖放、`--open` 都接受 .sarc 与 zip / 7z / tar / gz / bz2 / xz / zst / rar（含 .tgz 等合写后缀）。打开时先按文件内容识别格式（`detect_foreign_archive`），不看扩展名；识别为外来格式就走 `list_foreign_archive`，否则仍按 SeedArc 归档打开。
- **列表**：外来条目换算成现有文件表的数据（`ArchiveListing`），目录进目录树，链接与特殊项不进表、只计数。表中路径去掉空分量与 `.`，并转 NFC，与解压写出的名字一致。没有登记大小或时间的条目显示为 0 与空白；“节省空间”卡在有条目大小未知时显示 —。
- **只读**：外来归档只提供“全部解压”。解压所选、校验、删除、追加、整理都隐藏并在处理函数里再拦一次；代、帧、别名三列隐藏。另有一张“其他程序的归档”卡，写格式（如 `tar · gzip`）、条目数，并说明整包解压与路径规则。
- **解压**：沿用现有的“新目标目录”对话框和安全输出层，不覆盖已有文件。“输出上限”与“落盘校验”两项设置会传给外来格式；线程数和内存预算不适用。没有进度条（库接口不报告进度；2026-12-20 已补上，见文末），可以取消。
- **密码**：不预先询问。打开或解压返回“需要密码”或“密码不正确”（`foreign_password_needed` / `foreign_wrong_password`，现为公共常量）时才弹密码框；输错会再问，取消则按失败报告，并写明是缺密码还是密码不对。密码只存在内存里，只用于当前打开的这个包，打开别的包或关闭窗口时清零；工作线程转成 UTF-8 后，用完即清零。头部加密的包（7z `-mhe`、RAR `-hp`）列表就要密码，所以 `list_foreign_archive` 新增带 `password` 的重载。错误的 ZipCrypto 密码可能表现为 CRC 错（`integrity_error`），这种情况不会再次弹框，只报失败。
- **未做**：D5 写的“GUI 允许手动选编码”未做，旧代码页名字仍整包拒绝（2026-12-20 已补上，见文末）；单个条目的选择解压、外来归档的校验命令都没有提供。
- **测试**：`gui.controller` 新增两项（zip / 7z / tar.gz / rar 的列表与解压；头部加密、内容加密、错误密码与路径穿越），`gui.widgets` 新增一项（外来归档的只读界面，以及再打开 .sarc 后恢复）。实际窗口里核对过 7z 的列表，以及 RAR 的密码框、重试与取消。

## 实现记录：第 ④ 阶段（压缩，2026-12-20）

按 D6 实施。级别映射由本阶段提出（Agent 自定，B 级，记录于此；用户可改）：

| 档位 | 7z / zip / gz / bz2 / xz（7-Zip 的 `-mx`） | zst（libzstd 级别） |
| --- | --- | --- |
| smallest | 9 | 19 |
| smaller | 7 | 15 |
| medium（默认） | 5 | 9 |
| faster | 3 | 6 |
| fastest | 1 | 3 |

纯 tar 不压缩，级别记 0。映射只是“档位 → 一个整数”，不进任何归档，以后改它不影响已写出的包；对外接口是 `foreign_level`。

- **接口**：`create_foreign_archive(inputs, output, ForeignCreateOptions, stop)`，另有 `foreign_format_for_name`（由输出名推断格式，取最长的匹配后缀，`.tgz` 等合写后缀也认）、`parse_foreign_format`、`foreign_format_label`、`foreign_level`。`ForeignLayers` 增加了 `operator==`。可写：zip、7z、tar，tar.gz / tar.bz2 / tar.xz / tar.zst，以及单个文件的 gz / bz2 / xz / zst。**RAR 永远不写**（`unsupported_feature`）；其余组合（如 zip 里套 tar）是 `invalid_argument`。
- **输入**：与 `compress` 共用 `list_input`：同一套枚举与上限（`max_files`），输入里有链接时同样拒绝（ADR-0004），也同样把输出文件本身排除在外，多个输入时同样做路径冲突检查。只给一个目录时，归档里放的是目录的内容（与 `compress` 一致）。读每个文件时核对大小，读完再核对一次没有被改动，变了就失败，不写出伪装成功的包。单流格式（gz 等）必须恰好一个文件，给目录或多个文件时提示改用 tar.gz 等。
- **条目**：文件与全部目录（含空目录）都写入，按归档路径排序，目录在其内容之前；目录也带修改时间（`Listing` 新增 `directory_times`，SeedArc 归档不用它）。权限固定为文件 0644、目录 0755（tar 的模式、zip 的外部属性高 16 位），不记录属主；Windows 属性只写目录 / 普通文件两种。名字一律 UTF-8：zip 设 `cu`（UTF-8 标志），tar 用 pax 格式。时间：7z、tar 是 UTC 的 100 ns / 秒精度；zip 的 DOS 时间是本地时间、2 秒精度（7-Zip 的做法），此外不写 NTFS 扩展字段。gz 头里不写文件名，只写修改时间。
- **写出**：经安全输出层（`begin_output`）写临时文件，成功后不替换地改名；失败、取消都删除临时文件，不覆盖已有文件。zip 在顺序流模式下写（带数据描述符，不回写）；7z 需要回写开头 32 字节的签名头，用 `SafeOutputFile` 的前缀预留（`reserve_prefix` / `write_prefix`）实现，其余部分仍是顺序写；tar.* 用 7-Zip 的 `CStreamBinder` 管道：一个线程写 tar，主线程压缩，压缩或 tar 任一方失败都会让另一方停下。tar.zst / .zst 由项目已有的 libzstd 写（带校验和，大小已知时写入帧头），7-Zip 的 zstd 处理器只能读。
- **线程**：`threads`（CLI `--jobs`，GUI 的打包线程数）传给 7-Zip 的 `mt`，不设时用 7-Zip 的默认（全部逻辑核）。实测（约 20 MB 输入）：相同输入、选项与线程数时各格式逐字节相同；zip、7z、gz、bz2 在 1 和 4 线程下也相同，xz 不同（多线程时分块）。7z 在这个大小下相同，输入超过一个 LZMA2 块时预计也会随线程数变化（未实测）。zstd 单线程。外来格式不在格式 v1 的“跨环境逐字节相同”承诺之内。
- **不做**：不加密（库和 CLI 都没有密码参数；2026-12-20 已为 zip / 7z 补上，见文末 FMT-002 一节）；不写 `Zone.Identifier`、ACL、扩展属性；不写链接（输入里的链接按上文拒绝）；不提供进度回调（2026-12-20 已补上，见下一节）。
- **第三方源码**：未新增文件。tar 写入方新增本地补丁 `0005-tar-pax-utf8-path.diff`：名字含非 ASCII 字符时也写一条 pax `path` 记录。未打补丁时，Windows 自带的 `tar.exe`（bsdtar）按本地代码页读 ustar 字段，中文名解成乱码；补丁后 Windows tar、GNU tar、7-Zip 都读对。来源与哈希见 [UPSTREAM.md](../../third_party/7zip/UPSTREAM.md)。
- **CLI**：`compress` 新增 `--format`（`sarc`、`zip`、`7z`、`tar`、`tar.gz`、`tar.bz2`、`tar.xz`、`tar.zst`、`gz`、`bz2`、`xz`、`zst`；也认 `tgz` 等别名）。不给 `--format` 时按输出名推断，`.sarc` 或认不出的名字仍写 SeedArc 归档；`--format sarc` 可以在任何名字下写 SeedArc 归档。外来格式只用 `--tier`、`--jobs`、`--max-files`；`--recipe`、约束、`--exact-times`、`--memory-budget` 给了就报用法错误。输出两行：`compressed: N files, M directories, X bytes -> Y bytes` 与 `format: zip (level 5, tier medium)`。
- **GUI**：打包页在输出路径下新增“格式”下拉框（SeedArc 归档与上面 11 种，没有 RAR）。换格式时输出名的扩展名随之替换；手动输入带扩展名的路径时自动选中对应格式。下拉框下方提示档位对应的级别，并说明不记录 Seed、约束与内存预算等只用于 SeedArc 归档；自定义配方或 Seed 时提示改选档位并拒绝开始；单流格式在清单不是恰好一个文件时拒绝开始。结果卡与状态栏写格式与级别，不写 Seed。
- **测试**：
  - `foreign.archives`：7 种多文件格式各写一遍再解出并逐字节比较，计数、检测、确定性（同线程数写两遍）与不覆盖已有文件；4 种单流格式；四个档位 × 7z / tar.zst；级别与名字解析；RAR、zip 套 tar、未知档位、缺失输入、取消、0 线程都拒绝且不留输出与临时文件。
  - `cli.foreign`：按输出名推断（zip、`.tzst`）、`--format 7z` 写到 `.bin`、单文件 gz、`--format sarc`，以及几种拒绝。
  - `gui.controller`：经 `OperationRunner` 写 zip / 7z / tar.gz / tar.zst 再解出；自定义配方与目录进 .gz 都拒绝。`gui.widgets`：格式下拉框改扩展名、输入的扩展名选中格式、没有 RAR。
  - 交叉核对（本机临时目录，含中文名、`é`、空目录、30 万字节随机文件）：官方 7-Zip（Windows 7za 与 WSL 7-Zip 26.00）、Windows `tar.exe`、`Expand-Archive`、GNU tar、Info-ZIP `unzip`（含 `-t`）、gzip / bzip2 / xz 的 `-t` 与解压，全部逐文件一致；GNU tar 与 unzip 列出的权限是 0644 / 0755。
  - 实际窗口里看过打包页的新下拉框；下拉框的选择没能经 UI 自动化驱动（Qt 的无障碍接口不支持改选），这部分由 `gui.widgets` 的离屏测试覆盖。

## 实现记录：旧编码文件名与进度（2026-12-20）

用户 2026-12-20：“先做 GBK zip 文件名和外来格式的进度条吧”。

- **D5 旧编码文件名（只对 zip）**：
  - 取原始字节：zip 处理器新增本地补丁 `0006-zip-raw-legacy-name.diff`，多出属性 `kpidUserDefined + 0x5341`。名字没有 UTF-8 标志、也没有有效的 Info-ZIP Unicode Path 字段时，它给出存储的原始字节。原因是 7-Zip 自己解这类名字时，Windows 上按本机 OEM 代码页，Linux 上按 UTF-8 加转义，两边结果不同；而且转义区和真实的 U+EF80..U+EFFF 分不开（例如 GBK 字节串中可以出现 `EE BE BF`，它也是合法的 UTF-8，解出 U+EFBF，正落在转义区）。有 Unicode 标记的名字仍由 7-Zip 照旧解出。
  - 解码：`core/foreign/name_encoding.cpp` 用 unicode.org 的 Microsoft 代码页表（CP936 GBK、CP950 Big5、CP932 Shift-JIS、CP949 EUC-KR，[third_party/unicode-codepages](../../third_party/unicode-codepages/UPSTREAM.md)，Unicode License V3，用户同意下载）在 SeedArc 内解码，不依赖操作系统，Windows 与 Linux 结果相同。严格解码：表里没有的字节不替换、不做 best fit。逐对核对过，与 Windows `MultiByteToWideChar` 一致。
  - 猜测：整个包统一用一种编码。如果这类名字全是合法 UTF-8，就按 UTF-8 读。否则在四个代码页里，先选解码失败的名字最少的；同样少时，选打分最高的。打分规则从用户的乱码修复工具（lolicon-toolbox `CandidateScorer`，GPL-3.0，同一作者）改写为不依赖 Qt 的 C++（异常字符、生僻字、脚本惩罚、按长度归一，以及偏向简体中文的先验）。没有复制源码文件，所以 `third_party/` 里没有它的副本；出处写在源文件头和 unicode-codepages 的 UPSTREAM.md 里。这与 D5 原文“照搬时按 third_party 规范登记”不同：实际是重写，不是照搬。
  - 解码后，`\` 也当作分隔符（与 7-Zip 给出的名字一致），然后照常走 D5 的路径规则。GBK 的第二个字节可以是 0x5C：例如 `乗` 的字节是 `81 5C`，这个字节不会被拆成分隔符，fixture 里有这个例子。
  - 选错编码时：解不开的名字在列表里显示 U+FFFD，解压时整包拒绝（`unsafe_path`，消息写明按哪种编码没解开，并提示换一种）；不会半解压。tar 和 7z 里的非 UTF-8 名字仍按原规则拒绝。cp437 等西文代码页不在候选里，`cp437.zip` 照旧拒绝。（tar 与 cp437 已由 FMT-004 支持，见后文。）
  - 接口：`ForeignNameEncoding`（automatic / utf8 / gbk / big5 / shift_jis / euc_kr），以及 `foreign_name_encoding_label`、`parse_foreign_name_encoding`。新增 `ForeignListOptions{limits, password, name_encoding}` 和对应的 `list_foreign_archive` 重载，原有两个重载保留。`ForeignExtractOptions::name_encoding`。`ForeignListing` 与 `ForeignExtractSummary` 新增 `legacy_names`：包里有不是纯 ASCII 的这类名字时，记录实际用的编码。
  - CLI：`list` / `extract` 新增 `--name-encoding auto|utf-8|gbk|big5|shift_jis|euc-kr`（也认 `cp936`、`sjis` 等别名），只对外来格式有效。用了旧编码时，在汇总行后多打一行 `names not marked as Unicode read as gbk (guessed; --name-encoding chooses)`。
  - GUI：浏览页的“其他程序的归档”卡新增“文件名编码”下拉框，只在包里有这类名字时（或用户改过之后）显示。第一项写“自动（猜测为 GBK）”；改选后用新编码重新列出，“全部解压”也用同一编码。换打开别的包时回到自动。解压结果的详情里写用了哪种编码。
- **进度**（`ProgressCallback`，与 SeedArc 操作同一套规则：按阶段从 0 到 total，单调，节流，回调抛异常只停止报告）：
  - 解压：先是 decoding 阶段，计数是写出的文件字节，total 是包里登记的普通文件大小之和（链接、目录不计）。压缩流（.gz、.tar.xz 等）不登记内容大小，改为计数读过的包文件字节，total 是包文件的大小。之后在 `recheck_contents` 开启时是 checking 阶段：逐个文件重读，计数是重读的字节。7-Zip 和 unrarun 两条路径都在公共的写出函数里计数，**unrarun 不需要新接口**。
  - 压缩：先是 preparing 阶段（列出输入，total 为 0），再是 encoding 阶段（计数是读过的输入文件字节，total 是列出的文件大小之和；7-Zip 的多个编码线程可能同时报告，由报告器加锁）。
  - 列表（浏览）仍不报告进度。大的 .tar.xz 需要整个解压一遍才能列出，这时只有“处理中”，可以取消。（压缩流的列表进度已补上，见下一节。）
  - GUI：`OperationRunner` 把这些报告转给底栏，显示方式与 SeedArc 的解压和打包相同。CLI 本来就不显示进度，这次也没有加。
- **测试**：
  - 新 fixture（`make_fixtures.py`，存储方式、无 UTF-8 标志；用 7-Zip 按对应代码页列出核对过）：`gbk.zip`（含目录和 `乗`）、`big5.zip`、`sjis.zip`、`euckr.zip`、`utf8-noflag.zip`、`izunicode.zip`（GBK 字节加 Unicode Path 字段）。重新生成后，原有 fixture 全部逐字节不变。
  - `foreign.archives`：四种代码页和无标志 UTF-8 都猜对，Unicode Path 字段优先；GBK 包解出的整棵树正确；按 Shift-JIS 列出时有 U+FFFD，解压被拒绝且没有留下任何东西；指定编码时不再猜；标签往返正确。进度部分：zip / 7z / tar / tar.xz / rar / gz / gbk.zip 的阶段顺序、单调性与 total；关闭复核时没有 checking 阶段；回调抛异常时解压照常完成；zip / 7z / tar.zst / tar.gz 压缩时的 preparing → encoding。
  - `cli.foreign`：猜测提示行、GBK 名解出、`--name-encoding big5`、按 shift_jis 解压被拒绝、未知编码与用在 `verify` 上都是用法错误。`unicode.codepages_current`：已提交的码表与 `source/` 一致。
  - `gui.controller`：外来解压的阶段为 decoding → checking，外来压缩为 preparing → encoding，`foreignLegacyNames`（自动 / 指定编码的列表、按 GBK 解出、按 Shift-JIS 拒绝且无残留）。`gui.widgets`：下拉框对 tree.zip 隐藏，对 gbk.zip 显示“自动（猜测为 GBK）”，改选后发出重新列出的信号。实际窗口里看过 gbk.zip 的浏览页。
  - 体积：MSVC Release 的 `seedarc.exe` 从 2 741 248 B 增至 2 951 680 B（主要是四张码表，约 194 KB）。
## 实现记录：解码内存上限、CLI 密码与列表进度（2026-12-20）

用户 2026-12-20："先补外来格式缺口"。

- **D5 解码内存上限**：
  - 问题：LZMA / LZMA2（7z、zip、xz）、zstd、PPMd 的解码器按包里声明的字典、窗口或模型大小分配内存，声明值最大可到 4 GiB（zstd 在 64 位上更大），原先只受分配失败约束。官方 7-Zip 遇到声明 4 GiB 字典的 xz 会照常申请 4 GiB。7-Zip 自带的 `SetMemLimit` 只用于多线程调度，不拒绝大字典。
  - 做法：7-Zip 新增本地补丁 `0007-capped-decoder-alloc.diff`，把这些解码器（`CPP/7zip/Compress/` 下的 `LzmaDecoder`、`Lzma2Decoder`、`XzDecoder`、`ZstdDecoder`、`PpmdDecoder`、`PpmdZip` 的解码部分，以及 `XzHandler` 的解码器）的分配器换成 SeedArc 的限额分配器（`core/foreign/decoder_alloc.cpp`，编进 `seedarc_7zip`）。单次分配超过 `ForeignLimits::max_dictionary_bytes`（默认 1 GiB，与 RAR 共用一个上限）再加 4 KiB 余量就拒绝。余量让恰好 1 GiB 的字典仍能通过：LZMA 在声明值上另加 128 字节。编码器、C 目录、配方的 SDK 编码器和 .sarc 的 liblzma 解码都不经过这里。
  - 报错：限额拒绝后，解码器各自报"内存不足"，xz 解码器甚至报成数据错误。所以只要这次读取中有过拒绝（取消除外），就统一报 `resource_limit`："the archive needs N bytes of decoder memory (dictionary, window or model); the limit is M bytes"。整包失败，不留输出。
  - 限额对整个进程生效，每次读取开始时设置（最后一次为准）。GUI 和 CLI 都用默认值，所以并发时没有差别；以后要给不同读取设不同上限，再改成按读取区分。
  - 没有覆盖：总内存（多线程 LZMA2 / xz 解码时每个线程各分配一份，只限制单次分配）；zip 的 PPMd（模型最大 256 MiB，在上限之下）；Deflate、BZip2 的固定小缓冲。
  - 实测：`bigdict.xz`（数据正常、块头声明 4 GiB 字典）在默认上限下被拒绝，官方 7-Zip 26.00 照常解开；声明恰好 1 GiB 的同一数据能解开，2 GiB、3 GiB、4 GiB 被拒绝。
- **CLI 密码**（D5 的"CLI 从终端读，不从参数读"）：
  - `list` / `extract` 遇到"需要密码"且标准输入是终端时，在终端提示 `password: `，关闭回显。输错会说 `wrong password` 再问，最多问三次。Windows 用 `ReadConsoleW` 读，Linux 关掉 termios 的 `ECHO` 后轮询读取，读的过程中按 Ctrl+C 能取消。
  - `--password-stdin`：读标准输入的第一行作为密码（给脚本用，测试也靠它），只试一次。它只用于外来格式的 `list` / `extract`，用在别处报用法错误。
  - 标准输入不是终端、又没给 `--password-stdin` 时照旧失败，消息后面附上提示。
  - 密码从不出现在参数和日志里；用完、换下一次尝试前都会清零。
  - `tests/check_cli.cmake` 的 `expect_cli` 现在总把标准输入接到文件，测试不会停在提示上等输入。
- **列表进度**：压缩流（.gz、.tar.xz 等）要整个解开才能列出，现在列表时也报 decoding 进度（计数是读过的包字节，total 是包的大小）。zip、7z、RAR 只读头部，不报告。`ForeignListOptions::on_progress`。GUI 浏览大的 .tar.xz 时，底栏显示“读取归档…”和进度条。
- **测试**：
  - `foreign.archives`：`bigdict.xz` 被拒绝且没有残留；上限高于声明值时不按上限报错；1 字节上限下 tree.7z、tree.tar.xz、tree.tar.zst、single.txt.xz 都被拒绝，换回默认上限后都能解开；列出 tree.tar.xz / tree.tar.zst / single.txt.gz 时有 decoding 进度，列出 tree.7z 时没有。
  - `cli.foreign`：用 `--password-stdin` 解开或列出 enc-aes.zip、enc-zipcrypto.zip、enc-headers.7z（头部加密）、enc.rar；错误密码、空输入、用在 `verify` 上；无终端时的提示文字。
  - `gui.controller`：浏览 tree.tar.gz 时有进度，浏览 zip / 7z / rar 时没有。
  - 新 fixture `bigdict.xz` 由 `make_fixtures.py` 生成（`xz_dict_prop`：改块头的字典字节并重算块头 CRC）；用 Python 的 liblzma 核对过，改后的数据仍能解开。
  - 终端提示本身没有自动化测试：测试里没有终端。
  - 平台：MSVC 2026 Release 完整 CTest 46/46；WSL GCC Release 44/44；Clang ASan+UBSan 44/44、0 报告；TSan 跑 `foreign` 相关的 3 项各 10 次，0 报告；均 0 warning。

## 实现记录：标记传递、权限、目录时间、总内存与压缩加密（FMT-002，2026-12-20）

用户 2026-12-20："补外来格式缺口"，四项全选：Zone.Identifier 传递、权限与可执行位与目录时间、压缩时加密、多线程解码的总内存上限。

- **Zone.Identifier（Windows）**：
  - 包文件带 `Zone.Identifier` 流（从网上下载的“网络标记”）时，解出的每个文件都得到一份逐字节相同的副本，与资源管理器相同；目录不加。`ForeignExtractOptions::propagate_zone_identifier`，默认开；`ForeignExtractSummary::zone_identifier` 报告是否传递了。CLI 在汇总后多打一行 `mark of the web: ...`。
  - 包的流存在但读不了（拒绝访问、共享冲突、读错误）或超过 64 KiB 时，改给 `[ZoneTransfer] ZoneId=3`（互联网区域），不让文件漏掉标记。没有流、或文件系统不支持流时，不加标记。
  - 安全输出层：`SafeOutputFile::set_zone_identifier`（1 字节到 64 KiB，否则 `invalid_argument`），提交时在临时文件上用相对句柄的 NT 打开创建 `:Zone.Identifier` 流再写入，然后才改名。发布前的核对从“不许有命名流”改为“只许有 `::$DATA`，以及要求时一个大小与内容都完全相同的 `:Zone.Identifier:$DATA`”；多了、少了、改了都报 `integrity_error`。流以 `FILE_SHARE_DELETE` 打开：临时文件的句柄带 DELETE 访问，不共享删除时 NTFS 拒绝打开它的命名流（实测 `STATUS_SHARING_VIOLATION`）。
  - Linux 没有这个概念，选项被忽略；在 Linux 上要求流会报 `unsupported_feature`。
- **权限与可执行位**：
  - 列表新增 `ForeignEntry::posix_mode`：tar 总有；zip 和 7z 在 Unix 上做的包有（7-Zip 的 `kpidPosixAttrib`，或属性高 16 位加 0x8000 标志）；RAR 没有（unrarun 丢弃了 host OS，`headers.cpp:302`），所以 RAR 不恢复可执行位。
  - Linux：记录的模式里**属主**有执行位（0100）时，文件得到 0700，否则照旧 0600。组与其他人的位、setuid / setgid / sticky、只读、属主和组一律不恢复：解出的树在发布前一直是只有属主能访问的私有树（ADR-0023 D5 原有做法），核对时按“预期 0700 或 0600”精确比较。目录仍为 0700。Windows：可执行位无意义，忽略；Windows 属性（只读、隐藏）也不恢复。
- **目录时间**：目录条目的修改时间在发布前、核对之前由深到浅设置（Windows 用 `SetFileInformationByHandle` 只改 LastWriteTime，Linux 用目录句柄 `futimens`），设置时不再往里写东西，所以不会被后面的写入改掉。tar、7z、zip、RAR 都适用。新接口 `SafeOutputDirectory::set_modified_time`。
- **总解码内存**：
  - `ForeignLimits::max_decoder_memory_bytes`，默认 2 GiB：同一时刻所有解码器持有的内存之和。
  - 两层：读取时把它作为 7-Zip 的 `memuse` 属性告诉 7z、zip、xz 处理器（与 `cp` 放在同一次 `SetProperties` 里，因为每次调用都会重置属性），多线程的 LZMA2 / xz 解码器据此少开线程；限额分配器同时按进程累计已分配的字节（加锁的地址→大小表），超过总额的那次分配被拒绝，报 `resource_limit`，消息说明是“同时持有”的上限。
  - 同一进程里并发的读取共用这个总额，所以两个并发解压可能比单独跑更早被拒。
  - 声明 4 GiB 字典的 `bigdict.xz` 现在单独调高字典上限也不够，还要调高总额（原测试相应修改）。
- **压缩加密**（第 ④ 阶段原写“不加密”）：
  - `ForeignCreateOptions::password`（UTF-8，非空，从不存储或记录）与 `encrypt_names`；`ForeignCreateSummary::encrypted`、`names_encrypted`。
  - 只有 zip 和 7z 能加密，其他格式 `invalid_argument`。都用 AES-256：zip 走 WinZip AES（7-Zip 属性 `em=AES256`，不用 ZipCrypto），文件名、大小、时间仍可见；7z 加密数据，`encrypt_names`（属性 `he=on`）时连列表也加密。
  - zip 的密码只能是可打印 ASCII、最多 99 个字符：7-Zip 的 zip 写入端只接受这样的密码（非 ASCII 在不同程序里会按不同代码页换算成不同的密钥），提前拒绝并说明，中文密码请用 7z。
  - 密码经 `ICryptoGetTextPassword2` 交给处理器，宽字符副本用后清零。
  - CLI：`compress --encrypt` 在终端无回显地问两次（必须一致，空密码重问，最多三轮），或 `--password-stdin` 读第一行；`--encrypt-names` 只用于 7z；用在其他格式、SeedArc 归档、其他命令上都是用法错误。
  - GUI：打包页选 zip / 7z 时出现“加密”勾选框（7z 再多一个“同时加密文件名”）；开始时弹框输入两次密码，zip 在框里先检查 ASCII 规则；密码只放在这次请求里，用完清零（Qt 的释放内存不清零，与浏览页的密码一样是尽力而为）。
- **错误密码的报告**：7z 的列表加密时，用错密码打开会因校验和不符失败；现在只要打开时交出了密码而打开失败，就报 `foreign_wrong_password`（与 7-Zip 的“密码错误？”相同），CLI 和 GUI 因而会重新询问。原先报“not a valid 7z archive”。7z 只加密内容时没有密码校验，错误密码仍表现为“data error in an encrypted file (wrong password?)”（`malformed_archive`），这一点不变。
- **测试**：
  - `foreign.archives`：加密 zip / 7z / 7z 加密名字各写一次，检查汇总、无密码列表（zip、7z 可列出且条目标为加密；7z 加密名字时无密码不能列出）、无密码与错误密码解压被拒且无残留、正确密码解出原树；八种非法组合被拒且无残留。目录时间（tree.tar、tree.7z、tree.rar）；手写的 ustar（0755 与 0644 两个文件）列出模式，Linux 上检查 0700 / 0600；1 字节总额下 tree.7z、tree.tar.xz、tree.tar.zst、single.txt.xz 被拒并说明是总额，64 MiB 下都能解开；4 线程写出的 6 MiB xz 在 24 MiB 总额下能解开（只说明能解开，没有直接验证线程数确实减少）；Windows 上带标记的 tree.zip 解出的三个文件都带相同的流、目录不带，关闭选项时都不带，无标记的包不带。
  - `filesystem.safe_output`（Windows）：空的与超过 64 KiB 的标记被拒；带标记的文件按标记核对通过；没要求标记时有流、标记内容不同、要求标记却没有，都报 `integrity_error`；目录时间设置后可读回。
  - `cli.foreign`：`--encrypt --password-stdin` 写出 zip 与 7z（加密名字），用 `--password-stdin` 解回原树；无密码时列出 7z、解压 zip 都要密码；各种用法错误。
  - `gui.controller`：经 `OperationRunner` 写出加密 zip 与 7z（加密名字），无密码时报需要密码，有密码时解回原树。
  - 终端两次输入和 GUI 的密码框没有自动化测试。
  - 平台：MSVC 2026 Release 完整 CTest 46/46；WSL GCC Release 44/44；Clang ASan+UBSan 44/44、0 报告；TSan 跑 `foreign` 与 `safe_output` 相关的 4 项各 10 次，0 报告；均 0 warning。Windows 上 `filesystem.safe_output` 有一次以 0xC0000409 退出，之后单独连跑 10 次、完整 CTest 一次都通过，没能复现，原因未查明（已在 FMT-003 查明，见下节）。

## 实现记录：带前缀的包（图种、自解压，FMT-003，2026-12-21）

用户 2026-12-21："4得保留，我是图种用户，你把这个限死了图种怎么玩？"。此前的决定是“只认偏移 0 的签名，带前缀 / SFX 的包故意不照 7-Zip 做”（理由：往文件中间找签名，会把许多碰巧含有归档字节的文件当成归档）。现改为支持，规则如下，误认的顾虑靠头部校验与“不搜 SeedArc 归档”来压低。

- **顺序**：先看偏移 0（原有识别，不变）；不是任何已知格式时，再找文件里更靠后的包（`core/foreign/embedded.*` 的 `find_embedded`，不含 7-Zip / unrarun 头文件，可单独测试）：
  - **zip**：从文件末尾的 64 KiB + 22 字节里倒着找中央目录结束记录，记录必须正好结束在文件末尾（注释长度对得上）。由中央目录的实际位置减去记录里的偏移，得到包的第一个字节；那里必须是本地文件头（空包则是结束记录本身）。zip64 经定位器与 zip64 结束记录换算。分卷 zip（盘号非 0）不认。前缀多大都可以，只读末尾与几个头。偏移相对文件开头的 zip（`zip -A` 调整过的自解压包，算出的起点是 0）不认。
  - **7z、RAR 5、更老的 RAR**：在前 `ForeignLimits::max_prefix_bytes`（默认 1 GiB）字节里按 1 MiB 一块顺序扫签名，取第一个通过头部校验的：7z 起始头的 CRC 正确、版本主号为 0、指向的尾部头在文件之内；RAR 5 主头的 CRC 正确且类型为 1；老 RAR 在标记后紧跟主头（类型 0x73）。老 RAR 照旧报 `unsupported_feature`。扫描每块检查一次取消。
  - **SeedArc 归档不搜**：文件以 `SEEDARC1`（或研究格式的魔数）开头时直接认定不是外来格式，因为它的内容里可能正好存着别的包。
  - tar 与 gzip / bzip2 / xz / zstd 不在前缀后面找（没有可靠的头部校验，图种也不这么用）。
- **读取**：找到的起点之前的字节不属于包。7-Zip 的处理器看到的是从起点开始的视图（`FileInStream::start_at`：偏移、大小、读取都从起点算），所以处理器仍按“偏移 0、`max_start` 为 0”打开，和普通的包完全一样。RAR 经 unrarun 的流接口读同样的视图（`OffsetStream`），不用它自己的 SFX 扫描，以免图片里更早的一段像签名的字节被它拿去；代价是这样读的 RAR 不打开分卷的其余部分。
- **报告**：`ForeignListing::archive_offset` 与 `ForeignExtractSummary::archive_offset` 给出包前面的字节数（普通包为 0）；解压时 `warnings` 多一条 “the archive starts at byte N: what comes before it was not extracted”。CLI `list` 多打一行 “the archive starts at byte N (an image or other data comes before it)”，`extract` 照常打出警告；帮助文字说明了这一点。GUI 浏览页的压缩率只按包自身的字节算；拖放不再看扩展名，任何文件都可以拖进来，由内容决定（不是归档的文件照旧报错）。
- **测试**（`foreign.archives` 的 `embedded_tests`）：一张带诱饵的“图片”（本地文件头、CRC 错误的 7z 签名、没有主头的 RAR 5 与 RAR 4 签名），后面分别接 tree.zip、tree.7z、tree.rar：都识别对、列表条目与单独的包相同且 `archive_offset` 等于图片大小、解出原树并给出警告；扫描上限设为图片大小减 1 时 7z、RAR 找不到而 zip 照常找到。本程序写出的 zip 接在 PNG 后能解开。只有诱饵的图片不是归档；`SEEDARC1` 开头、后面带 7z 的文件不被认成 7z；图片后接真实 RAR 4 开头被识别为 rar、解压报 `unsupported_feature` 且无残留。CLI 手动核对过 jpg + 7z 的 `list` 与 `extract`。
- **顺带查明 `filesystem.safe_output` 的 0xC0000409**：是测试的收尾，不是库。测试目录里偶尔短暂多出一个文件（实测为 `PREFIXED.tmp` 与 `.SEEDARC-<hex>.TMP.tmp`：测试刚写出的 `prefixed` 与临时文件的名字转成大写再加 `.tmp`，本程序不起这样的名字；几十毫秒后自行消失），或已删除的目录仍处于“删除待定”、查询时拒绝访问。推测是本机杀毒软件（卡巴斯基 avp 在运行）扫描刚写出的文件所致，没有直接证实。测试最后的 `fs::remove(output)` 因目录非空抛出异常，未捕获，`terminate` 以 0xC0000409 结束。连跑 400 次约 1% 出现。测试改为带 `error_code`、最多等 2 秒重试的删除，失败时列出残留而不抛出；“已发布目录按身份删除”的检查同样等删除待定结束。之后连跑 800 次全部通过。
- **TreeFiles::append 双重 CRC、activeRemove* 未清空**：交接文档列的这两个小问题在 `918dcd6`（SLIM-001/002）里已经修好（`core/solid/input_source.hpp` 先核对头部 CRC 再接着算剩余部分；`main_window.cpp` 在取消与失败时清空），本次只更正文档。
- **平台**：MSVC 2026 Release 完整 CTest 46/46（250 s，`-j 4`）；WSL GCC Release 44/44；Clang ASan+UBSan 44/44、0 报告；TSan 跑 `foreign` 与 `safe_output` 相关的 4 项各 10 次，0 报告；均 0 warning。`filesystem.safe_output` 本机连跑 800 次全过。GUI 拖放图种没有手动试。

## 实现记录：tar 的旧编码文件名与 cp437（FMT-004，2026-12-21）

用户 2026-12-21：“第5项按建议可以，我没有对应的老压缩包”。所以下面都用合成的包验证，没有真实的老包。

- **tar**：不是来自 pax `path` 记录的名字，与 zip 里没标 Unicode 的名字同样处理。原始字节由 7-Zip 补丁 0008 给出。全部是合法 UTF-8 时按原来的方式读，也不报告编码（`legacy_names` 不设），正常的 tar 行为不变。pax `path` 按规范是 UTF-8，不参与猜测。
- **压缩的 tar**（.tar.gz、.tar.xz 等）边解边读，看到第一个名字时还不知道后面的名字：
  - 列表：先收集名字的字节，读完后统一猜、统一解码。
  - 解压：遇到第一个不是 UTF-8 的名字就停下并清掉暂存目录，列一遍得出编码，再按这个编码从头解压。只有这种包会多解码最多两遍，进度的 decoding 阶段也会从头再来一次；指定了 `--name-encoding` 时一遍完成。名字全是 UTF-8 的包没有额外开销。
- **cp437**：加入 `ForeignNameEncoding`（追加在末尾）、CLI（`cp437`，别名 `ibm437`）和 GUI 下拉框。它给每个字节都定了字符，永远不会解码失败，不能和四个 CJK 代码页比分数。自动猜测只在两个条件都满足时选它：
  - 每个名字里的高位字节都是西文重音字母，且所在的词像西文：词长至少三个字母（或只有重音字母自己）；全小写、全大写或首字母大写；两个重音字母相连只允许 `éé` 或后接 `ß`；`ñ` 后面必须是元音；重音字母后不紧跟 `\`、`[` 这类可能是双字节后半的符号；
  - CJK 的最佳猜测仍有名字解不开，或读出来没有任何两个相邻的非 ASCII 字符。
  - 实测（最坏情形：整个包只有一个短名字；手写词表套 10 种文件名形式，不是真实语料）：四种 CJK 编码共 1 510 个名字，原来猜对 1 090 个，加入 cp437 后 1 087 个，少的 3 个是 `人abc.txt`、`新ABC.txt`、`山ABC.txt`（Shift-JIS，字节与 `Élabc` 这类写法相同）；cp437 的 500 个猜对 373 个，没猜对的多是人为拼接的形式（`KölnABC`），也有 `élève`、`où` 这样的真词。规则的第一版会多丢 34 个 CJK 名字，因此收紧成现在这样。
  - 同一次测量还看到旧问题：只有一个韩文词的名字（`한국어.txt`）按 GBK 读也全是常用字，加上偏向简体中文的先验，会猜成 GBK（250 个全错，改动前后一样）；名字里有空格或 `/` 连接的多个韩文词时能猜对。本次没有改，需要时手选 euc-kr。
  - 局限：很短的名字本来就有歧义，偏向 CJK。含制表符号、希腊字母的 cp437 名字不会自动选中；这些情况要手动指定。cp850、windows-1252 等其他西文代码页没有加。
  - 码表写在 `core/foreign/name_encoding.cpp`，与 Windows `MultiByteToWideChar(437)` 逐项比较，128 项全部一致。
- **混合编码的包 v1 不做，留到 v2**（用户 2026-12-21：“太少见了，而且那是我的toolbox的特色功能……我们更多是压缩解压软件，而不是乱码修复工具”；随后：“乱码问题留到v2吧，v2我打算功能做花哨一些”）：整个包仍只用一种编码；逐个名字猜编码、修复已经乱码的名字v1 里都交给用户的 lolicon-toolbox；v2 要做时从它的 `ZipArchiveRecovery` / `FilenameRecovery` 参考。
- **7z**：不做。7z 的名字按格式总是 UTF-16。RAR 5 / 7 的名字总是 UTF-8。
- **行为变化**：`cp437.zip`（`caf\x82.txt`）从拒绝变为解出 `café.txt`；非 UTF-8 名字的 tar 从拒绝变为按猜测的编码解出。解不开的名字仍整包拒绝。
- **测试**：`foreign.archives` 的 `legacy_tar_tests`，18 组名字（cp437 5 组、Shift-JIS 6 组、Big5 3 组、GBK 2 组、EUC-KR 与 UTF-8 各 1 组），每组都从 .tar 和 .tar.gz 各读一次，核对编码、列表和解出的文件；指定 cp437 读 GBK 名字照做；指定 UTF-8 时拒绝且无残留。`cli.foreign` 加了 `cp437.zip` 的猜测提示行。
- **平台**：MSVC 2026 Release 完整 CTest 46/46；WSL GCC Release 44/44；TSan 跑 `foreign` 与 `safe_output` 相关的 4 项各 10 次、0 报告；Clang ASan+UBSan 完整 44 项中 43 项通过，`codec.boundary` 在三套构建同时跑时撞上 60 秒上限（超时，不是断言或报告），随后单独重跑 9.86 秒通过，全程 0 报告。均 0 warning。`vendor.py --check` 0 处不同，补丁 0008 打在上游原文件上得到相同字节。

## 补充决定：只解选中的几个（GUI-006 的 D3，2026-12-22）

用户 2026-12-22 对 [界面重做计划](../gui-redesign-plan.md) 的 D1–D5 “都按推荐”，其中 D3 是“给核心加外来包只解选中的几个”。属 B 级：公共接口的兼容扩展，不动任何归档格式；不给 `paths` 时行为和以前一样。

- **接口**：`ForeignExtractOptions::paths`，空表示全部。每个路径是一个文件，或一个文件夹连同它下面的一切；写法就是列表给出的 `ForeignEntry::path`，开头的 `/`、空段、`.` 和 Unicode 组合形式不影响匹配。解出后保持包内路径。CLI 的 `extract <包> -o <目录> <路径>...` 现在对外来包也有效。
- **有一个路径找不到就整个拒绝**（`invalid_argument`，“not in the archive: …”），什么都不留下，与 `.sarc` 一致。
- **没选中的条目**不写、不进 `skipped`，也不因名字不安全而拒绝整个包：它们的名字从不用来建文件。选中的照旧全部检查。所以一个含 `../x` 的包，整包解压仍被拒，单独取其中的正常文件可以。
- **不恢复**没被直接选中的上级文件夹的修改时间。
- **解码代价**：`ForeignEntry::decode_bytes` 给出单独取一个文件要解码多少字节，界面据此决定要不要自动预览。
  - zip、tar：文件自己。
  - 7z、RAR：固实块里它之前的都要解。7-Zip 只解到需要的那一项；RAR 解完最后一个选中的就停。
  - 压缩的 tar（.tar.gz 等）：总是整个解完，因为流的校验和在末尾，提前停下就无法确认数据完好。
- **输出上限**（`max_output_bytes`）只算写出的字节。选了路径时，RAR 不再把跳过的前文算进 unrarun 的解码总量上限；解码仍可随时取消。
- **验证**：`foreign.archives` 的 `selection_tests`（10 种包各 6 种选法，与应有的子树逐字节比较；找不到的、空的、不是 UTF-8 的路径都拒绝且无残留；限额、旧编码名字、加密、`..`、重名）和 `decode_bytes_tests`；`cli.foreign`；模糊测试目标加了一条性质：整包能解开时，单取其中一个列出的文件也必须成功。平台与结果见 STATUS 的 GUI-006 行。

## 后果

- 好处：
  - 格式覆盖与 7-Zip 一致，7z 的全部编码与 AES 都有；
  - 攻击面只包括选中的格式；
  - 安全边界在我们手里。
- 代价：
  - 要维护一份自定义的 CMake 文件清单和本地补丁；
  - 7-Zip 的 COM 风格接口比较繁琐；
  - 程序体积会增大，接入后实测。
- RAR：本 ADR 不编入。以后要做时另写 ADR，许可要单独审查，可能做成可选的单独组件。草案见 [ADR-0024](0024-rar-extraction-unrarun.md)（经用户自己的 unrarun，2026-12-19 提议）。

## 不在本 ADR 内

- 具体的 CLI 命令名和 GUI 交互：实现第 ②、③ 阶段时提议。
- 五档到各格式压缩级别的映射（第 ④ 阶段已提出，见上；不进归档，可随时调整）。
- 汇编加速。
