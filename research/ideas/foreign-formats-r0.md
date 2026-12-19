# 常规压缩格式的解压与压缩：设计稿 r0

- 状态：**§5 的三项用户已于 2026-12-19 决定**：选方案 A，同意下载源码，链接与特殊文件"跳过并列出"。源码已下载并审查，结论写进 [ADR-0023](../../docs/decisions/0023-foreign-archive-formats.md)（提议）；下文"待核实"的几处以 ADR 为准：RAR 受限文件就是 `CPP/7zip/Compress/Rar*`，C 目录与 `third_party/lzma-sdk` 同源。还没写代码。
- 日期：2026-12-19，主 Agent（Claude）。
- 用户要求：
  - 2026-12-19："常规的压缩格式的解压支持，以及压缩支持（除了闭源的格式），这个也要提上日程了"；同日"先做格式支持"。
  - 2026-11-28："关于解压和压缩成其他格式的压缩包，直接抄7z的应该就够了"。
  - 2026-11-28："RAR最后再考虑，闭源格式没办法，解压可以支持，压缩肯定不能做"。
- 依据：[gui-feature-plan §2.6](../../docs/gui-feature-plan.md)。下文的事实取自 7-Zip 与 libarchive 官方页面（2026-12-19 读取：7-zip.org 的 license、history、download 页，GitHub `ip7z/7zip` 与 `libarchive/libarchive` 的发布页、README、wiki、安全页）。没有读源码，凡涉及源码结构的说法都标"待核实"。

## 1. 范围

| 格式 | 解压 | 压缩 | 说明 |
| --- | --- | --- | --- |
| zip | 是 | 是 | 含加密包的解压（用户给密码时） |
| 7z | 是 | 是 | |
| tar | 是 | 是 | 含 pax |
| .gz / .bz2 / .xz 单流，及 tar.gz / tar.bz2 / tar.xz | 是 | 是 | |
| .zst 与 tar.zst | 是 | 是 | 7-Zip 不能写 zstd，压缩走项目已有的 zstd，见 §3.3 |
| RAR（v4、v5） | 最后做 | **永不** | 先审许可 |

不在范围：ISO、WIM、VHD、NTFS 镜像、CAB、各种安装包和文件系统镜像。这些格式漏洞最多（§2.1），用户也没有要求；以后要加再单独评估。

本工作不碰 `.sarc`：格式 v1 与种子映射都不变。

## 2. 接入方式

### 2.1 事实

**7-Zip**
- 最新 26.06（2026-11-06）。源码包 `7z2606-src.7z`，放在 GitHub `ip7z/7zip` 的发布页，页面登记了 SHA256。
- 许可：
  - 大部分是 LGPL-2.1 或更新版本；
  - ZSTD、LZFSE 的解码代码是 BSD 3-clause，XXH64 是 BSD 2-clause；
  - RAR 解码引擎"参照 unRAR 源码开发"，附加限制是不得用来重建 RAR 压缩算法。
  - 官方没有点名受限的是哪些文件，待核实。
- 能写的格式：7z、zip、xz、gzip、bzip2、tar（22.00 起可写 pax）、WIM。
- zstd：24.01 起"能解开 ZSTD 压缩包"；页面没说能写。
- Linux / macOS：21.01 / 21.02 起有官方命令行版。源码里的 Linux 构建文件没看，待核实。
- 2024–2026 的安全修复：
  - 解压时的符号链接处理，三个 CVE（25.00、25.01）。
  - XZ 解码堆溢出，可远程执行代码（26.02，CVE-2026-14266）。
  - ZSTD 畸形包导致崩溃（24.07）。
  - NTFS、UDF、WIM、Ar、SquashFS、UEFI 处理器的越界读写，8 个 CVE（26.01）。
  - 解压时没传递"来自网络"标记（Mark-of-the-Web，26.03）。

**libarchive**
- 最新 3.8.11。BSD 式许可，少数文件另有许可。vcpkg 有现成的包。
- 能读：tar、pax、cpio、ISO9660、zip / zipx、ar、7z（含 zstd）、CAB、LHA、RAR 与 RAR5、XAR 等。
- 能写：tar、pax、cpio、ISO9660、zip（仅 store / deflate）、zipx、7z、XAR 等。
- 过滤器能读写 gzip、bzip2、zstd、xz、lz4 等。
- RAR 只读，"因 RAR 的专有地位有一些限制"。页面没说是否是独立实现，待核实。
- 7z 支持哪些编码（BCJ2、PPMd、AES）页面没逐项列出，待核实。zip 写入时能否加密，没写。
- 安全页列了 2 条 2026 年的公告，都是低危；各版本发布说明里还有不少内存安全修复。

### 2.2 方案对比

| | A. 7-Zip 源码子集随仓库编译 | B. libarchive（vcpkg） | C. 调用 7z 命令行 |
| --- | --- | --- | --- |
| 格式覆盖 | 最全；7z 的全部编码与 AES 都是作者自己的实现 | 7z 写入、zip 加密等较弱，待核实 | 最全 |
| 谁来写文件 | 我们：经 `IArchiveExtractCallback` 拿到数据流，自己写 | 我们：`archive_read_data_block` 拿数据 | **7-Zip**，安全边界不在我们手里 |
| 接口 | C++ 的 COM 风格接口，较繁琐 | 简单的 C 流式接口 | 进程与文本解析 |
| 构建 | 要自己写 CMake，列出选中的处理器和编码器文件（数量待核实） | vcpkg 一行 | 无 |
| 攻击面 | 只编进选中的格式；NTFS、UDF 等出事最多的处理器不编进来 | 默认编进全部格式，可在 vcpkg 特性或运行时只启用一部分 | 全部格式 |
| 许可 | LGPL-2.1+（与 GPL-3.0+ 相容）；RAR 部分不编入 | BSD，最宽松 | 分发 7z.exe |
| 与现有代码 | 已在用同一作者的 LZMA SDK（public domain），风格一致 | 新风格 | — |
| 维护 | 跟进上游要重新对照文件清单；本地补丁自己维护 | vcpkg 升级 | — |

**推荐 A**。
- 理由：
  - 这是用户定的方向；
  - 格式最全；
  - 可以只编进需要的格式，避开近两年 CVE 最集中的那些处理器；
  - 解压写盘全部经过我们自己的安全输出层。
- 代价：要自己维护一份 CMake 文件清单，接口也比 libarchive 繁琐。
- C 方案不采用：写盘不经过我们，7-Zip 恰恰在符号链接处理上出过 CVE。

## 3. 设计要点

### 3.1 模块边界

- 新模块 `core/foreign/`，公开头文件暂名 `core/include/seedarc/foreign_archive.hpp`，提供：打开 / 识别、列出条目、按条目解压到新目录、从文件树创建。
- 7-Zip 的头文件只在适配层出现，和 `core/codec/` 的规矩一样：上层拿不到第三方的类型和错误码。
- 源码放 `third_party/7zip/`：只保存选中的文件和许可证，按 [third_party 规范](../../third_party/README.md) 登记版本、SHA256、本地补丁。
- LZMA SDK 已经在 `third_party/lzma-sdk/`。7-Zip 源码里也带一份同版本的 `C/` 目录，要决定是共用还是各自一份，待核实后定。

### 3.2 解压的安全

外来压缩包一律当作不可信输入。

- **写盘**：只经 `SafeOutputDirectory`，沿用现有做法：新目录、暂存、核对后才启用、失败清理。
- **条目名**：
  - 拒绝绝对路径、盘符、`..`、空名；
  - Windows 上还要处理保留名（CON、NUL 等）、结尾的点和空格、`:`（备用数据流）；
  - 处理只差大小写的重名，以及 Unicode 规范化后重名。
  - 现有的 `archive_path` 规则能复用多少，写代码时逐条对照。
- **链接与特殊文件**：符号链接、硬链接、设备文件、FIFO 都不创建。是跳过并在结果里列出，还是整包拒收，**待用户定**（§5）。SeedArc 自己打包时一律拒收链接。
- **资源上限**：
  - 总输出字节、条目数、单条目大小；
  - 解压出的字节超过条目声明的大小时，当作错误；
  - 压缩比异常时按上限停下（解压炸弹）；
  - 包里套的包不自动解开。
- **校验**：格式自带 CRC 的（zip、7z、gz、xz）必须核对，不一致就失败。
- **"来自网络"标记（仅 Windows）**：如果源压缩包带 `Zone.Identifier`，解出的文件也加上。7-Zip 26.03 刚修过这个问题。
- **加密包**：只在用户给了密码时尝试。密码不落盘、不进日志、用完清零。CLI 从终端读密码，不从命令行参数读，避免进 shell 历史。
- **文件名编码**：zip 里非 UTF-8 的旧编码名，用用户 `lolicon-toolbox` 里的编码猜测逻辑，照搬进 `third_party/` 并登记。猜不准时让 GUI 能手动选编码。
- **测试**：
  - 每种格式都有负面样本：穿越、链接、炸弹、截断、CRC 错、超长名、重名；
  - 每种格式一个 libFuzzer 目标；
  - 7-Zip 源码在 ASan / UBSan / TSan 下跑。

### 3.3 压缩

- zip、7z、tar、gz、bz2、xz 用 7-Zip 的写入接口；参数按档位映射，比如 smallest 对应 7z 的 `-mx9`。具体映射另定。
- .zst 与 tar.zst：tar 由 7-Zip 写，zstd 用项目已有的 libzstd 包一层流。待核实这样接是否顺。
- 输入一侧沿用 SeedArc 现有的枚举与安全读取：拒收链接，读时核对文件没变。

### 3.4 入口

- CLI，候选写法：
  - `list` / `extract` 按文件头自动识别格式；
  - `compress` 加 `--format zip|7z|tar|tar.gz|tar.xz|tar.zst|…`。
  - 命令名最后定，属 B 级公共接口。
- GUI：浏览页能打开这些格式；打包页可以选输出格式。
- 右键菜单（安装包任务）以后可以复用这些入口。

## 4. 阶段与验收

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| ① 设计与审查（本稿） | 选方案；下载源码、核对文件清单与许可；写 ADR | 用户批准 ADR |
| ② 解压 | zip、7z、tar 族、gz / bz2 / xz / zst | 与 7-Zip 官方程序逐文件对比；负面样本全拒；每种格式短跑 fuzz；MSVC + GCC + sanitizer 全绿 |
| ③ 浏览 | CLI `list`、GUI 浏览页 | 大包列目录的内存和时间有上限 |
| ④ 压缩 | zip、7z、tar.* | 官方 7-Zip、Windows 资源管理器、GNU tar 都能解开，逐字节核对 |
| ⑤ RAR | 只解压 | 先审许可，可能做成可选的单独组件 |

## 4.1 RAR 的候选：libarchive 的读取器（用户 2026-12-19 提出，第 ⑤ 阶段再定）

依据：2026-12-19 读了 libarchive master 上 `archive_read_support_format_rar.c` 和 `archive_read_support_format_rar5.c` 的开头部分（各约三分之一，其余只看了工具生成的摘要），以及 `COPYING`。

- **许可**：
  - `rar.c`：Tim Kientzle（2003–2007）、Andres Mejia（2011），BSD 2-clause；
  - `rar5.c`：Grzegorz Antoniak（2018），BSD 2-clause；
  - `COPYING` 列出的例外文件里没有这两个；
  - 读到的部分里，没有提到 unRAR、RARLAB 或"不得用来开发 RAR 兼容压缩器"这类限制；
  - 文件里没说是不是对着格式规范独立写的。
- **功能缺口**：
  - 加密的 RAR 不支持。`rar.c` 原文报 "RAR encryption support unavailable"，rar5 据摘要也不支持。
  - 压缩条目不能随机定位，只能顺序解，这对我们的解压流程够用。
  - RAR5 实现了 DELTA、E8、E8E9、ARM 过滤器。
  - 以下几项只来自摘要，未核实：RAR4 的 VM 过滤器、固实包、RAR 1.5 / 2.x 老版本。
- **安全**：libarchive 2026-05 的公告 GHSA-6vpf-5947-22g5（`copy_from_lzss_window` 堆溢出）就出在 RAR 读取代码里，所以不管用谁的，RAR 都是要重点 fuzz 的地方。
- **接法**：
  - 这两个文件依赖 libarchive 自己的读取框架、PPMd、CRC、BLAKE2，不能单独抠出来；
  - 现实做法是经 vcpkg 引入 libarchive，运行时只启用 rar / rar5 两个读取器，接在同一个 `core/foreign/` 接口后面；
  - 这样等于多一套引擎，体积和维护要算进去。
- **与 7-Zip 的 RAR 代码比**：
  - 7-Zip 的 `Rar*` 带 unRAR 限制；
  - libarchive 没有这条限制，许可上更干净；
  - 代价是功能少，至少不支持加密包。

## 5. 要用户决定的事

1. **接入方式**：A（7-Zip 源码子集，推荐）还是 B（libarchive）。
2. **下载源码**：同意从 GitHub `ip7z/7zip` 发布页下载 `7z2606-src.7z`，核对页面登记的 SHA256 后在本地审查。下载前我会报上文件大小。
3. **链接与特殊文件**：跳过并列出（推荐，和 7-Zip、Windows 资源管理器的常见做法接近），还是整包拒收。
4. 本稿其余细节，在 ADR 里定。
