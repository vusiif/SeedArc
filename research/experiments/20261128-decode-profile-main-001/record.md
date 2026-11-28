# 解码为什么比同库 xz 慢（DEV-046）

2026-11-28，主 Agent（Claude），无委派。状态：执行者报告，**未经独立审计**。先剖析（临时补丁已还原），随后按用户决定实施 slice-by-8，见文末"修复"。

## 问题

[DEV-045](../20261128-speed-matrix-main-001/record.md) 里，SeedArc 的纯解码（`verify` 报告的 `decode_wall_ms`，不含读源树）比同一个 liblzma 5.8.4 的 `xz -dc` 慢 2–3 倍（"全部"树 8.0–9.6 s 对 3.5 s），而且与帧大小无关。哪里慢？

## 方法

1. 读解码路径（`research/tools/append4_study.cpp`）：
   - `parse()` 先用 `scan()` 走一遍所有记录，逐条校验记录 CRC32C（`:291`），记录里包括压缩后的帧，所以要对整个包体（约 74 MB）算一遍 CRC；
   - `visit_decoded()` 每帧用 `lzma_raw_buffer_decode` 一次解完（`core/codec/dictionary.cpp:403`，没有多余拷贝），再对每个文件的原文算 CRC32C（`:1372`），即对 545 MB 原文再算一遍；
   - `byte_exact()` 只多一次 `std::ranges::equal`。
   - CRC32C 的实现在 `core/archive.cpp:31`：**逐位算法**，每个字节 8 次移位 / 条件异或。
2. 微基准 [crc_bench.cpp](crc_bench.cpp)：256 MiB 伪随机数据，比较原样复制的逐位循环和 slice-by-8 查表（两者结果相同 `368740f2`），MSVC Release（VS 2026，`/O2` 默认 Release 配置），各跑两次。
3. 真实归档对照：本机 "全部"树（dup-local-dev-r1，545 MB），`--jobs auto recipe-pack seed solid/lzma2-9e/g1-r0/frame-32MiB/dedup`，得 73 797 342 B（与 DEV-045 印度结果逐字节同大）。同一个包：
   - 现行工具 `verify` 两次；
   - 把 `Crc32c::update` 临时改为单表查表（结果不变），只重建 `seedarc_append4_study`，`verify` 两次；
   - `git checkout -- core/archive.cpp` 还原、重建，再 `verify` 一次确认回到原值。
- 环境：本机 AMD Ryzen 7 7840H，Windows 10，MSVC Release（`build/dictstudy-check`），commit `8173633`，工作树除本目录外干净。

## 结果

| 测量 | 结果 |
| --- | --- |
| 逐位 CRC32C 吞吐 | 111–112 MB/s |
| slice-by-8 吞吐 | 2 446–2 503 MB/s（约 22×） |
| `verify` 解码，现行逐位 CRC | 8 008 / 8 075 ms（印度 DEV-045 同包 8 014 ms） |
| `verify` 解码，单表查表 CRC（临时补丁） | 4 196 / 4 095 ms，`byte_exact: true` |
| 还原后复测 | 8 002 ms |

- 按 112 MB/s 估算，"全部"树解码要算的 CRC（原文 545 MB + 包体约 74 MB）约 5.5 s，和我们与 xz 的差距（约 5 s）吻合。
- 只换成最简单的单表查表，解码时间就减半（8.0 → 4.1 s），剩下的 4.1 s 里主要是 LZMA 解码本身，已接近印度上 xz 的 3.5 s（不同机器，没有在本机对同一数据跑 xz，所以不做精确比较）。slice-by-8 还能再省一些（按微基准，查表版剩余的 CRC 时间应在 1 s 上下，未实测）。
- **结论：解码慢的主因是 CRC32C 的逐位实现，不是 LZMA，也不是研究工具的解析或拷贝。**

## 影响范围（读代码得出，未逐项实测）

- 同一个 `crc32c` 也用在：打包时对每个文件原文算 CRC（`append4_study.cpp:1675`，"全部"树约 4.9 s，占 DEV-045 快档 94 s 的约 5%、整体档 457 s 的约 1%）、写记录 CRC、单文件提取的校验，以及生产库 `core/` 的 M2/M3 归档路径（`archive.cpp`、`archive_index.cpp` 等）。
- CRC 值不会变，所以换实现不改格式、不影响旧包。

## 修复：slice-by-8（用户 2026-11-28 "换成 slice-by-8"）

- **实现**（`core/archive.cpp`）：`Crc32c::update` 改为 slice-by-8。8 张表在编译期由逐位定义生成（`constexpr`）；输入按小端逐字节拼成 32 位字，没有非对齐读取，也不依赖主机字节序；不足 8 字节的尾部用单表。接口、初值、结果都不变，所以不改格式，旧包照常读。没有用 SIMD / 硬件 CRC 指令。
- **测试**（`tests/archive_tests.cpp`）：保留 `"123456789"` → `0xe3069283` 与空输入；新增 RFC 3720 B.4 的 32 个 0x00 → `0x8a9136aa`、32 个 0xff → `0x62a8ab43`；新增与逐位定义的对照（起始偏移 0–7 × 长度 0–300，以及 4096 字节长段）、任意切点分两次 `update` 与一次性相同、逐字节 `update` 与一次性相同。
- **验证**：
  - MSVC Release（`build/dictstudy-check`）0 警告，CTest 50/50；
  - WSL GCC Release 0 警告，CTest 51/51；Clang ASan+UBSan 0 警告，**全量** CTest 51/51，0 个 sanitizer 报告；
  - 写包交叉检查：GCC 与新 MSVC 的固定包哈希都与 DEV-045 参考（改动前的 MSVC）逐个相同；
  - 同步方式按 HANDOFF：临时索引 + `commit-tree` 到 `refs/wip/drift`，WSL 取 FETCH_HEAD 后 detach，用完删除本机 ref。
- **复测**（本机，新旧工具交替各两次，同一个 73 797 342 B 的"全部"包）：

| | 旧（逐位） | 新（slice-by-8） |
| --- | ---: | ---: |
| `verify` 解码 ms | 8 434 / 8 118 | 3 473 / 3 381 |
| 打包 `pack_wall_ms`（32 MiB 帧，auto） | 30 704 / 32 042 | 26 633 / 26 216 |
| 打包进程墙钟 s（含工具自带的写后校验） | 41.7 / 43.1 | 32.9 / 32.5 |

  四次打包的输出逐字节相同，与原包同 SHA。解码约快 2.4×，打包墙钟约 −23%（本机核多，`--jobs auto` 用的线程多于印度，比例不能直接搬到印度）。
- 未做：印度复测（DEV-045 的解码数字仍是旧实现）；CLion 检查未运行；fuzz 未重跑（CRC 值不变，解析逻辑未改）。

## 限制

- 剖析只在本机做，用的是读代码 + 替换对照，没有用采样剖析器逐函数计时。
- 每种测量 2 次，未做统计。
- 打包端的影响按吞吐估算，未实测。
