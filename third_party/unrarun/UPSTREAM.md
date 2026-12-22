# unrarun 源码子集（RAR 5 / RAR 7 解压）

[ADR-0024](../../docs/decisions/0024-rar-extraction-unrarun.md)（用户 2026-12-19 按推荐批准），FMT-001 第 ⑤ 步。

- **用途**：解压 RAR 5 和 RAR 7 归档（RAR 7 沿用 RAR 5 的格式，只是字典更大），包括多卷归档。适配层是 `core/foreign/rar.{hpp,cpp}`，unrarun 的头文件只在 `rar.cpp` 里出现。只解压：SeedArc 永远不实现 RAR 压缩。RAR 4 及更早的格式由适配层按签名识别后拒绝，不交给 unrarun。
- **来源**：unrarun 是用户自己写的 RAR 解码器，参考了宽松许可的开源项目，独立于 RARLAB 的 UnRAR 源码（见 `NOTICE`）。
  - 仓库：`https://github.com/vusiif/unrarun.git`；本机检出与这个仓库是同一份历史。
  - 固定提交：`ff7dc21a89427329a84852490f0d89013fe9c5c3`（项目版本 0.1.0）。
- **保存的文件**：47 个。
  - 包括 `CMakeLists.txt`、`LICENSE`、`NOTICE`、`include/`，以及去掉 `src/cli/` 后的 `src/`；其中 `.cpp` / `.hpp` 共 5 949 行。
  - 不收：unrarun 的 `tests/`、它自己的 `third_party/`（参考用的 rarchive / rar-rs 源码）、文档、CI 和 `src/cli/`。
  - `vendor.py` 用 `git cat-file` 从固定提交里读出文件，所以复制的是提交里的字节，不受检出目录中未提交改动的影响。`.gitattributes` 对本目录设了 `-text`。
- **许可**：GPL-3.0-or-later（`LICENSE`），与 SeedArc 相同。`NOTICE` 列出了参考过的项目：rarchive（MIT）和 rar-rs（BSD-2-Clause，部分来自 Apache-2.0 的 bitplane/rars）。分发二进制时要附上 `LICENSE` 和 `NOTICE`（安装包已附，见 `installer/build.ps1`）。
- **本地修改**：无。需要修的问题先修在上游（用户的仓库），再重新固定提交；不在本目录打补丁（ADR-0024 D1）。
- **构建集成**（`core/CMakeLists.txt`）：
  - 用 `add_subdirectory(... EXCLUDE_FROM_ALL SYSTEM)` 加入，`UNRARUN_BUILD_TESTS` 和 `UNRARUN_BUILD_CLI` 强制设为 `OFF`；`libseedarc` 以 `PRIVATE` 方式链接 `unrarun::unrarun`。
  - fuzz 和 Sanitizer 构建对 `unrarun` 同样插桩（`fuzz/CMakeLists.txt`，以及 asan-ubsan / tsan 预设的全局编译选项）。
  - 不引入新的包管理依赖和动态库。unrarun 不用异常，也不起线程。
- **验证**（2026-12-19）：
  - `python -I vendor.py <unrarun 仓库> ff7dc21a89427329a84852490f0d89013fe9c5c3 --check`：47 个文件，0 处不同，0 个多余文件；文件清单 SHA256 `e62026a31bd2966f2fe0e937b7c6b80e663d11cedaf57b845389c8e206d3b951`。
  - 单独构建 `unrarun` 目标：MSVC 2026（`/W4 /permissive- /utf-8`）、WSL GCC Release 和 Clang Release 都是 0 warning。
  - 接入 SeedArc 后：MSVC 与 WSL GCC / Clang 全量构建 0 warning，完整 CTest 都通过；ASan + UBSan 和 TSan 0 报告；libFuzzer `foreign` 1 261 s 0 产物。详见 ADR-0024 的实施记录。
- **更新方法**：
  1. 在 unrarun 仓库里确认新的提交（修复先进上游）；
  2. `python -I vendor.py <unrarun 仓库> <新提交>` 复制，再加 `--check` 核对；
  3. 更新本文件里的提交号、文件数和清单 SHA256；
  4. 跑完整 CTest、ASan / UBSan、TSan 和 `foreign` fuzz 目标，再提交。
