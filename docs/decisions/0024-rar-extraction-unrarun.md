# ADR-0024：RAR 解压经 unrarun 接入

- 状态：**已接受（2026-12-19，用户"Approve as recommended"，五项待定事项都按推荐）**，**已实施（2026-12-19，FMT-001 第 ⑤ 阶段，见文末实施记录）**。属 **B 级**：引入新的随仓库第三方源码、扩展公共枚举 `ForeignFormat`（AGENTS §3）。不改变 `.sarc` 格式 v1 和种子映射。
- 日期：2026-12-19
- 起草：主 Agent（Claude）
- 决定人：用户
- 依据：
  - [ADR-0023](0023-foreign-archive-formats.md)：外来格式经 7-Zip 子集接入，RAR 不编入，留给 FMT-001 第 ⑤ 阶段另写 ADR。
  - 设计稿：[foreign-formats-r0](../../research/ideas/foreign-formats-r0.md)（当时的 RAR 候选是 libarchive）。
  - unrarun 仓库 `https://github.com/vusiif/unrarun`，提交 `ff7dc21a89427329a84852490f0d89013fe9c5c3`（2026-12-19 本机克隆与远端一致、工作树干净）。
- 用户已决定：
  - 2026-11-28："RAR最后再考虑……解压可以支持，压缩肯定不能做"。
  - 2026-12-19：unrarun "是我自己参考开源的软件，独立于unrar做出来的，所以兼容我们的gpl协议"；要求起草本 ADR；同日批准，五项按推荐（见文末）。
- 用户想法原稿复核（2026-12-19）：两份 SHA256 仍是 `368ad5b9…`、`550dd2ba…`，没有变化，其中没有关于 RAR 的内容。

## 背景

- RAR 是闭源格式。官方 UnRAR 源码带附加限制（不得用来重建 RAR 压缩算法），与 GPL 不相容；7-Zip 的 `CPP/7zip/Compress/Rar*` 带同样的限制，ADR-0023 已决定永远不收。
- 原设计稿把 libarchive 当作 RAR 候选（BSD-2-Clause，RAR4 与 RAR5 只读）。代价是第二套归档框架、vcpkg 依赖或另一份大源码。
- unrarun 是用户自己的项目，2026-12-19 核对到的事实：
  - **许可**：`LICENSE` 是 GPL-3.0 全文，`NOTICE` 写明 GPL-3.0-or-later、原创实现、不含也不派生自 RARLAB UnRAR。参考过的项目及许可：rarchive（MIT）、rar-rs（BSD-2-Clause，部分取自 Apache-2.0 的 rars；它的 RAR5 解码器参考 libarchive，BSD-2-Clause）、rardecode（BSD-2-Clause），都与 GPL-3.0-or-later 相容。`src/`、`include/` 中搜不到 RARLAB、Roshal 或 UnRAR 的引用。**没有逐行比对**它与 UnRAR；独立实现以用户的说明和 `NOTICE` 为准。
  - **范围（v1）**：只解压；RAR5 与 RAR7（含 80 符号距离表）；store 与方法 1–5；DELTA / E8 / E8E9 / ARM 过滤器；固实；分卷（`.partN.rar`、`.rar/.r00`）；SFX 前缀扫描；AES-256 解密、加密头、`-oi` 文件副本。RAR 1.5–4.x 列为它的 v2，尚未实现。
  - **代码**：C++23，`CXX_EXTENSIONS OFF`；`src/` 加 `include/` 共 45 个文件、6 248 行；不抛异常（`std::expected` 风格的 `Result`），不开线程；没有外部运行时依赖（AES、SHA-256、BLAKE2sp 都是自带的可移植实现）。
  - **接口**：`Archive::open(path | SeekableStream, OpenOptions)`，`entries()`，`extract_stream(on_begin → Sink*, on_end)` 按归档顺序逐条交出字节（保留固实解码状态），`verify_password()`，`DecodeLimits`（字典、单条与总解压字节、条目数、卷数、头大小、SFX 扫描、KDF 轮数、过滤器块与数量、路径长度与深度），`cancel_flag`。
  - **验证现状**：它自己的 handoff 记录 Clang 三套预设（release、debug + `_GLIBCXX_ASSERTIONS`、trapping UBSan）0 警告，8 个测试套 47 个用例通过；**MSVC 尚未验证**，ASan、TSan、fuzz 没有记录。测试用的 RAR 样本来自 rarchive 的测试数据（rars 生成并经官方 UnRAR 核对，或 WinRAR 7.12 生成）。

## 决定

### D1 来源与存放

- 随仓库保存在 `third_party/unrarun/`，固定到一个提交（起点 `ff7dc21`），按 [third_party 规范](../../third_party/README.md) 写 `UPSTREAM.md`：来源、提交、文件清单与 SHA256、许可、本地修改。
- 只收 `include/`、`src/`（不含 `src/cli/`）、`CMakeLists.txt`、`LICENSE`、`NOTICE`。**不收**它的 `third_party/`（rar-rs、rarchive、rardecode 的参考源码）、`tests/`、`build/`、`.agents/`。
- 复制用一个小脚本（照 `third_party/7zip/vendor.py`），带 `--check`，核对本目录与指定提交逐字节一致。
- **不打本地补丁**：unrarun 归用户所有，问题先在 unrarun 修好、推送，再把固定提交前移。确实来不及时才临时打补丁，并在 `UPSTREAM.md` 登记。
- 备选：git submodule（克隆要多一步，与仓库现有做法不一致）；CMake `FetchContent`（配置时要联网，构建不可离线复现）；vcpkg 覆盖端口（多一套机制，库又只有我们一家用）。都不如直接随仓库保存。

### D2 构建

- 用它自己的 CMake：`add_subdirectory(third_party/unrarun EXCLUDE_FROM_ALL)`，事先把 `UNRARUN_BUILD_TESTS`、`UNRARUN_BUILD_CLI` 设为 OFF；`libseedarc` 私有链接 `unrarun::unrarun`，头文件按 SYSTEM 引入。
- 验收前必须在三套工具链上 0 警告：MSVC 2026（它的 `/W4 /permissive- /utf-8`）、GCC 15、Clang；sanitizer 构建要给它同样插桩（照 `fuzz/CMakeLists.txt` 对 7-Zip 的做法）。MSVC 是第一次编，发现的问题按 D1 回 unrarun 修。

### D3 接口

- 沿用 ADR-0023 的公开接口，不另开函数：`ForeignFormat` 加 `rar`，`foreign_format_name` 给 `"rar"`；`detect_foreign_archive`、`list_foreign_archive`、`extract_foreign_archive` 自动支持。
- 识别：偏移 0 处的 RAR5 签名 `52 61 72 21 1A 07 01 00`。偏移 0 处的 RAR4 签名 `52 61 72 21 1A 07 00` 也识别，但解压与列出时报 `unsupported_feature`（"RAR 4 and older are not supported yet"），等 unrarun v2。
- 适配层 `core/foreign/rar.{hpp,cpp}`：`Archive::open` 加 `extract_stream`，每条的 `Sink` 写进 ADR-0023 的 `OutputTree`。**不用** unrarun 的 `extract_all` 和它的路径检查：写盘只走 SeedArc 一套规则（`SafeOutputDirectory`、归档路径规则），两套规则不叠加，也不互相替代。
- 停止令牌经 `std::stop_callback` 置位 `cancel_flag`。修改时间取 `mtime_unix_seconds × 10⁹ + mtime_nanoseconds`，溢出时视为没有。
- 错误映射：

  | unrarun | SeedArc |
  | --- | --- |
  | `NotRarArchive`、`UnsupportedFormat`、`UnsupportedFeature` | `unsupported_feature` |
  | `CorruptHeader`、`CorruptData`、`UnexpectedEof` | `malformed_archive` |
  | `ChecksumMismatch` | `integrity_error` |
  | `PasswordRequired`、`WrongPassword` | `invalid_argument`（与 ADR-0023 相同的提示） |
  | `MissingVolume`、`IoError` | `io_error` |
  | `LimitExceeded` | `resource_limit` |
  | `InvalidPath` | `unsafe_path` |
  | `InvalidArgument` | `invalid_argument` |
  | `Cancelled` | `cancelled` |

### D4 解压的安全规则

ADR-0023 的 D5 与它的实现记录全部适用（新目录、暂存、核对后发布、失败回滚；名字只认严格 UTF-8、转 NFC、走归档路径规则；重名与只差大小写拒绝；链接跳过并列出；单条写出超过登记大小算错）。RAR 另有：

- **链接**：`is_link` 或带 `redirect_target` 的符号链接、硬链接、目录联接一律跳过并列出。`-oi` 文件副本是普通文件内容，由 unrarun 按目标条目解出后照常写出，计入字节上限。
- **资源上限**：`ForeignLimits.max_entries` → `max_entries`；`max_output_bytes` → `max_total_unpacked_bytes`；KDF 轮数沿用格式上限 2²⁴；其余沿用 unrarun 默认值。**字典上限**默认 1 GiB（用户按推荐决定），超过报 `resource_limit`，库接口可调。
- **分卷**：从任一卷打开时，unrarun 按命名规则在同一目录里只读打开其他卷，受 `max_volumes` 限制。缺卷报 `io_error`。
- **SFX**：`allow_sfx = false`，只认偏移 0，与 ADR-0023 对 zip 的处理一致（带前缀或自解压的包暂不支持）。
  - **2026-12-21 修订（FMT-003，用户要求支持图种）**：偏移 0 不是任何格式时，由 SeedArc 自己在前 1 GiB 里找 RAR 签名并校验主头 CRC（ADR-0023“带前缀的包”一节），再把从该处开始的文件视图交给 unrarun 的流接口；`allow_sfx` 仍为 `false`，不用 unrarun 自己的 SFX 扫描。这样读的 RAR 不打开分卷的其余部分。
- **密码**：`ForeignExtractOptions.password` 传给 `OpenOptions.password`，不保存、不记录；加密头的包没有密码时列不出来（与 7z `-mhe` 相同）。校验和（CRC32 / BLAKE2sp）始终核对。

### D5 压缩

- 永远不做 RAR 压缩（用户 2026-11-28）。unrarun 本身也只解压。

### D6 测试与验收

- **样本**：开源工具写不了 RAR，样本分两类：
  1. 结构与名字类（`..`、绝对路径、重名、大小写冲突、保留名、链接记录、截断、校验错）：在 `tests/foreign/make_fixtures.py` 里加一个只写 store 条目的最小 RAR5 写入器（RAR5 头格式公开，头 CRC32 简单），逐字节可重现；它只为测试，不进产品。
  2. 压缩、固实、加密、分卷类：从 rarchive 的测试数据（MIT）挑几份（`enc-files.rar`、`enc-solid-headers.rar`、`many-blocks.rar`、`vol-pw*.partN.rar`），在 `tests/foreign/README.md` 记录来源、许可、SHA256 和密码。
- **测试**：`foreign.archives` 与 `cli.foreign` 加 RAR 用例；RAR4 样本确认报 `unsupported_feature`；每个拒绝用例确认不留目标、不留临时文件。
- **fuzz**：沿用 `foreign` 目标，语料加入 RAR 样本；unrarun 的源码同样插桩。ASan + UBSan 完整 CTest、TSan（unrarun 不开线程，只确认适配层）、至少 20 分钟 libFuzzer。
- **对比**：解出的文件与官方工具（WSL 里的 7-Zip 若带 RAR 解码，或用户本机的 WinRAR / UnRAR）逐个比对哈希。这些工具只用来核对，不进仓库。
- 记录 seedarc.exe 体积变化。

## 后果

- 好处：
  - 许可清楚（GPL-3.0-or-later，作者就是用户），能随 SeedArc 分发；
  - 代码小（约 6 千行）、无依赖、无异常、无线程，接入面窄；
  - 覆盖 RAR5 / RAR7 与加密，这是现在最常见的 RAR；
  - 问题能直接在上游修。
- 代价与风险：
  - unrarun 很年轻（v1，5 个提交），真实数据上的测试少，没有 fuzz 记录；SeedArc 这边的 fuzz 也是在替它把关，发现的问题要回上游修。
  - 独立实现的说法没有经过代码比对，依据是用户的说明和 `NOTICE`；正式发布前的依赖与许可审查（AGENTS §5）要把这一点写进去。
  - RAR4 及更早的包暂时打不开，要等 unrarun v2，再按本 ADR 的规则前移固定提交。
  - 维护两份第三方源码的固定版本（7-Zip、unrarun）。

## 不在本 ADR 内

- RAR 1.5–4.x（unrarun v2）：实现后前移固定提交，补样本与测试，必要时补一条实现记录，不另写 ADR，除非安全规则要变。
- 恢复记录与修复、注释。（带前缀或自解压的 RAR 自 2026-12-21 起支持，见“SFX”一条的修订。）
- GUI 浏览页（FMT-001 第 ③ 阶段统一处理）。

## 用户的决定（2026-12-19，均按推荐）

1. **接入方式**：随仓库保存并固定提交（推荐，D1），还是 submodule / FetchContent / vcpkg 覆盖端口。
2. **字典上限默认值**：unrarun 默认 256 MiB，RAR7 最大允许 64 GiB，字典要整块分配内存。推荐 **1 GiB**（与 SeedArc 自己帧的上限相同），超过报 `resource_limit`，库接口可调；保守的话可以沿用 256 MiB（`-md` 更大的包会被拒绝）。
3. **分卷**：首版就支持（推荐，D4；只读同目录、有卷数上限），还是先只支持单卷。
4. **样本**：同意从 rarchive 测试数据（MIT）挑样本并在测试目录登记（推荐）。用本机的 WinRAR / UnRAR 做对比核对：按推荐允许，随后用户说明本机有正版授权的 WinRAR，实施时用它生成样本并做核对（见实施记录）。
5. **RAR4**：首版识别后明确报"暂不支持"（推荐），还是不识别、当作未知文件。

## 实施记录（2026-12-19）

用户 2026-12-19 说"可以开始，顺便一提，我电脑上有winrar，而且是正版授权的"，随后开始实施。与上文的出入如下。

- **样本改用 WinRAR 生成**（偏离 D6 第 2 类）：有压缩、固实、加密、分卷或文件副本的样本，用用户正版授权的 WinRAR 7.23 `Rar.exe` 打包，而没有从 rarchive 取。这样样本的内容就是测试自己的树，命令记在 `tests/foreign/README.md`，也不必下载。这些样本是：
  - `tree.rar`：固实，`-m5`；
  - `vol.part1..5.rar`：`-v1k` 分出的五卷；
  - `enc.rar`：`-p`；
  - `enc-headers.rar`：`-hp`；
  - `blake.rar`：`-htb`，用 BLAKE2sp 代替 CRC32；
  - `copy.rar`：`-oi`。

  WinRAR 7 已经写不了 RAR 4，所以 `old4.rar` 和 `old14.rar` 只含签名和填充字节，用来测签名识别。D6 第 1 类照原计划做：`make_fixtures.py` 里加了只写存储条目的 RAR 5 写入器，写出 `store.rar`（含符号链接记录）、`dotdot.rar`、`case.rar`、`reserved.rar` 和 `crc.rar`，WinRAR 的 `UnRAR t` 确认结构有效。
- **对比**：`tree.rar`、`vol.part1.rar`、`copy.rar`、`store.rar` 由 `UnRAR x` 和 SeedArc 分别解出，文件内容的 SHA256 和修改时间逐个相同。符号链接不比：SeedArc 不写链接。
- **代码**：
  - 7-Zip 适配层与 RAR 适配层共用的部分（`Run`、`components_for`、`Writing`、`finish_file`，以及新的 `append`：大小核对、字节上限、写出）从 `foreign_archive.cpp` 移到 `core/foreign/run.{hpp,cpp}`，行为不变；
  - `core/foreign/rar.{hpp,cpp}` 只在 `rar.cpp` 里包含 unrarun 的头文件；
  - 签名检查放在 7-Zip 的识别之前，只看偏移 0：RAR 5 签名交给 unrarun；RAR 4 签名 `Rar!\x1A\x07\x00` 和 RAR 1.4 签名 `RE~^` 报 `unsupported_feature`。`detect_foreign_archive` 对两种签名都报 `rar`。
- **公共接口**：`ForeignFormat::rar`（名字 `"rar"`）；`ForeignLimits.max_dictionary_bytes`，默认 1 GiB，目前只对 RAR 生效（7-Zip 格式的字典上限仍是 ADR-0023 的未做项）。fuzz 目标把它设为 64 MiB。
- **链接**：unrarun 的 `EntryInfo` 不区分符号链接、目录联接和硬链接（只有 `is_link`），所以三者都列为 `symlink` 并跳过。unrarun 给目录名加了结尾的 `/`，适配层去掉它，与其他格式一致。
- **密码**：解压时，有加密条目就先调用 `verify_password()`。没给密码或密码错误都报 `invalid_argument`；没有密码校验值的包，密码错误时由校验和发现，按映射报 `integrity_error`（未测，见下）。CLI 仍不接收密码（ADR-0023 的未做项）。
- **字节上限**：`max_output_bytes` 同时传给 unrarun 的 `max_total_unpacked_bytes`。unrarun 把被跳过的固实前序条目也算进去，所以有时比 SeedArc 自己的写出计数更早触发。两者都报 `resource_limit`。
- **分卷**：从任一卷打开都能读到整套（测试覆盖了从 `part1` 和 `part3` 打开），缺卷报 `io_error`。
- **没有覆盖**：
  - 字典大于 4 GB 的 RAR 7 包：WinRAR 打包要约 1.5 倍字典的内存，本机未做，只靠 unrarun 自己的测试；
  - 旧式卷名（`.r00`）、恢复卷和 BLAKE2sp 校验不符的情况，没有样本（`blake.rar` 只验证校验相符时能解出）；
  - 没有密码校验值的加密包：WinRAR 默认会写校验值，所以没有样本；按错误映射，密码错误会由校验和发现。
- **验证**（最终代码）：
  - MSVC 2026 Release：全量构建 0 warning，完整 CTest 45/45；
  - WSL GCC Release、Clang Release：0 warning，完整 CTest 43/43；
  - Clang ASan + UBSan：unrarun 同样插桩，完整 CTest 43/43，0 报告；
  - TSan：完整 CTest 43/43；`foreign|golden` 连跑 10 次，0 失败、0 报告；
  - libFuzzer `foreign`（ASan + UBSan，种子含全部 RAR 样本，RAR 窗口上限 64 MiB）：1 261 s，188 149 次输入，覆盖 8 588 条边（只有 7-Zip 格式时是 7 221），峰值 376 → 383 MB，0 产物（本机 WSL）；
  - `blake.rar` 用例在 fuzz 之后加入，单独在 MSVC 和 ASan 下复跑了 `foreign` 测试，都通过、0 报告。
- **体积**：seedarc.exe 从 2,532,352 B 增加到 2,685,440 B（+153,088 B）；Linux GCC `seedarc` 从 4,038,800 B 增加到 4,302,080 B。

## 更新记录

### 2026-12-23：固定提交前移到 `e8bdb3b`（unrarun 0.2.1）

用户 2026-12-23：“那个unrarun又修了修bug，更新了一版”。

- **上游的变化**：安全审计后的修复（截断的密文、分卷续接的元数据核对、取消标志悬空等），加上 RAR 1.5–4.x 解压、C 接口、AES-NI / SHA-NI 加速和可选的多线程解压。
- **SeedArc 这边**：适配层没有改。RAR 4 仍按签名拒绝；要启用时按“不在本 ADR 内”一节补样本和测试。没有密码校验值的包，密码错误现在由 `verify_password()` 试解发现，早于写出文件（没有样本，未测）。
- **待上游修**：上面这次试解不能取消；GCC 5 条 `-Wignored-attributes`，未达到 D2 的 0 警告。详情与验证结果见 [UPSTREAM.md](../../third_party/unrarun/UPSTREAM.md)。

### 2026-12-23：前移到 `b24a802`，启用 RAR 1.5–4.x

用户 2026-12-23：“我让上游修了一下，你看看怎么样，然后可以试着启用rar4，我电脑上应该是没有旧版的rar，只能上网找找。”

- **上游的修复**：`Archive::verify_password()` 可以取消（适配层已接上），GCC 的 5 条警告没有了。
- **启用**：签名 `52 61 72 21 1A 07 00` 的包交给 unrarun，规则与 RAR 5 相同（D4 不变）；RAR 1.4（`RE~^`）仍报 `unsupported_feature`。只改了适配层，公开接口没有新增。
- **名字**：没有 Unicode 形式的名字按原始字节解码，与 zip 用同一套编码识别（`ForeignNameEncoding`、`legacy_names`），不用 unrarun 的 Latin-1 回退。
- **时间**：RAR 4 及更早记的是本地时间，按本机时区换算，与 WinRAR 相同。
- **内存**：PPMd 模型的上限取 `max_dictionary_bytes`，最多 256 MiB（格式允许的最大值）。
- **加密**：这些版本没有密码校验值，解压前先试解一个文件来验密码；密码错误报 `invalid_argument`，什么也不写出。
- **接在别的文件后面的包**（ADR-0023“带前缀的包”）：RAR 4 主头现在核对 CRC16，单有签名不算。
- **样本**：RAR 1.54、2.50、3.00 和 WinRAR 4.20 当年打的包，取自 `rars` 0.12.3（Apache-2.0），登记在 `tests/foreign/README.md`；名字、路径、校验错的样本由脚本写出。
- **与 WinRAR 对照**（本机，WinRAR 的 `UnRAR x`，`rars` 和 rarchive 的旧格式样本共 110 个包）：62 个的内容和修改时间全部相同；两边都解出的文件没有内容不同的。其余的差别是：包里没有有效时间；UnRAR 按本机代码页显示名字；密码未知，或 UnRAR 命令行没能用给出的密码或卷名解开；以及下面几种被 SeedArc 拒绝的包。
- **仍然打不开的**：
  - 主头带注释的 RAR 2.x 包，待上游修（见 [UPSTREAM.md](../../third_party/unrarun/UPSTREAM.md)）；
  - 名字含 `~` 的条目，如 DOS 短名 `BOATMO~1.WAV`：ADR-0001 的路径规则，对所有外来格式都一样，是否放宽由用户决定；
  - 自定义 RarVM 程序，以及距离超出已有数据的匹配（UnRAR 按零填充；样本是人为构造的）。
- **没有覆盖**：带夏令时地区的时间换算；从 `.r00` 等后续卷打开；用真实的大包试；RAR 2.x 的多媒体压缩。
- **验证**：MSVC 52/52，GCC、ASan + UBSan、TSan 各 44/44，全部 0 警告；`foreign` fuzz 804 451 次输入，0 产物。
