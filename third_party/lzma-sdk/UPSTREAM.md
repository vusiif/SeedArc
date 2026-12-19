# LZMA SDK 26.06（LZMA2 编码器子集）

- **用途**：配方的编码器字段取 SDK 26.06 mf2 时，用它写 LZMA2 帧（[ADR-0012](../../docs/decisions/0012-lzma-sdk-encoder.md)，用户 2026-11-29 接受）。只用编码端，解码仍用 vcpkg 的 liblzma。
  - 适配层是 `core/codec/lzma_sdk.{hpp,cpp}`，SDK 的头文件只在那里出现。
  - 起初只有研究目标链接它；搬进 core（P2）后生产库 `libseedarc` 也私有链接 `seedarc_lzma_sdk_c`（`core/CMakeLists.txt`），五档中 smallest / smaller / medium 的配方都带 `-sdk`。
- **来源**：7-Zip 官网 SDK 页面链接到作者在 GitHub 的发布页 `ip7z/7zip`，release 26.06，文件 `lzma2606.7z`。
  - 大小 1 784 871 B，SHA256 `1d9da340870b12712e9068be178a4436fbad785486b62aed6e2aa88ea1e3bb65`。这个值与发布页登记的 digest 一致，上传者是 `ip7z`。
  - 用户 2026-11-29 同意下载。解压前检查过全部 716 个条目：没有绝对路径、`..` 或链接。
- **保存的文件**：
  - `C/` 下编码器需要的 11 个 `.c` 和它们包含的 14 个头文件（用 `gcc -MM` 和 `#include` 清单核对过）；
  - 许可声明 `DOC/lzma-sdk.txt`。
  - 其余文件（解码器、7z 格式、SHA 等）没有收进来。
  - 字节保持上游原样，包括 CRLF；`.gitattributes` 对本目录设了 `-text`。
- **许可**：公有领域，见 `DOC/lzma-sdk.txt`（"LZMA SDK is written and placed in the public domain by Igor Pavlov"），未改标为项目的 GPL。
- **本地修改**：按顺序应用，补丁见 `patches/`，原因和验证见 [DEV-054 收尾](../../research/experiments/20261129-lzma-sdk-spike-main-001/record.md)。
  1. `0001-stopwriting-atomic.diff`（`C/LzFindMt.c`）：`stopWriting` 标志的读写改成原子访问。TSan 报出的数据竞争。生成脚本：`research/experiments/20261129-lzma-sdk-spike-main-001/sdk-patch/apply_stopwriting_atomic.py`。
  2. `0002-ub-fixes.diff`（`C/CpuArch.h`、`C/LzFindOpt.c`）：`MY_CPU_LE_UNALIGN` 下的 `GetUi*` / `SetUi*` 改用 `memcpy`；负数左移改为乘 2（编译的只有第 338 行一处，第 512 行在注释掉的 `GetMatchesSpecN_3` 里）。这些是 UBSan 报出的问题。生成脚本：同目录下的 `apply_ub_fixes.py`。
  - 两处修改都不改变输出字节；补丁 2 不改变 x86 上的机器码。上游状态：**已报告**（2026-12-10，SourceForge 7-Zip Bugs [#2748](https://sourceforge.net/p/sevenzip/bugs/2748/)，用户提交）；2026-12-18 作者把状态改为 `open-accepted`，没有留言，未给修复版本。报告前核对过上游 main（最新发布仍是 26.06，之后无提交），三处都还在。上游修好之前，本地补丁保留。
- **构建集成**：`core/CMakeLists.txt` 中的 `seedarc_lzma_sdk_c` 是静态 C 库，适配层 `seedarc_codec_lzma_sdk` 私有链接它。
  - 非 Windows 上定义 `_REENTRANT` 和 `_FILE_OFFSET_BITS=64`。
  - GCC / Clang 下加 `-fno-strict-aliasing`，让 SDK 其余地方的类型双关有明确定义。它改变了 5 个文件的机器码，但不改变字节；对速度的影响还没有在印度上测。
  - 依赖 `Threads::Threads`。不引入新的包管理依赖和动态库。
- **验证**（2026-11-29，补丁 1+2，当时 SDK 还从仓库外的目录构建，文件与本目录逐字节相同）：
  - WSL clang ASan+UBSan，SDK 的 C 源码也加检查：完整 CTest 52/52。
  - MSVC 2026 Release：构建 0 warning；只打补丁 1 时完整 CTest 51/51，打上补丁 2 后 `research.lzma_sdk` 通过。
  - 印度 gcc-14（只打补丁 1）：CTest 52/52。
  - 跨机器的字节核对见 DEV-054 / DEV-057。
  - 收进本目录之后，要按上面的项目重新跑一遍，结果记进 DEV-058 的记录。
- **更新方法**：
  1. 从同一发布页取新的 `lzma*.7z`，核对 digest，检查条目安全；
  2. 用两个补丁脚本重放补丁（脚本只接受与 26.06 一致的锚点，不一致时会拒绝；遇到这种情况要人工改写补丁）；
  3. 重跑 TSan、UBSan 的位置普查、完整 CTest 和跨机器字节核对。
  - **严格版的约束**：新版本即使只改一个字节的输出，也要作为新的编码器取值，不能替换 26.06 这个取值。旧取值要继续能重现原来的字节，所以 26.06 的这份源码要一直保留。

## 文件 SHA256（本目录中的字节）

改过的 3 个文件：

| 文件 | 上游 26.06 | 本目录（打过补丁） |
| --- | --- | --- |
| C/CpuArch.h | `207f823fe5c7c0e3b13349f27f6e53946844da1dd4bcfa3abc72bd1357b833c5` | `acef459ce27fe4e48281e9dcaf25f7f0278043af47470be2b9fb6d0b47df4ae8` |
| C/LzFindMt.c | `3dcf0383ad5d3d35a96f33d847348c7d76ddf3e03f66232be87183eddd809318` | `951b82b6dac87c6fdafcb899a77a75755e5d22b63e3d92dcf995fb66913fe44c` |
| C/LzFindOpt.c | `1bc3b1d789e310e0f2e8436a112245808e28f05b8c4a8813919215e9c4552ae4` | `acf32a378336203c91dc2553a0cd25a2fb010c1c32f14b48b19c23f6f7e8e28a` |

其余文件与上游逐字节相同：

| 文件 | SHA256 |
| --- | --- |
| C/7zStream.c | `b387e633a5ec9ff80f4585b88f995a4f3ca1c9714a7457cf3eb28b56f33f27f3` |
| C/7zTypes.h | `126c3ce886391042443fcc82764d26be7aacda2298588c6ec9bb7ce8c7b47732` |
| C/7zWindows.h | `228be01470e87c8cee44ee2e6c1cc2a431ed26ec3a325edfbaa166b7ef4f492e` |
| C/Alloc.c | `c698bb6207a73999e34ebc747388b49a4911784a98497089f5036f1c0b02e444` |
| C/Alloc.h | `6abdf70765e50c22a9f088c768efa58c4df6d256caa84b7ea3c5cd2067a159db` |
| C/Compiler.h | `cfafaa89ba98a7f4f38cc589533fc03facb98ae1176dfe29d58217767ed5f149` |
| C/CpuArch.c | `7bdfbc300d458950ba5008d152d6de1ce1bd40395a23619dd0c07f2c7947b56d` |
| C/LzFind.c | `546a2732ef38443ff308f52fb48f9d910886de2a5331622657894617f17efd35` |
| C/LzFind.h | `8851874557d312f0ead5d499fe19d72fe93f020028f1ff8ad9690d166329b1e4` |
| C/LzFindMt.h | `23bc2585029c35d8f2fba2b3c9c506b2f737a65dc72ca6222750654f6ec02932` |
| C/LzHash.h | `0b62b556951fe8448963dc8facc0f3c9ae9e0d00141e23133017c18a40a622f4` |
| C/Lzma2Enc.c | `dde44e4ec42bda44d595012bbf0d7de9c414f088a7d99b4b167cd36654a2f5f0` |
| C/Lzma2Enc.h | `525df865592a974e249810eb23e63ab9ae7a6a4a0f4d583fb97849fb0c983ac5` |
| C/LzmaEnc.c | `ed1dd46205e3e55c39a2d3daaece5786492a11875150dc6df9dbf1101a244a50` |
| C/LzmaEnc.h | `07735dae37dd441c4a65dd4747fe3b8ec2606978494c90547703feb031bc49fc` |
| C/MtCoder.c | `7ecc7e26df0169ce9dc15deb1819dd8d8e72886e2a59c0ad1670b4f6f222dcc7` |
| C/MtCoder.h | `ed525c978f343fee4be7bab7c56d1b3098bf4023120f09b73cfc1c0f69030ca1` |
| C/MtDec.c | `5f2a359e82b5e8efbc976083d3a086aeb7cc5527feee1af0e76327b6d20903b5` |
| C/MtDec.h | `8002a8ebae7adcbd95a17951e5ce63f8379e2fbc904d83aff77cd520211c0a8a` |
| C/Precomp.h | `88acadbc12902012872fa29337c86564bb8f9198d6be416aad6119bb537425d1` |
| C/Threads.c | `a107d23097da8d4364b84746a6e9d2a0cd32d9bd65588088f94e60d272f3a89f` |
| C/Threads.h | `4be4cd31b572e1c823137e20dff1ad3f479dc2dcbc30d058fb59cc531179a171` |
| DOC/lzma-sdk.txt | `c01275a6f589734943fae41acff8ed833fdbd7fffb7b3b22d46af9eec00e8138` |
