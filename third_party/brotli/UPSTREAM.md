# Brotli 源码子集（Brunsli 的依赖）

[ADR-0038](../../docs/decisions/0038-photo-frames.md)（用户 2026-12-28 批准）。

- **用途**：只供 [Brunsli](../brunsli/UPSTREAM.md) 压缩 JPEG 的附带数据。它不是配方里的编解码器。
- **来源**：`https://github.com/google/brotli`，提交 `4508218e7fef90fa4273286f7a415065946f2c43`。源码包 SHA256 `4eb84b9699c985ef3cbdd75d4b7060f1462dba096e87ce7b052372c91398f628`。
- **保存的文件**：108 个：`LICENSE` 和 `c/common`、`c/dec`、`c/enc`、`c/include`。由 `../brunsli/vendor.py` 复制；上游清单 SHA256 `b2d52771248d28e97a8eb22187c6e654e16e6fd023c08cb957ec380eccce60b8`。
- **许可**：MIT，`LICENSE`。分发二进制时要附上，安装包已附。
- **本地修改**：无。
- **构建集成**：静态库 `seedarc_brotli`（`core/CMakeLists.txt`）。
- **要留意**：编码器的质量 6 在有 SSE2 或 NEON 时用另一种哈希表。没有这些指令的平台打出的字节可能不同，解压不受影响。没有在那样的平台上验过。
- **更新方法、验证**：同 Brunsli。
