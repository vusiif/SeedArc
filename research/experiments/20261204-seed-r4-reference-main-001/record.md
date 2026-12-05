# Seed 映射修订 4 的 MSVC 参考哈希

- 日期：2026-12-04
- 执行：主 Agent（Claude）
- 代码：`71bef1a` 加未提交的工作区改动（P6 格式版本 1，以及 ADR-0015 映射修订 4 的实现）
- 用户要求："Yes, start it"（实现 ADR-0015）。只在本机运行，没有上传或下载。

## 问题

`research.core_identity` 要求研究工具对 DEV-059 各例写出的包，与已提交的 MSVC 参考哈希相同。这些参考在 [20261129-dev058-verify-main-001](../20261129-dev058-verify-main-001/msvc-reference.json) 里，是映射修订 3 下写的。修订 4（[ADR-0015](../../../docs/decisions/0015-dense-seed-mapping.md)）改了 GEN 记录里的映射修订号和 Seed 值，所以包的字节必然改变。按 ADR-0015 第 9 条，旧记录作为历史保留，不改写；这里为修订 4 重做一份参考。

## 方法

- 工具：`build/msvc-sdk` 的 Release `seedarc_append4_study`（MSVC，LZMA SDK 26.06，liblzma 5.8.4，Zstandard 1.5.7）。
- 脚本：[make_reference.py](make_reference.py)，用法 `make_reference.py TOOL WORK OUT_JSON`。它用 `recipe_fixture.py big / far` 和 `bounded_fixture.py` 生成同样的确定性输入树，对 `check_core_identity.cmake` 第 1 节的 10 个例子各跑一次 `recipe-pack seed`（1 个 worker），记 SHA-256。
- 命令：`python -I -B research/experiments/20261204-seed-r4-reference-main-001/make_reference.py <tool> <新的空目录> research/experiments/20261204-seed-r4-reference-main-001/msvc-reference.json`，用时 101 s。

## 结果

- [msvc-reference.json](msvc-reference.json)：10 个例子。和以前一样，`big-6-sdk-16MiB-j1` 与 `-j2` 的哈希相同。
- `research.core_identity` 用这份参考通过：各例的研究包等于参考值，core 与研究工具的 GEN 和帧逐字节相同，两边都能自行校验；五档按名字打包，与研究工具 `recipe-pack` 的结果一致。

## 限制

- 这份参考是用被测的同一份代码生成的，所以它只防以后的漂移和跨工具链差异，不能证明修订 4 是对的。修订 4 本身的正确性由 `solid.archive` 证明：穷举全部 74 472 个编号的往返，统计整个字段空间里的合法配方数，并核对手算的固定向量。
- 没有直接证明帧字节与修订 3 时相同：旧包已经无法再生成，旧参考是整包哈希，trailer 又经过 zstd 压缩，所以不能只把 GEN 改回去再比。从代码上看，这次改动只涉及 Seed 的编号、GEN 的修订号和 Seed 字段，以及读取端的规范性检查；编码路径没有改动。
- 只在 MSVC 上生成。Linux 上的 GCC / Clang 是否与它一致，留到下一次远端运行核对。
