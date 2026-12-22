# Microsoft 代码页映射表（unicode.org 发布）

| 字段 | 内容 |
| --- | --- |
| 名称与用途 | Windows 代码页 936（GBK）、950（Big5）、932（Shift-JIS）、949（EUC-KR / 统一韩文码）到 Unicode 的映射表。外来 zip 里没有标明 Unicode 的文件名（无 UTF-8 标志、无 Info-ZIP Unicode Path 字段）按它们解码，并据此猜编码（FMT-001，ADR-0023 D5 的修订）。解码在 SeedArc 内完成，不依赖操作系统的代码页，所以 Windows 和 Linux 结果相同。 |
| 来源 | `https://www.unicode.org/Public/MAPPINGS/VENDORS/MICSFT/WINDOWS/` 下的 `CP936.TXT`、`CP950.TXT`、`CP932.TXT`、`CP949.TXT`；许可来自 `https://www.unicode.org/license.txt`。2026-12-20 用 `curl -sSfL` 获取，用户事先同意了这次下载。 |
| 固定版本 | 各文件头：Table version 2.01，Date 1/7/2000（CP936 写明 Unicode 2.0）。unicode.org 不再更新这些表。SHA256 见下表（unicode.org 不发布校验和，是下载后在本机计算的）。 |
| 许可与版权 | Unicode License V3，原文为 [source/license.txt](source/license.txt)（“Copyright © 1991-2026 Unicode, Inc.”）。映射表保留原始声明；生成的 `codepages.inc` 文件头标 `Unicode-3.0`。项目自身的 GPL-3.0-or-later 不取代该许可，分发二进制时要附上该许可文本（安装包已附，见 `installer/build.ps1`）。 |
| 本地修改 | 无。`source/` 按原字节保存：`.gitattributes` 里 `/third_party/unicode-codepages/source/** -text`。 |
| 构建集成 | `generate.py`（只用标准库，本项目代码，GPL-3.0-or-later）从 `source/` 生成 `codepages.inc`（已提交，约 0.8 MB 文本；数组共约 194 KB，MSVC Release 的 `seedarc.exe` 连同解码和猜测代码实测从 2 741 248 B 增至 2 951 680 B）：每个代码页一个 256 项单字节表和一个 126 × 191 的双字节表。只有 `core/foreign/name_encoding.cpp` 包含它（`core/CMakeLists.txt` 只给这个源文件加这个目录的 include 路径）。只收映射表列出的字符：Windows 额外的映射（用户自定义区映射到私用区、best fit）不收，这些字节不解码。 |
| 验证 | 2026-12-20：逐项和 Windows 的 `MultiByteToWideChar`（`MB_ERR_INVALID_CHARS`）比较全部单字节和全部双字节组合：四个代码页的每个有字符的组合都一致；Windows 多出的只有单字节 0x80 → U+0080（950、932、949，C1 控制字符）以及映射到私用区的用户自定义区。CTest `unicode.codepages_current` 用 `generate.py --check` 确认已提交的 `codepages.inc` 与 `source/` 一致（缺 Python 时登记为 DISABLED）。解码与猜测由 `foreign.archives`、`cli.foreign` 和 GUI 测试覆盖（fixture 见 `tests/foreign/make_fixtures.py`）。 |
| 更新方法 | 这些表已多年不变；如要换用别的来源（例如 WHATWG 编码标准的索引），放进新目录、改生成器后重新生成并跑全部测试。改变解码结果会改变已解压的文件名，需在 ADR 中记录。 |

## 文件与 SHA256

| 文件 | 字节 | SHA256 |
| --- | --- | --- |
| `source/CP936.TXT` | 817,310 | `b86f601c575e9ab457380b6f7abef03c75499cc6075bdc8b4b27f3f2de74bf6a` |
| `source/CP950.TXT` | 508,978 | `ed403857b05e07ecd5667c7eff6b25898cb1fefe2d06cfe718d82d631e6058b6` |
| `source/CP932.TXT` | 295,324 | `c9bc0b0cd42e0fbcb82a09635bb5abed86afbdd4abc9e76fa5716638217cb59f` |
| `source/CP949.TXT` | 790,736 | `f57e6fef9d1ed44f445e319a8e1b879ce6b6064520ab571c341e47b892e32abc` |
| `source/license.txt` | 1,995 | `e7a93b009565cfce55919a381437ac4db883e9da2126fa28b91d12732bc53d96` |
| `codepages.inc`（生成） | 812,200 | `760f90281f39749c8cd53b2dd288b0e0866a61493b8f88f121adae6481e391ef` |

各表的条目数：CP936 126 个前导字节、21 791 个双字节字符；CP950 126、13 503；CP932 60、7 724；CP949 126、17 048。

## 猜编码的规则来源

`core/foreign/name_encoding.cpp` 的打分规则按用户自己的乱码修复工具（lolicon-toolbox，`tools/encoding/mojibake/CandidateScorer.cpp`，提交 `3e49340`，GPL-3.0，同一作者）改写为不依赖 Qt 的 C++：异常字符计数（私用区、控制字符、不在 GB2312 / Big5 / JIS X 0208 一级字和 KS X 1001 韩文音节里的 CJK 字、半角片假名、兼容字母）、脚本惩罚（中文代码页读出假名、EUC-KR 读出汉字、汉字-空格-汉字）、按长度归一的 0..100 分数和偏向简体中文的先验。没有复制源码文件，所以不另存副本；工具里针对 Latin-1 / Windows-1252 误读和多步修复路径的规则这里用不到，没有移植。cp437（FMT-004）的 128 项码表不来自这里：直接写在 `name_encoding.cpp`，由 Python 的 `cp437` 编解码器导出，并与 Windows 逐项核对一致；它的选用规则是新写的。
