# DES-003 服务器检查：us2 全量 + sanitizer，hk1 fuzz + TSan（des003-servers）

- 日期：2026-12-12（服务器时间 2026-12-11 17:09 UTC 起）；用户："先给几个服务器派长任务吧，可以在本机进行短暂的构建和收集测试集"，分派方案和三处上传都选推荐项。
- 目的：DES-002 方案 A 和 DES-003 P1–P4（并行解码、多线程写出、多线程发布前核对、CLI `--jobs`）此前只在 WSL 和本机 MSVC 上跑过 sanitizer，没有在服务器上验过。
- 状态：**两个任务运行中**，结果未取回。

## 被测代码

- `main` = `1de8de1`（含 `676d469`、`1c0d0c3`、`30f6606`、`6d09d01`）。
- hk1 的 fuzz 程序另含一处未提交改动 [solid_fuzz.diff](solid_fuzz.diff)：原来的 solid fuzz 目标用默认的 1 线程，走 `visit_sequential`，**碰不到 DES-003 的并行解码**。改为按输入长度的奇偶选 1 或 2 线程，同一输入总走同一条路径，两条路径都被 fuzz。本机 WSL 冒烟：种子 88 个（49 个奇数长度），60 s 执行 27 330 次，0 产物，覆盖 1213 条边（上一轮 `914bc33` 的 2 h 是 1080 条）。

## us2：`20261211T170914Z-e9a80a75`

- 脚本 [us2_task.sh](us2_task.sh)，由 v1 冻结检查的 us2 脚本改来：
  1. GCC 14 Release，0 警告，全量 CTest；
  2. Clang 20 ASan + UBSan：全部产品测试、golden、`research.core_identity`；
  3. Clang 20 TSan：`solid.archive`、`solid.many_files`、`filesystem.safe_output`，以及跑 extract / verify `--jobs` 的 `cli.round_trip`、`cli.tiers`、`cli.generations`、`cli.constraints`（比冻结检查多了前两项和 `safe_output`）。
- 输入：`source.zip`（`git archive 1de8de1`，按 HANDOFF §6.4 的路径加 `research/experiments/20261204-seed-r4-reference-main-001`；2 013 732 B，1116 个条目，SHA256 前缀 `9fe9394d60ca`，`.cpp` 无 CR），`task.sh`。prepare 上传 2 018 476 B，13.1 s。
- 独占，上限 5 h，磁盘 4 GiB。预计约 2.5 h。
- **判定**：三套构建 0 警告；三套 CTest 全部通过；ASan / UBSan / LSan 与 TSan 报告为 0。

## hk1：`20261211T170913Z-2a9f4377`

- 程序在 WSL `~/SeedArc-tune`（已对齐到 `1de8de1`，再复制上面的 fuzz 改动）编译，Clang 21，RelWithDebInfo，`-static-libstdc++ -static-libgcc`，0 警告，所需 glibc 最高 2.38（hk1 是 2.39）：

  | 程序 | 构建目录 | 字节 | SHA256 前缀 |
  | --- | --- | ---: | --- |
  | `seedarc_fuzz_solid` | `build/hk-fuzz`（libFuzzer + ASan + UBSan） | 10 370 768 | `14d21941357abab3` |
  | `seedarc_fuzz_path` | 同上 | 4 789 488 | `f816bf08353a17fa` |
  | `seedarc_safe_output_tests` | `build/hk-tsan`（C / C++ 都 `-fsanitize=thread`） | 6 008 992 | `385d18e0a7e38358` |
  | `seedarc_solid_tests` | 同上 | 17 441 608 | `d184788978cdfd77` |

- 种子：`fuzz/corpus/solid` 加 `tests/golden/v1-bad/*.sarc` 共 88 个；`fuzz/corpus/path` 786 个。
- 包 `hk1-pkg.tgz`：13 139 390 B，SHA256 `3701d1dd…62ba`。切成 7 块（2 MiB），rclone 8 路并行传到 hk1 `~/seedarc-data/hk1-pkg-20261212/`，10.7 s，哈希核对通过；服务器上拼回后 SHA256 一致。prepare 另传 `task.sh`、`pkg.sha256`，3 154 B，1.2 s。
- 脚本 [hk1_task.sh](hk1_task.sh)：TSan 三项（每项硬上限 3600 s），然后 fuzz solid 14 400 s、path 3 600 s，再合并语料。安全限额与上一轮相同：每个输入 30 s、RSS 800 MB、单次分配 600 MB、输入 16 KiB，都是硬限制。
- 独占，上限 8 h。预计约 5.5 h，在 06:00 UTC 自动升级窗口之前结束。
- **判定**：TSan 三项退出码 0、报告 0；两个 fuzz 目标正常结束，崩溃、超时、内存超限产物共 0 个。
- 已知限制：hk1 只有 1 个 vCPU，TSan 看到的线程交错比多核少（us2 的 TSan 补这一点）；上一轮 solid fuzz 的覆盖几分钟后就饱和。

## 结果

未取回。取回前先问用户（写明大小）。
