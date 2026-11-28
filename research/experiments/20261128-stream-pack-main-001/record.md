# 流式 recipe-pack（DEV-048）

2026-11-28，主 Agent（Claude），无委派。状态：执行者报告，**未经独立审计**。不改格式、配方；归档字节不变。

## 问题

DEV-045 显示，在 6 GB 的机器上，内存是线程数的瓶颈：研究工具把整棵树读进内存，`--jobs auto` 的"常驻 + 预留"约为输入的两倍（"全部"树约 1.1 GB）。HANDOFF 第 7 节第 4 步要求把输入改成流式、帧缓冲有界。

## 做了什么

- **范围**：只有 `recipe-pack`（全新的单代固实配方包，速度矩阵测的就是它）改成流式。追加、合并、旧的 pack / bounded 模式仍是内存路径。
- **[stream_pack.hpp](../../tools/stream_pack.hpp)**（新）：
  - `list_tree`：与 `read_tree` 相同的枚举、过滤、排序和上限，只记路径和大小；
  - `StreamFiles`：第一遍按 1 MiB 块读每个文件算 CRC32C，去重候选按块比较；编码某帧时才从磁盘读入成员，并核对大小与第一遍的 CRC，不符就报"input changed while packing"失败；
  - 帧按顺序写进 `OUT.partial`；写完把包读回（只有压缩后的大小），逐帧解码，与磁盘上的文件逐字节比较；通过后确认 OUT 仍不存在，再改名。失败时删除自己的 `OUT.partial`；已有的 `OUT.partial` 不碰，直接拒绝。
- **[append4_study.cpp](../../tools/append4_study.cpp)**：`encode_pending` 的固实部分抽成模板 `encode_solid`，输入（`MemoryFiles` / `StreamFiles`）和帧的去向（留在内存 / 写盘）作为参数，分帧、去重、并行规则只有一份。
  - 并行时按帧顺序交付：流式下在途帧不超过 worker 数，等待写出的帧有上界；内存路径不设窗口，行为与之前相同；
  - 出错时仍报告帧顺序里第一个失败的帧（与串行一致）；
  - 流式下 `--jobs auto` 的预留项为 0（[ADR-0009](../../../docs/decisions/0009-solid-encode-worker-budget.md) 补记）。
- `append_common.hpp`：`initial_grouping` 拆出 `grouping_by_bytes`，流式路径用路径和大小调用同一段排名逻辑。
- `finish_container` 增加 `base` 参数（之前写出的字节数）。
- **顺带修复（旧问题）**：`read_tree` 构造目录迭代器出错时（比如输入目录不存在）没有检查，会当成空树打出空包；现在报"cannot enumerate input"。`list_tree` 同样检查。
- `recipe-pack` 的 JSON 新增 `"input_mode":"streamed"`；`pack_wall_ms` 现在包含读输入（流式下读和编码交错，分不开），不含写后校验。

## 测试

- `check_solid_recipe.cmake` 新增一段：
  - 4 种情形（新夹具 `many` 的 6 × 7 MiB 三帧两线程，`big` 的多组，dedup 树的 `--jobs 3`，dedup 整体帧）：报告 `streamed`，没有残留 `.partial`，输出与 `consolidate`（内存路径重建）逐字节相同；
  - OUT 已存在：拒绝且原文件不变，无 `.partial`；已有别人的 `OUT.partial`：拒绝，不写 OUT，`.partial` 内容不变；输入目录不存在：拒绝，不写任何文件。
- 原有用例（`--jobs` 1 / 2 / 5 / auto 与默认逐字节相同、各种拒绝、dedup、trailer 等）全部照旧通过。
- **构建与测试**：MSVC Release 0 警告、CTest 50/50；WSL GCC Release 0 警告、51/51；Clang ASan+UBSan 0 警告、全量 51/51、0 个 sanitizer 报告；`check_bounded_solid` 固定包哈希不变（GCC = DEV-045 参考）。
- 未做：fuzz 未重跑（读取端未改）；CLion 未运行；"输入在打包中被改动"只靠代码检查和读回校验，没有做并发改文件的自动测试。

## 本机测量（"全部"树 545 MB，AMD Ryzen 7 7840H，MSVC Release）

旧 = commit `8173633` 之前的内存路径工具（逐位 CRC），新 = 流式工具（含 slice-by-8 CRC）。`--jobs auto` 用印度的 50% 预算（`--memory-budget 3106502656`）模拟。每格一次，除注明外。

| 配方 | 线程 | 字节 SHA 前缀 | 峰值 MiB 旧 → 新 | auto 选择 旧 → 新 |
| --- | --- | --- | ---: | --- |
| 9e 32 MiB 帧 | 4 | `519466674BA9`（相同） | 2 138–2 240 → **1 392–1 398**（3 次） | — |
| 9e 64 MiB 帧 | auto | `75E12C0D42DF`（相同） | 2 043 → 1 847 | 2（内存）→ **3**（内存），预留 491 MB → 0 |
| 9e dict128 128 MiB 帧 | auto | `D4B5FFE7291F`（相同） | 2 206 → **1 441** | 1 → 1（每 worker 估算 1.68 GB，两个已超 3.1 GB 预算） |
| 9e dict256 整体 | 1 | `D74EF08B6467`（相同） | 4 161 → **3 643** | — |

- 时间：32 MiB 帧 4 线程交替各 3 次，整次调用旧 100.0 / 110.6 / 106.6 s，新 90.3 / 97.7 / 107.0 s，流式没有变慢。本机噪声大（同一工具两轮差可达 15%），单次的整体帧、64 MiB 数字不作速度结论；多读两遍输入在本机只需约 1 s/遍（Python 热缓存下读完 16 258 个文件测得 0.99–1.1 s）。
- 帧越小，省得越多（32 MiB 帧 −35%）：少掉的是整树副本（545 MB）和全部编码帧。整体帧只少 12%：它本来就要拼一份 545 MB 的整帧，再加 LZMA2 编码器约 2.7 GB。
- 印度上的效果（真实 50% 预算、4 核）尚未测；本次印度复测（DEV-047）用的是流式之前的 `813679f`。

## 限制

- 只有 `recipe-pack` 流式；`verify` / `extract` 仍把整包读进内存（压缩后的大小）。
- 整体帧的峰值主要是编码器和整帧本身，流式读入帮不上；要再降只能换小帧或更小字典。
- 写出用 `std::ios::noreplace` 独占创建 `.partial`；改名前再查一次 OUT 是否存在，两步之间仍有极小的竞争窗口（与原有 `write_new` 同级）。
