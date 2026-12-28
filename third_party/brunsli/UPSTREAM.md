# Brunsli 源码子集（JPEG 重压）

[ADR-0038](../../docs/decisions/0038-photo-frames.md)（用户 2026-12-28 批准）。

- **用途**：格式 2 的编解码器 3，把 JPEG 重压并逐字节还原。适配层是 `core/codec/jpeg.{hpp,cpp}`，Brunsli 的头文件只在 `jpeg.cpp` 里出现。
- **来源**：`https://github.com/google/brunsli`，提交 `c18b9625ef045b0b89ebb4439ae2339e2160df71`。源码包 SHA256 `dfc22b0090ea90767879507bc8aaa90991a268554c4adf37c7808a895ba1b7a9`。
- **保存的文件**：66 个：`LICENSE` 和 `c/common`、`c/dec`、`c/enc`、`c/include`。不收 C 接口（4 个文件，见 `vendor.py` 的 `UNUSED`）、测试、工具、其他语言的接口和构建文件。
- **许可**：MIT 式条文，`LICENSE`。分发二进制时要附上，安装包已附。
- **本地修改**：7 个文件，[补丁 0001](patches/0001-report-failures.diff)，每处都有 `SeedArc local change` 注释。没有报给上游。
  - 输出缓冲太小时 `Storage` 会终止程序：改成 `IsHealthy()` 返回 false，由调用者返回失败。
  - 写交流系数时忽略了写入失败，会把坏数据报成功：改成返回失败。
  - 直方图归一化和解码器里会终止程序的检查：改成返回失败，或去掉走不到的那两处。
  - `BrotliEncoderCompress` 内存不足时会悄悄改写成未压缩的流，字节就会随机器变：改用同样参数的流式接口。编码、解码时 Brotli 内存不足都抛 `std::bad_alloc`。
- **构建集成**（`core/CMakeLists.txt`）：静态库 `seedarc_brunsli`，C++17，定义 `BRUNSLI_DISABLE_LOG`；MSVC 用 `/fp:precise`，其他编译器用 `-ffp-contract=off`。模糊测试构建同样插桩。
- **要留意**：`BRUNSLI_DCHECK` 只在 Debug 构建里终止程序，Release 里不检查。
- **更新方法**：升级会改变打出的字节，必须开新的映射修订（ADR-0038 第 3 节）。
  1. 解开两份源码包，运行 `python -I vendor.py <brunsli 目录> <brotli 目录>`；打过补丁的文件不会被覆盖，要手工重放。
  2. 加 `--check` 核对。当前结果：66 个文件，0 处不同，0 个多余；上游清单 SHA256 `ab6cdc8160d8eb054daa392188ce366c4e55db929ad9b13a3e45aa6c7da6d256`。`--check` 不比较打过补丁的 7 个文件。
  3. 跑 `codec.jpeg`、`solid.photos`、消毒器和 `jpeg` 模糊测试。
- **验证**：见 ADR-0038 第 12 节。
