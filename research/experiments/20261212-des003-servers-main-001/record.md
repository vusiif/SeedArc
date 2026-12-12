# DES-003 服务器检查：us2 全量 + sanitizer，hk1 fuzz + TSan（des003-servers）

- 日期：2026-12-12（服务器时间 2026-12-11 17:09 UTC 起）；用户："先给几个服务器派长任务吧，可以在本机进行短暂的构建和收集测试集"，分派方案和三处上传都选推荐项。
- 目的：DES-002 方案 A 和 DES-003 P1–P4（并行解码、多线程写出、多线程发布前核对、CLI `--jobs`）此前只在 WSL 和本机 MSVC 上跑过 sanitizer，没有在服务器上验过。
- 状态：**已结束并取回**（2026-12-12）。hk1 通过；us2 除 ASan `solid.archive` 被 900 s 截停外通过。

## 被测代码

- `main` = `1de8de1`（含 `676d469`、`1c0d0c3`、`30f6606`、`6d09d01`）。
- hk1 的 fuzz 程序另含一处改动 [solid_fuzz.diff](solid_fuzz.diff)（编译时未提交，之后提交为 `3cc7408`）：原来的 solid fuzz 目标用默认的 1 线程，走 `visit_sequential`，**碰不到 DES-003 的并行解码**。改为按输入长度的奇偶选 1 或 2 线程，同一输入总走同一条路径，两条路径都被 fuzz。本机 WSL 冒烟：种子 88 个（49 个奇数长度），60 s 执行 27 330 次，0 产物，覆盖 1213 条边（上一轮 `914bc33` 的 2 h 是 1080 条）。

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

## 结果（2026-12-12 取回）

取回：us2 14 681 B（9.6 s），hk1 116 839 B（3.6 s），SHA256 由任务客户端核对，计时已记进传输日志。复制进 [results/](results/) 的文件已把服务器路径换成占位符。

### us2：退出码 1，**一项被 CTest 时限截停，其余通过**

- 17:09–18:52 UTC。机器：Intel，3 个处理器线程，无 AVX2（[toolchain.txt](results/us2/toolchain.txt)）。
- GCC 14 Release：0 警告，全量 CTest **46/46** 通过，1935 s。
- Clang 20 ASan + UBSan：0 警告，**32/33**，sanitizer 报告 0。`solid.archive` 在 900.19 s 被 CTest 的 TIMEOUT 截停，截停前没有任何输出（这个测试只在失败时打印）。
  - 按用户的超时规则，900 s 只是软限额，硬上限应是 max(3 × 900, 900 + 1800) = 2700 s。这次是被软限额直接截停，**不能算失败，也不能算通过**。
  - 推测：DES-003 给 `solid.archive` 加了多组多线程解压用例。同一测试在 TSan RelWithDebInfo 下用了 287 s，ASan Debug、3 线程的 us2 上更慢，越过 900 s 说得通。未验证。
  - 待办：在 us2 上单独重跑 ASan `solid.archive`，`--timeout 2700`（要上传源码包，先问用户）。另可考虑把该测试的 CTest TIMEOUT 在 sanitizer 构建下放宽。
  - **补跑（2026-12-12，本机）**：WSL（Ryzen 7840H）在 `a2ea102` 上用 Clang 的 Debug ASan+UBSan 构建（0 警告），`taskset -c 0-2` 限 3 核，在软超时包装下（软 900 s、硬 2700 s）直接运行 `seedarc_solid_tests`。**571 s 通过**，ASan / UBSan 无报告（`halt_on_error=1`、`detect_leaks=1`）。说明 us2 上是慢而不是挂住。注意 `ctest --timeout` 盖不过测试自己的 TIMEOUT 属性，所以 CTest 时限已改为 2700 s（`tests/CMakeLists.txt`，即 3 × 900 s）。us2 自身的复核留到下次服务器全量。
- Clang 20 TSan：0 警告，**7/7** 通过（`solid.archive` 287 s、`solid.many_files` 60 s，其余都在 5 s 内），报告 0。

### hk1：退出码 0，**通过**

- 17:09–22:14 UTC。
- TSan：`safe_output`、`solid.archive`、`solid.many_files` 退出码都是 0，报告 0。
- fuzz（ASan + UBSan）：
  - solid：14 400 s，执行 2 223 255 次（约 154 次/s），RSS 峰值 402 MB，覆盖 1216 条边（上一轮只走顺序路径，1080 条）；语料 88 → 117，精简后 74。
  - path：3 600 s，执行 2 308 600 次，RSS 峰值 412 MB；语料 786 → 2589，精简后 798。
  - 崩溃、超时、内存超限产物共 0 个。
- 精简语料在 results 里，没有并回 `fuzz/corpus/`。

### 结论

DES-003 在服务器上：GCC 全量、TSan（us2 多核和 hk1 单核）、并行解码路径的 fuzz 都通过，ASan / UBSan 除 `solid.archive` 未跑完外都通过、没有报告。`solid.archive` 的 ASan 已在本机补跑通过（571 s，3 核），见上面的补跑。
