# v1 冻结检查：us2 全量验收与 hk1 读取端 fuzz（v1-freeze-check）

状态：**计划已写，尚未运行**（2026-12-10）。负责人：主 Agent（Claude）。

## 来由

- 用户 2026-12-10 让 v1 冻结的准备工作先开始（STATUS FRZ-001，[ADR-0017](../../../docs/decisions/0017-freeze-format-version-1.md)"实施记录"）。
- 本机 MSVC 全量 42/42 通过；WSL GCC 15 写出的金样本字节与 MSVC 相同。
- 用户同日决定：本机暂停长任务；分工为"us2 验收，hk1 fuzz"。ADR-0017 第 6 项原定"us2 跑 2 h fuzz"，这次改到 hk1 跑，us2 专做验收，两边同时进行。

## 被测对象

- 分支 `v1-freeze-prep` 的提交 `c0ce437`（冻结准备 `4888a0a`，加上两个只改文档的提交）。
- 源码 zip：用 `git -c core.autocrlf=false archive` 从该提交打出，只含构建所需的目录。254 个条目，1 713 769 B，SHA256 前缀 `64c76276dce1`。.cpp 和脚本里都没有 CRLF。
- hk1 的 fuzz 程序在 WSL 的 `~/SeedArc-tune`（detached 在 `c0ce437`）里编译：
  - Clang 21.1.8，libFuzzer 加 ASan + UBSan，RelWithDebInfo，`-static-libstdc++ -static-libgcc`；
  - 0 警告，依赖的 glibc 符号最新是 2.38；
  - SHA256：`seedarc_fuzz_solid` 5476a697…，`seedarc_fuzz_path` 23a5813f…。后者与 hk1 第 2 次相同，因为 path 目标的代码没变。
- 种子语料：该提交的 `fuzz/corpus/solid`（20 个，含 5 个重新打包的 `core-v1-*` 和 `pre-freeze-experimental.sarc`）和 `fuzz/corpus/path`（7 个）。
- 包 `hk1-fuzz-pkg.tgz`：4 825 882 B，SHA256 前缀 `b9359aae6281`。

## 方法

**us2**（[us2_task.sh](us2_task.sh)，独占模式）：
1. GCC 14 Release：要求 0 警告；全量 CTest，其中包括 `golden.v1.decode` 和 `golden.v1.reproduce`。
2. Clang 20 ASan + UBSan（Debug）：全部产品测试、金样本测试和 `research.core_identity`。
3. Clang 20 TSan：`solid.archive` 和 4 个 CLI 往返测试。

与 P8 和 tier-fix 的 us2 检查相比，有两处不同：
- 加了金样本测试；
- 去掉了拆分树对照 MSVC 哈希的那一步。那份参照是冻结前的字节，现在头变了，参照已经作废；跨 CPU、跨编译器的逐字节核对改由 `golden.v1.reproduce` 来做。

**hk1**（[hk1_task.sh](hk1_task.sh)，独占模式）：
- 依次跑 fuzz `solid` 7 200 s、`path` 600 s，时长与 P8 相同；然后合并语料。
- 单个输入 30 s、RSS 800 MB、malloc 600 MB、输入最长 16 KiB，都与 DEV-051 相同，都是硬限制。

## 预先登记的判定

- **us2 通过**：
  - 三个构建都是 0 警告；
  - 所有测试通过，0 个 sanitizer 报告；
  - `golden.v1.reproduce` 在 GCC 14 Release 和 ASan 两个构建上都通过，即在没有 AVX2 的 Intel CPU 上，写出的金样本字节与 MSVC 相同。
- **hk1 通过**：两个目标都正常结束，退出码 0；崩溃、超时、内存超限的产物共 0 个。
- 任何一项不通过，都如实记录，查明原因之后再决定是否修改；不放宽判定。

## 限制

- us2 内存约 1.9 GiB，另有 2 GiB swap。金样本测试用 `--jobs 1`；`research.core_identity` 里的五档用 `--jobs auto` 打一棵小树，tier-fix 那次在 us2 上通过了。
- fuzz 只覆盖读取端的两个目标，时长 2 h 10 min。
- 两台机器都开着每日自动升级（06:00 UTC，随机延迟最多 1 h），见 hk1 双启动的记录。这次计划在那之前结束；如果启动推迟到会跨过这个时间窗，要先请用户暂停定时器。

## 运行经过

- 用户 2026-12-10 同意上传并启动（"同意上传并启动"）。两边各用自己的任务客户端 prepare（算上传），计时记进 `research/local/transfer-log.jsonl`：
  - us2：2 个文件，26.9 s；
  - hk1：2 个文件，3.5 s。
- us2 任务 `20261209T165555Z-f4347277`（独占，上限 5 h，磁盘 4 GiB）、hk1 任务 `20261209T165622Z-2f988164`（独占，上限 4 h），约 16:56 UTC（2026-12-09）同时启动；启动后约 1 分钟查看，两边都在运行。预计 us2 在 18:30–19:00 UTC、hk1 在约 19:10 UTC 结束，都在 06:00 UTC 的自动升级窗口之前。

- 12-10 用户同意取回两边结果（"同意取回两边"）。us2 14 804 B，11.1 s；hk1 168 514 B，6.2 s；都核对了 SHA256，计时已记进传输日志。两台远端的任务目录都还没有清理。

## 结果

### us2 第 1 次（`20261209T165555Z-f4347277`）：退出码 1，**判定未完成，不是冻结改动的问题**

- 机器：Intel Xeon E312xx（Sandy Bridge），3 核，**没有 AVX2**，内存 1 949 MiB；GCC 14.2.0，Clang 20.1.2，CMake 3.28.3。
- **GCC 14 Release**（16:56–17:20 UTC）：0 警告。全量 CTest 43 个里 42 个通过，用时 1 335 s。`golden.v1.decode` 和 `golden.v1.reproduce` 都通过。
- **ASan + UBSan**（17:20–17:28）：0 警告。30 个测试里 29 个通过，0 个 sanitizer 报告。`solid.archive` 用了 251 s，两个金样本测试都通过。
- **TSan**（17:28–17:31）：0 警告，5/5 通过，0 个报告。
- **唯一的失败**：两个构建里都是 `research.core_identity`，0.9 s 就失败了。CMake 报错：读不到 `research/experiments/20261204-seed-r4-reference-main-001/msvc-reference.json`。
  - 原因：**是我打包时漏了**。源码 zip 只放了 `research/tools`，没放这个参照目录；P8 和 tier-fix 那两次的 zip 都带着它。
  - 这个测试比对的是研究工具（`.sadx`）的哈希，冻结改动不影响它。它在本机 MSVC 和 WSL GCC 上都通过了。
  - 但在 us2 上它确实没有跑到，所以 us2 这一项**不能算通过**。重新打包，只重跑这一个测试，见下面的"us2 第 2 次"。
- **已经可以确认的**：在没有 AVX2 的 Intel CPU 上，GCC 14 Release 构建和 Clang ASan 构建写出的 10 个金样本，与 MSVC 逐字节相同（`golden.v1.reproduce` 通过）。

### hk1（`20261209T165622Z-2f988164`）：退出码 0，**通过**

- 机器：hk1，1 vCPU，glibc 2.39。两个程序都静态链接了 libstdc++ 和 libgcc（ldd 已核对）。
- `solid`（16:56–18:56 UTC，7 200 s）：退出码 0，执行 1 486 893 次，峰值 RSS 354 MB；语料从 20 个种子长到 77 个，合并后 47 个。
- `path`（18:56–19:06，600 s）：退出码 0，执行 1 757 384 次，峰值 RSS 424 MB；语料从 7 个长到 974 个，合并后 782 个。
- 崩溃、超时、内存超限的产物共 0 个。
- 和 P8（us2，冻结前）比：solid 执行次数相近（1 403 758），峰值 RSS 相近（353 MB）。
- 合并后的语料（2026-12-10 之后）：并进了 `fuzz/corpus/`，用户说"一个一个来"。
  - 只加原来没有的：solid 新增 42 个，共 19 453 B；path 新增 779 个，共 181 408 B。文件名是 libFuzzer 给的 SHA-1。
  - 加进去以后，MSVC 的 `fuzz.replay.solid` 和 `fuzz.replay.path` 都通过；WSL Clang 21 ASan+UBSan 的重放也都通过：solid 89 个输入（含坏包样例），path 786 个。

### us2 第 2 次（重跑 `research.core_identity`）

- 脚本 [us2_rerun_task.sh](us2_rerun_task.sh)：同一个提交 `c0ce437`，同样的 GCC 14 Release 和 ASan+UBSan 两个构建，只跑这一个测试。脚本开头先检查参照文件在不在。
- 源码 zip 补上了参照目录：1 717 893 B，SHA256 前缀 `9eb0eeb0564a`。
- 用户同意重跑（"同意重跑"）。上传 2 个文件，用时 10.4 s。任务 `20261210T021502Z-6457c0cc`（独占，上限 3 h，磁盘 4 GiB），02:15 UTC 启动，启动时状态为 running。预计 03:15 UTC 左右结束。
- 实际 02:15–03:08 UTC 结束，**退出码 0**。用户同意取回（"同意取回"）：10 269 B，用时 10.1 s，SHA256 已核对。
- **结果：通过。**
  - GCC 14 Release：0 警告，`research.core_identity` 通过，用时 598 s。
  - ASan + UBSan：0 警告，通过，用时 2 337 s，0 个 sanitizer 报告。

## 结论

- 按预先登记的判定，**us2 和 hk1 两边都通过**。
- 第 1 次加第 2 次，us2 上的全部测试都至少在 GCC 14 Release 和 ASan+UBSan 下各通过了一次，TSan 的 5 项也全部通过。三个构建都是 0 警告，0 个 sanitizer 报告。
- `golden.v1.reproduce` 在没有 AVX2 的 Intel CPU 上，GCC 14 和 Clang 20 ASan 两个构建都通过：写出的金样本与 MSVC（本机）、GCC 15（WSL）逐字节相同。
- 读取端 fuzz 在 hk1 上跑了 2 h 10 min，产物为 0。
- 第 1 次的失败是我打包漏了文件，与被测代码无关。教训：裁剪源码 zip 时，要先查测试会读哪些仓库路径，再决定删哪些目录。

## us2 第 3 次：修改时间改动之后的复跑

- 来由：用户 2026-12-10 定修改时间默认截到 100 ns、`--exact-times` 保留纳秒，提交 `9ccf7fd`。这次改的是写入端，合并冻结分支前要在 us2 上再验一遍。用户说"us2可以复跑"。
- 脚本 [us2_mtime_task.sh](us2_mtime_task.sh)：与第 1 次的步骤相同（GCC 14 Release 全量 CTest，Clang 20 ASan+UBSan 产品测试和金样本，TSan 5 项）。只有一处不同：ASan 这次不跑 `research.core_identity`。它只比较 GEN 记录和帧，时间改动碰不到；Release 的全量里照样有它。
- 源码 zip 从提交 `9ccf7fd` 打（含参照目录和并入的新 fuzz 语料），1 989 136 B，SHA256 前缀 `0e003d814ee2`；脚本 4 704 B。
- 预先登记的判定：三个构建 0 警告；Release 全量、ASan 产品测试、TSan 5 项都通过；0 个 sanitizer 报告；`golden.v1.reproduce` 在两个构建上通过（说明默认截断之后金样本字节仍不变）。
- 运行经过：用户同意（"同意上传并启动"）。上传 2 个文件，共 1 993 840 B，用时 24.7 s。任务 `20261210T052258Z-f6ab372a`（独占，上限 6 h，磁盘 4 GiB）。任务会跨过 06:00 UTC 的自动升级窗口，所以启动前请用户先停了 us2 的 `apt-daily-upgrade.timer`（"已停，启动"）。05:24 UTC 启动，启动时状态为 running，预计 07:30 UTC 前后结束。跑完要提醒用户重开定时器。
- 实际 05:24:52–06:10:55 UTC，**退出码 0**。比预计快：ASan 不再跑 `core_identity`（上次它一项就占 2 337 s）。用户同意取回（"同意取回"）：14 360 B，用时 13.3 s，客户端核对过 SHA256。服务器收到的 `source.zip` 的 SHA256 与本地相同（`0e003d814ee2…`）。机器仍是 Sandy Bridge，没有 AVX2，3 核，约 1.9 GiB 内存。
- **结果：按预先登记的判定，通过。**
  - GCC 14.2 Release：0 警告，全量 CTest 45/45 通过，用时 1 934 s；其中 `research.core_identity` 577 s，`golden.v1.decode`、`golden.v1.reproduce`、`golden.v1.bad`、`golden.v1.bad_reproduce` 都通过。
  - Clang 20.1.2 ASan+UBSan：0 警告，产品测试 31/31 通过，用时 394 s（`solid.archive` 272 s），0 个 sanitizer 报告。金样本四项都通过。
  - Clang 20.1.2 TSan：0 警告，5/5 通过，0 个报告。
  - 结论：默认把修改时间截到 100 ns 之后，金样本和坏包样例在 GCC 14 和 Clang 20 上仍写出与 MSVC 相同的字节；新增的时间测试在 Linux 上（能存纳秒）通过。
  - 这次不含 `list` 命令（提交 `905a2c4`，在本次被测提交之后）；`list` 只在本机 MSVC、WSL GCC 和 WSL ASan 上验证过。
- 用户同意清理（"清理"）：clean 删掉了工作目录，按客户端的规矩留下结果、日志和清单（cleaned: true）。
