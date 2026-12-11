# hk1：读取端 fuzz 与 TSan（hk1-fuzz-tsan）

- 日期：2026-12-11；用户："跑 fuzz 加 TSan"。
- 目的：对 FIX-001、FIX-002、DES-001 改动过的读取端做较长的 fuzz，并补上 REF-003 当时没做的 TSan。

## 被测程序

- 代码：`914bc33`（main）。在 WSL 的 `~/SeedArc-tune` 里编译，Clang 21，RelWithDebInfo，`-static-libstdc++ -static-libgcc`，0 警告，所需 glibc 符号最高 2.38（hk1 是 2.39）。
  - fuzz：`build/hk-fuzz`，libFuzzer + ASan + UBSan；`seedarc_fuzz_solid` 9 400 928 B（SHA256 前缀 `c1f0671c895052b3`），`seedarc_fuzz_path` 4 789 488 B（`f816bf08353a17fa`）。
  - TSan：`build/hk-tsan`，C 和 C++ 都加 `-fsanitize=thread`；`seedarc_safe_output_tests` 5 992 712 B（`862febbe1734a25b`），`seedarc_solid_tests` 16 387 208 B（`cc19926dec786e61`）。
- 种子：该提交的 `fuzz/corpus/solid` 和 `tests/golden/v1-bad/*.sarc`，共 88 个；`fuzz/corpus/path`，786 个。
- 包 `hk1-pkg.tgz`：12 449 393 B，SHA256 前缀 `a65f3b775367`。
- 本机冒烟：WSL 里 TSan 跑 `filesystem.safe_output`、`solid.archive`、`solid.many_files`，3/3 通过，没有 ThreadSanitizer 报告，42 s。

## 方法

见 [hk1_task.sh](hk1_task.sh)：
1. TSan：三项测试直接调用测试程序（与 CTest 的命令相同），`halt_on_error=1`，每项硬上限 3600 s。
2. fuzz：solid 7200 s，然后 path 1800 s，然后合并语料。安全限额与 v1 冻结检查相同：每个输入 30 s、RSS 800 MB、单次分配 600 MB、输入 16 KiB，都是硬限制。

**判定**：TSan 三项退出码都为 0、报告为 0；两个 fuzz 目标都正常结束，崩溃、超时、内存超限产物共 0 个。

## 运行

- 上传：包切成 6 块，每块 2 MiB，rclone 8 路并行上传到 hk1 的 `~/seedarc-data/hk1-pkg-20261211/`，51.8 s，哈希核对通过。任务启动时拼回并核对 SHA256。另由任务客户端上传 `task.sh` 和 `pkg.sha256`，3 326 B，2 s。
- 任务 `20261211T072221Z-80c8b773`，07:22 UTC 启动，独占，上限 4 h。预计约 10:05 UTC 结束，在每日自动升级窗口（06:00 UTC）之前。

## 结果

任务 07:22–09:54 UTC，退出码 0。取回 108 410 B，4.4 s，SHA256 由 `hk1_task.py fetch` 核对。按预先登记的判定：**通过**。

- 包拼回后 SHA256 核对 OK；四个程序的哈希与上文一致。机器：hk1，1 vCPU，约 1 GB 内存，glibc 2.39。
- TSan：
  - `safe_output`：退出码 0，报告 0；
  - `solid.archive`：退出码 0，报告 0，62 s；
  - `solid.many_files`：退出码 0，报告 0，28 s。
- fuzz（ASan + UBSan）：
  - solid：7201 s，执行 1 949 469 次（约 270 次/s），RSS 峰值 345 MB，覆盖 1080 条边；语料 88 个种子变成 98 个，合并精简后 65 个。
  - path：1800 s，执行 1 235 576 次，RSS 峰值 422 MB；语料 786 变成 1912，精简后 837 个。
  - 崩溃、超时、内存超限的产物共 0 个。
- 保存在 [results/](results/)：合并日志、TSan 日志、fuzz 日志（gzip）、合并日志、精简语料、`received.sha256`、`machine.txt`、`ldd.txt`。服务器上的家目录路径已换成 `<home>`。

**限制**：
- hk1 只有 1 个 vCPU，TSan 看到的线程交错比多核机器少。
- solid fuzz 的覆盖很快饱和：开始几分钟后到第 7200 s，只新增了 3 条边，有一段约 4000 s 完全没有新增。再延长时间的收益有限。
- 精简语料没有并回 `fuzz/corpus/`。
- 远端任务目录和 `~/seedarc-data/hk1-pkg-20261211/` 的碎块还没有清理。2026-12-12 用户同意后都已清理（任务用 `clean --receipt`）；最小化语料不并进 `fuzz/corpus/`。