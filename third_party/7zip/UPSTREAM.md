# 7-Zip 26.06 源码子集（LZMA2 编码器 + 外来格式解压与压缩）

本目录原名 `third_party/lzma-sdk`，2026-12-19 随 FMT-001（[ADR-0023](../../docs/decisions/0023-foreign-archive-formats.md)，用户接受）改名为 `third_party/7zip`，并扩成 7-Zip 源码的一个子集。

- **用途**：
  1. **LZMA2 编码器**：配方的编码器字段取 SDK 26.06 mf2 时，用它写 LZMA2 帧（[ADR-0012](../../docs/decisions/0012-lzma-sdk-encoder.md)）。适配层是 `core/codec/lzma_sdk.{hpp,cpp}`；smallest / smaller / medium 的配方都带 `-sdk`。这一部分的字节与改名前完全相同（见下文的哈希表），归档输出不变。
  2. **外来格式解压**（ADR-0023）：7-Zip 的 7z、zip、tar、gzip、bzip2、xz、zstd 格式处理器和它们用到的解码器、ZipCrypto / AES 解密，适配层是 `core/foreign/`，7-Zip 的 C++ 头文件只在那里出现。2026-12-20 起（FMT-001 第 ④ 阶段）也用它们写 7z、zip、tar、gzip、bzip2、xz（`core/foreign/create.cpp`）；zstd 由 libzstd 写。
- **来源**：
  - 编码器部分最早取自 `lzma2606.7z`（LZMA SDK 26.06，SHA256 `1d9da340870b12712e9068be178a4436fbad785486b62aed6e2aa88ea1e3bb65`，2026-11-29 用户同意下载）。
  - 2026-12-19 起整个目录以 7-Zip 源码包 `7z2606-src.7z` 为准：GitHub 发布页 `ip7z/7zip` release 26.06，大小 1 554 409 B，SHA256 `e0364d39e8208557d939472c9a12d02ed1c12f45ca402e3b408bcaa63b36dd93`，用户同意下载（FMT-001）。两个包里共有的 C 文件逐字节相同。
  - 本机解压位置 `research/local/7zip-src-2606/`（忽略，不提交）。
- **保存的文件**：
  - `sources.txt` 列出要编译的 186 个 `.c` / `.cpp`（另有一个只用作头文件的 `CPP/Common/MyInitGuid.h`）；
  - `vendor.py` 按清单复制这些文件、它们经带引号的 `#include` 能到达的全部头文件（Windows 与 POSIX 两条路径都算），以及许可文件 `DOC/License.txt`、`DOC/copying.txt`、`DOC/readme.txt`；共 378 个文件。
  - 另保留改名前的 `DOC/lzma-sdk.txt`（LZMA SDK 的说明，不在源码包里）。
  - 字节保持上游原样，包括 CRLF；`.gitattributes` 对本目录设了 `-text`。
  - **不收 RAR**：`CPP/7zip/Compress/Rar*` 带 unRAR 许可限制，`vendor.py` 遇到会拒绝（`FORBIDDEN`）。SeedArc 永远不实现 RAR 压缩。
  - 也不收：基准与 `SystemInfo`、`MultiOutStream`、LZFSE（编译时定义 `Z7_ZIP_LZFSE_DISABLE`）、7-Zip 自己的 UI 和文件管理器。
- **许可**（见 `DOC/License.txt`）：大部分文件是 GNU LGPL 2.1 或更高版本，与项目的 GPL-3.0-or-later 相容；`C/ZstdDec.c` 是 BSD 3-clause，`C/Xxh64.c` 是 BSD 2-clause；声明了公有领域的文件（如 LZMA 编码器）是公有领域。都按原许可保留，未改标为 GPL。分发二进制时要附上这些许可文本（发布打包时处理，未做）。
- **本地修改**：按顺序应用，补丁见 `patches/`，原因和验证见 [DEV-054 收尾](../../research/experiments/20261129-lzma-sdk-spike-main-001/record.md)。
  1. `0001-stopwriting-atomic.diff`（`C/LzFindMt.c`）：`stopWriting` 标志的读写改成原子访问。TSan 报出的数据竞争。生成脚本：`research/experiments/20261129-lzma-sdk-spike-main-001/sdk-patch/apply_stopwriting_atomic.py`。
  2. `0002-ub-fixes.diff`（`C/CpuArch.h`、`C/LzFindOpt.c`）：`MY_CPU_LE_UNALIGN` 下的 `GetUi*` / `SetUi*` 改用 `memcpy`；负数左移改为乘 2（编译的只有第 338 行一处，第 512 行在注释掉的 `GetMatchesSpecN_3` 里）。这些是 UBSan 报出的问题。生成脚本：同目录下的 `apply_ub_fixes.py`。
  - 两处修改都不改变输出字节；补丁 2 不改变 x86 上的机器码。上游状态：**已报告**（2026-12-10，SourceForge 7-Zip Bugs [#2748](https://sourceforge.net/p/sevenzip/bugs/2748/)，用户提交）；2026-12-18 作者把状态改为 `open-accepted`，没有留言，未给修复版本。报告前核对过上游 main（最新发布仍是 26.06，之后无提交），三处都还在。上游修好之前，本地补丁保留。
  3. `0003-be-unaligned.diff`（`C/CpuArch.h`，打在补丁 2 之上，2026-12-19，FMT-001）：`MY_CPU_LE_UNALIGN` 下的 `GetBe16_to32` / `GetBe32` / `SetBe32` / `GetBe64` / `SetBe64` 也改走补丁 2 的 `memcpy` 函数，再做字节交换。UBSan 报出：tar 处理器 `TarIn.cpp:103`（`ParseInt64` 读 `p + 4`）在每次识别格式时都会读到未对齐的 8 字节。原先只收编码器时用不到这些宏。
  4. `0004-zstddec-unaligned.diff`（`C/ZstdDec.c`，2026-12-19，FMT-001）：`Z7_ZSTD_DEC_USE_UNALIGNED_COPY` 下的 `COPY_CHUNK_4_2`、64 位 `COPY_CHUNK` 和 `offset < 2` 的填充循环改用 `GetUi32` / `SetUi32` / `GetUi64` / `SetUi64`（经补丁 2 已是 `memcpy`），读写顺序与原来逐字相同，所以重叠复制的结果不变。UBSan 报出（`ZstdDec.c:1633`、`1669`）。`ZstdDec.c` 里其余的强制转换（哈夫曼表填充、FSE 表）按 `num` 或结构体对齐，UBSan 没有报，未改。
  5. `0005-tar-pax-utf8-path.diff`（`CPP/7zip/Archive/Tar/TarOut.cpp`，2026-12-20，FMT-001 第 ④ 阶段）：pax 模式下，名字含非 ASCII 字符时也写一条 pax `path` 记录（libarchive 的做法），ustar 字段里仍是同样的字节。原先只有名字放不进头部时才写，Windows 的 `tar.exe`（bsdtar）便按本地代码页读 ustar 字段，中文名解成乱码（实测 `子目录` 变成 `瀛愮洰褰`）。补丁只影响写 tar，不影响读，也不影响 LZMA2 编码器。
  6. `0006-zip-raw-legacy-name.diff`（`CPP/7zip/Archive/Zip/ZipHandler.cpp`，2026-12-20，FMT-001）：zip 处理器多出一个属性 `kpidUserDefined + 0x5341`，名字没有 UTF-8 标志、也没有有效的 Info-ZIP Unicode Path 字段时，给出名字存储的原始字节（每字节一个 UTF-16 单元）。7-Zip 自己在 Windows 上按本机 OEM 代码页解码这类名字，在 Linux 上按 UTF-8 加转义解码，两边结果不同，且转义区和真实的 U+EF80..U+EFFF 分不开；SeedArc 取原始字节后自己按码表解码（`core/foreign/name_encoding.cpp`，码表见 `third_party/unicode-codepages`）。只加属性，不改原有属性和解码。
  7. `0007-capped-decoder-alloc.diff`（`CPP/7zip/Compress/` 下的 `LzmaDecoder.cpp`、`Lzma2Decoder.cpp`、`XzDecoder.cpp`、`ZstdDecoder.cpp`、`PpmdDecoder.cpp`、`PpmdZip.cpp` 的解码器部分，以及 `CPP/7zip/Archive/XzHandler.cpp`，2026-12-20，FMT-001）：这些解码器的内存改由 SeedArc 的限额分配器分配（`g_SeedArc_Dec*`，定义在 `core/foreign/decoder_alloc.cpp`，编进 `seedarc_7zip`）。它们按包里声明的字典、窗口或模型大小分配，限额分配器拒绝超过 `ForeignLimits::max_dictionary_bytes`（默认 1 GiB）的单次分配，解码器随之报内存不足，SeedArc 再改写成说明限额的错误。编码器和 C 目录不动，配方的 SDK 编码器与 .sarc 的 liblzma 解码都不受影响。
  8. `0008-tar-raw-legacy-name.diff`（`CPP/7zip/Archive/Tar/TarHandler.cpp`，2026-12-21，FMT-004）：tar 处理器多出与补丁 6 相同的属性 `kpidUserDefined + 0x5341`，名字不是来自 pax `path` 记录时给出存储的原始字节。7-Zip 把 tar 名字按 UTF-8 加转义解码，转义区和真实的 U+EF80..U+EFFF 分不开，所以不能从解码结果还原字节。只加属性，不改原有属性和解码。
  9. `0009-7z-empty-vectors.diff`（`CPP/7zip/Archive/7z/7zIn.cpp`，2026-12-28，V2-001）：`ReadBoolVector`、`ReadBoolVector2`、`Read_UInt32_Vector`、`ReadUInt64DefVector` 用 `&v[0]` 取数组起点，个数为 0 时就是对空指针取引用（未定义行为）。改用 `NonConstData()` / `ConstData()`，与同文件 `BoolVector_Fill_False` 的写法一致。循环次数为 0，原来也不读写内存，所以读包结果不变。rocky9 上的 libFuzzer 在 UBSan 下报出，样本是 `fuzz/corpus/foreign/7z-empty-digest-list.7z`。
  10. `0010-7z-header-memory.diff`（`CPP/7zip/Archive/7z/7zIn.cpp`、`7zIn.h`，2026-12-28，V2-001）：读 7z 目录区时，7-Zip 按包里声明的数字先分配内存再读内容：目录区解开后的大小，包流、文件夹和文件的个数。几十字节的包就能要 16 GB，234 KB 的包实测占 1.5 GB。现在每次分配前先记账（`SeedArc_CountHeaderMem`），一个目录区合计超过上限就停，由 `CHandler::Open` 返回 `E_OUTOFMEMORY`，SeedArc 报 `resource_limit`。上限是 `ForeignLimits::max_dictionary_bytes`（默认 1 GiB），判断函数 `SeedArc_AllowHeaderMemory` 在 `core/foreign/decoder_alloc.cpp`。没到上限时行为不变。由 us2 的 `foreign` 模糊测试引出。
  - 补丁 3、4、5、6、7、8、9、10 未向上游报告（补丁 6、7、8、10 是 SeedArc 自用的接口，不宜上报；3、4、5 用户 2026-12-21 决定先不报；9 还没有问过用户）。MSVC 下金样本不变（编码器字节不变）。
- **构建集成**（`core/CMakeLists.txt`）：
  - `seedarc_7zip_c`：`sources.txt` 里的 C 文件，静态库；非 Windows 定义 `_REENTRANT`、`_FILE_OFFSET_BITS=64`、`_LARGEFILE_SOURCE`，GCC / Clang 下加 `-fno-strict-aliasing`；Windows 上定义 `UNICODE`、`_UNICODE`（7-Zip 是 UNICODE 程序，VS 生成器默认的 `_MBCS` 会让 `g_IsNT` 无法解析）。
  - `seedarc_7zip`：C++ 文件加 `core/foreign/sevenzip_guids.cpp`（在一个翻译单元里定义全部接口 GUID），C++17。
  - 格式处理器和编解码器靠静态构造函数自行登记，所以 `libseedarc` 用 `$<LINK_LIBRARY:WHOLE_ARCHIVE,seedarc_7zip>` 链接，否则链接器会丢掉这些目标文件。
  - **永远不要定义 `Z7_ST`**：它会去掉 `LzFindMt.c`，改变多线程编码器，也就改变 smallest 等档的输出字节。
  - Windows 还依赖 `oleaut32`（`PROPVARIANT` / `BSTR`）。不引入新的包管理依赖和动态库。
- **验证**（2026-12-19，FMT-001）：
  - MSVC 2026 Release：全量构建 0 warning；完整 CTest 45/45（新加 `foreign.archives`、`cli.foreign`、`fuzz.replay.foreign`），`golden.*` 未变。
  - WSL GCC Release：0 warning，完整 CTest 43/43。
  - WSL Clang ASan + UBSan（7-Zip 的 C / C++ 源码同样插桩）：完整 CTest 43/43，0 报告（补丁 3、4 由此而来）；TSan：`foreign|golden` 连跑 10 次 0 报告；libFuzzer `foreign` 1 201 s 0 产物。详见 STATUS 的 FMT-001 一行。
  - `python -I vendor.py <src> --check`：378 个文件（186 个源文件），0 处不同；文件清单 SHA256 `3824ffb979aae0177f28c5c9382e83d798ab89909cec772d3d95c554c01bb2b2`。
- **更新方法**：
  1. 从同一发布页取新的 `7z*-src.7z`，核对 digest，检查条目安全（无绝对路径、`..`、链接），解压到 `research/local/` 下的新目录；
  2. `python -I vendor.py <新目录>` 复制；它不覆盖打过补丁的文件（``PATCHED``），只核对上游是否仍与补丁的基础一致，不一致时要用补丁脚本人工重放；
  3. 看 `vendor.py` 列出的“不再需要”的文件，确认后手工删除（脚本只列出不删）；
  4. 重跑 TSan、UBSan、完整 CTest、`foreign.archives` 和跨机器字节核对。
  - **严格版的约束**：LZMA2 编码器的新版本即使只改一个字节的输出，也要作为新的编码器取值，不能替换 26.06 这个取值。旧取值要继续能重现原来的字节，所以 26.06 的编码器源码要一直保留（必要时新旧两份并存）。解压部分没有这个约束。

## 打过补丁的文件（SHA256）

改过的 16 个文件：

| 文件 | 上游 26.06 | 本目录（打过补丁） |
| --- | --- | --- |
| C/CpuArch.h（补丁 2、3） | `207f823fe5c7c0e3b13349f27f6e53946844da1dd4bcfa3abc72bd1357b833c5` | `dba1434726db29af881ec462b471ef78f9f46b9c808cddb1a04eab3f5566cba6` |
| C/LzFindMt.c | `3dcf0383ad5d3d35a96f33d847348c7d76ddf3e03f66232be87183eddd809318` | `951b82b6dac87c6fdafcb899a77a75755e5d22b63e3d92dcf995fb66913fe44c` |
| C/LzFindOpt.c | `1bc3b1d789e310e0f2e8436a112245808e28f05b8c4a8813919215e9c4552ae4` | `acf32a378336203c91dc2553a0cd25a2fb010c1c32f14b48b19c23f6f7e8e28a` |
| C/ZstdDec.c（补丁 4） | `f9a05dd5762794ac6fce79595ce4ba7faec15e39220235ff832207b43f29e022` | `ec4e4f49d30ecefdf403a2e97e520bdcd2f4f525e762cf04b7370f124de8206a` |
| CPP/7zip/Archive/7z/7zIn.cpp（补丁 9、10） | `e0123674c015218ff1fe387cd474abca95643b6c1956a93212a7814a03c1568d` | `84fd205e894674c7dce2d124bd1ea2bd83fc8554c524a29cb8591ccb048da9b0` |
| CPP/7zip/Archive/7z/7zIn.h（补丁 10） | `5a0708e0511a73a19f059b8066ca3f02e1b61f1da0d594d2aa06645d44666b5e` | `20cb5c0770e5d805dff152cb40fc9eacb53625d9e6534231c9bed38d15235ee4` |
| CPP/7zip/Archive/Tar/TarHandler.cpp（补丁 8） | `3f619b6fd247633b4272d81affabda25b3c6839a43e87fea4c22df9c1e05ae73` | `d0e2ea1254e125b189713949d0a0ed5d8f071b5ee8dbcfd4494468f8f88ba734` |
| CPP/7zip/Archive/Tar/TarOut.cpp（补丁 5） | `87bbf8968f5b501767ddfcc10cbcdc44f3265fad634e9f758e44a9c8de248d23` | `a651edb8436281e8550100e5a917e129094b241ac1725cef0043816ba7545f6f` |
| CPP/7zip/Archive/Zip/ZipHandler.cpp（补丁 6） | `e8bc3f388df7742ae06eead59338aa8b8b9caa1b1d38be90f36e55e53590c5d6` | `59e7322244abef8c4231c0f6ca66d45b55109cf35d56c9c92acd6891ab65e421` |
| CPP/7zip/Archive/XzHandler.cpp（补丁 7） | `6b1348c8f4e77bee00e3a6873ddb001159f7612a6b1fc9553ec9988bf8c627bd` | `725c5c6b8ad6ebba50e48302808d8287866161497836d11b2baf05c7ba94cf73` |
| CPP/7zip/Compress/Lzma2Decoder.cpp（补丁 7） | `ea464b3402bfd552c7d8ce1e3b53abc89fc692f348b7b88932c1fee223501968` | `9c61535a2449401613e2848de8ebaa757bd6511bfa69fe8b9d601b5bf6cdc040` |
| CPP/7zip/Compress/LzmaDecoder.cpp（补丁 7） | `f0120eb1d44c6d336a8be32ec022362cbace8691ff5f2486924033aa8ee0d456` | `96546329e43a43468d2f6f94537aed295ad904b302491ce34d45b00d1f5b9e7b` |
| CPP/7zip/Compress/PpmdDecoder.cpp（补丁 7） | `a4f0625fd0e6c4096042843833468eaeda5bcd3c8990d5a53dfb6716e883bd54` | `da2a5868c6da8863a717e7aadb39afe1b34873789cadd034aea113ddce84fa9c` |
| CPP/7zip/Compress/PpmdZip.cpp（补丁 7） | `d558c0379c5ed2ea3b0bb1a727bb013e9e95e00306947eb334c0241ff0ebf02b` | `f56bdc2c3c79aaa040c43fbdc8355d056e2f3a02fe01394e2cf697d60bd5ad1b` |
| CPP/7zip/Compress/XzDecoder.cpp（补丁 7） | `a6c4fc7379a0fed7535e0901c830f6b34830bb7088654c460acf5fc177fde173` | `8c5fcc102c63ce306a08fd8ba8aa5c9d75338c3b01988be4f47fa8b93b5b0bb4` |
| CPP/7zip/Compress/ZstdDecoder.cpp（补丁 7） | `1bef70c97c223747c7b6b139f31e68b49a2d8480fc6ff40e882ad741d4e99ab2` | `a2aa66dff013065c292289b3973bfcb885ef240001e7adaa2bb7ceba6711c8ac` |

其余文件与 `7z2606-src.7z` 中的同名文件逐字节相同，用 `vendor.py --check` 核对。