# 服务器批次 2026-12-14：拼包与拆包（CORE-SPLICE）的长跑（splice-servers）

- 日期：2026-12-13 16:58 UTC 起（本机已是 12-14）；主 Agent（Claude）。用户："可以跑一些长的测试，或者多跑一些测试"（本机暂停长测试，可以构建）。
- 代码：`main` `218a6eb`（拼包拆包 `513359d` + GCC 结果记录），三台用同一份 `git archive`（HANDOFF §6.4 的路径，3 111 496 B，SHA256 `2dfa3ee8…`）。
- 状态：印度**完成，判定不通过**（1 项：1024 个输入拼接失败，实现缺陷，已在本机修复，见下文）；us2 **完成，判定通过**；hk1 运行中。

## 前置（不属于本批次）

- us2 Sanitizer（任务 `20261213T150133Z-ad4f5838`，同一份源码）：GCC 14 全量 49/49，ASan+UBSan 36/36，TSan 8/8，报告 0。已记进 ADR-0020。

## hk1：`20261213T165844Z-3c4d6c09`（[hk1_task.sh](hk1_task.sh)）

- 程序：WSL 从 `218a6eb` 编，Clang 21.1.8，libFuzzer + ASan + UBSan，RelWithDebInfo，`-static-libstdc++ -static-libgcc`，只编 fuzz 目标，0 警告，所需 glibc 最高 2.38。包 `hk1-pkg-218a6eb.tgz` 8 657 533 B（SHA256 `15fdbf1e…`），切 4 块 rclone 上传，13.5 s，哈希核对通过。
- 只跑 solid 36 000 s（frame 没改；path 在 us2）。限制同前：每个输入 30 s、RSS 800 MB、malloc 600 MB、输入 16 KiB。
- 种子 168 个：`fuzz/corpus/solid`、`tests/golden/v1-bad`、rev5 hk1 合并后的语料，以及 7 个新做的小多代包（`splice-small-*`：3 代追加、与修订 4 配方的包拼成 4 代、拆出其中几代，都小于 4 KiB）。原因：语料里的拼包样本 `core-v1-spliced.sarc` 有 114 KB，超过 16 KiB 会被截断。
- 判定：0 个崩溃 / 超时 / 内存超限产物，退出码 0。

## us2：`20261213T165925Z-55fe9788`（[us2_task.sh](us2_task.sh)）

1. Clang 20 Release 全量 CTest，0 警告；`golden.v1.reproduce` 把 Clang 加进逐字节复现金样本的编译器（已有 MSVC、GCC 15、GCC 14）。
2. 本机编 Clang 20 libFuzzer + ASan + UBSan，两条并行各 28 800 s：solid 输入上限 128 KiB（RSS 900 / malloc 700 MB），path 4 KiB（400 / 300 MB）。种子同 hk1，`-seed=20261214`。
- 判定：0 警告、CTest 全过、0 个 fuzz 产物。

## 印度：`20261213T170212Z-21f7f15d`（[task.sh](task.sh)、[splice_task.py](splice_task.py)）

- 构建：固定工具链 GCC 14（任务 `20261123T123105Z-d5596074`），Release，0 警告，短 CTest（`solid.archive`、`cli.*`、`golden.*`）。
- 数据：dup-local-dev-r1 的 dev 树，逐文件 SHA 核对。
- 成对（cargo、rustup）× fastest / medium / smallest：分别打包 A、B；`--check` 通过且不写文件；A + A 被拒；`--jobs 1`、`--jobs 4`、`--memory-budget 256 MiB` 拼出的字节相同；拆出代 0、代 1、两代分别等于 A、B、拼好的包；verify；把 B 追加进 A 作对照（时间与字节，只作信息）。
- 整棵树分两半（按字节平衡，约 545 MB）× medium / smallest：同样的恒等；medium 再解出拼好的包，逐文件对照清单。
- 代数上限：1024 个单文件包拼成一个（接受）、verify、拆出 512 个奇数代、再拆回第 1 代与原包逐字节相同；1025 个被 `--check` 拒绝。
- 每条命令记墙钟、CPU、峰值 RSS（wait4）。判定只看字节恒等、拒绝和构建 / CTest；时间与内存是测量，不设门槛。

## 结果

### 印度：判定不通过（72 项检查 71 项通过），用时 1 131 s

- 构建 0 警告，短 CTest 通过。原始数据 [raw.jsonl](results/india/raw.jsonl)（每条命令的墙钟、CPU、峰值 RSS），日志在 `results/india/`，服务器路径换成了 `<task-root>`。
- "整树两半"实际几乎就是 cargo 和 rustup 两个池（两半 268 / 276 MB），和成对的规模相当，没有测到更大的包。这是设计时没核对池的构成。
- 每一档：`--check` 0.1 s、不写文件；A + A 被拒；`--jobs 1` / `--jobs 4` / 预算 256 MiB 拼出的字节相同；拆出代 0、代 1、两代分别与 A、B、拼好的包逐字节相同；verify 通过；把 B 追加进 A 得到的包与拼出的包**逐字节相同**（五组都是）。medium 那组解出 16 258 个文件，与清单逐一相同。

| 组 / 档 | A + B 打包 | 拼包 j1 | 拼包 j4 | 拼包 j4 + 预算 | 拆出一代 j4 / j1 | verify j4 | 追加 B |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 成对 fastest（29.1 + 69.5 MB） | 2.1 s | 1.4 s / 55 MB | 0.8 s / 307 MB | 0.8 s / 269 MB | 0.4 s / 0.9 s | 0.5 s | 1.6 s |
| 成对 medium（20.0 + 48.1 MB） | 69.4 s | 4.5 s / 83 MB | 1.6 s / 397 MB | 1.7 s / 437 MB | 1.0 s / 3.3 s | 1.2 s | 32.4 s |
| 成对 smallest（17.6 + 41.6 MB） | 237.2 s | 4.8 s / 515 MB | 5.1 s / 515 MB | 4.9 s / 515 MB | 2.8 s / 3.0 s | 2.7 s | 112.4 s |
| 两半 medium（20.0 + 49.7 MB） | 73.6 s | 4.3 s / 84 MB | 1.8 s / 378 MB | 1.8 s / 434 MB | 1.2 s / 3.1 s | 1.6 s | 35.5 s |
| 两半 smallest（17.6 + 43.2 MB） | 250.3 s | 5.0 s / 549 MB | 5.0 s / 549 MB | 5.1 s / 549 MB | 3.0 s / 3.0 s | 2.9 s | 122.0 s |

（括号里是两个包压缩后的大小；"/ MB" 是峰值 RSS；每项只跑一次，时间只作量级参考。）

- **失败：1024 个单文件包拼接**，`archive 1022: cannot open the archive`，退出码 5。原因是计划阶段把每个输入的文件流一直开着：1021 个归档加标准输入、输出、错误，正好是 Linux 默认的 1024 个描述符。Windows 上 MSVC 的 `ifstream` 走 C 运行库的流（默认上限 512），同样会失败（本机用植入缺陷核对过）。1025 个被 `--check` 按 `resource_limit` 拒绝，正确。
- **待查（不算失败）**：内存预算 256 MiB 时峰值 RSS 仍为 269–549 MB。smallest 单线程就要约 515 MB（一个帧的解码本身），可以理解为预算低于一个解码器所需时仍开 1 个；但 medium 加预算比不加多约 40 MB（437 对 397 MB，只测一次），要先看 `decode_options` 的规则再下结论。

### 修正（本机，2026-12-14）

- `core/solid/splice.cpp`：读完索引即关闭输入；写出时逐个重新打开，并核对大小和索引与计划时相同（否则 `io_error`）。`container.hpp` 给 `Index` 加默认 `operator==`。新测试：`max_generations` 个输入拼接并拆回最后一个；预检之后换掉一个输入被拒且无输出。
- 验证：MSVC Release 0 警告，`solid.archive`、`cli.splice`、`fuzz.replay.solid` 通过；植入缺陷（去掉关闭）时新测试失败 2 项；WSL GCC 15.2 0 警告，7 项通过。修正没有上服务器重跑。

### us2：判定通过

- Clang 20 Release 0 警告，全量 CTest 49/49，`golden.v1.reproduce` 通过：金样本现在在 MSVC、GCC 15、GCC 14、Clang 20 上都逐字节复现。
- fuzz 各 28 800 s：solid（输入上限 128 KiB）4 223 817 次，峰值 RSS 640 MB，语料 168 → 233，合并后 137；path 70 646 280 次，峰值 218 MB，语料 786 → 8 543，合并后 891。0 个产物，两路退出码 0。合并后的 path 语料在 `results/us2/corpus-min-path.tar.gz`；solid 语料 2.35 MB（输入可到 128 KiB），只留在本机 `research/local/`，不进 Git。

### hk1

（运行中）