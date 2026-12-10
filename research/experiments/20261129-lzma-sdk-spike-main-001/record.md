# LZMA SDK 的 LZMA2 编码器：体积、速度与字节确定性（DEV-054）

2026-11-29，主 Agent（Claude），无委派。状态：spike，执行者报告，**未经独立审计**。只做测量，不改核心代码，也不改配方。

## 问题

DEV-050 的结论是：中间档位（比最小大 2–7%）由 7z 多线程占着，而补上这一档需要的是帧内并行。用户同意先试 7-Zip 作者的 LZMA SDK（"先在印度复测速度矩阵，与此同时，就可以开始LZMA SDK了"）。本次要回答三件事：

1. 搜索参数相同时，SDK 的 LZMA2 编码器和我们用的 liblzma 相比，体积和速度如何？
2. 它的两种并行方式（匹配查找单独开一个线程、按块并行）会不会改变字节？字节是否与线程数无关？
3. 它写出的 LZMA2 流，我们现有的解码器能不能直接解开？

## 来源（用户 2026-11-29 同意下载）

- LZMA SDK 26.06，`lzma2606.7z`，1 784 871 B，SHA256 `1d9da340870b12712e9068be178a4436fbad785486b62aed6e2aa88ea1e3bb65`。
  - 来源：7-Zip 官网 SDK 页面链接到作者的 GitHub 发布页 `ip7z/7zip` 26.06。发布页登记的 digest 与本地计算的一致，上传者是 `ip7z`。
  - 许可：公有领域。
- 处理：解压前先检查了全部 716 个条目，没有绝对路径、`..` 或链接；只解出 `C/` 和 `DOC/`，解出的文件里没有符号链接。
- SDK 源码**没有放进仓库**：spike 阶段放在不进 Git 的目录里。决定采用以后，再按 [third_party 规范](../../../third_party/README.md) 收进来。

## 方法

- **探针**：[probe/lzma_sdk_probe.cpp](probe/lzma_sdk_probe.cpp)。
  - 编译时链接 SDK 的 C 源码（Alloc、CpuArch、LzFind、LzFindMt、LzFindOpt、LzmaEnc、Lzma2Enc、MtCoder、MtDec、7zStream、Threads、Sha256、Sha256Opt），以及与 SeedArc 相同的 vcpkg liblzma 5.8.4 静态库。构建与运行脚本见 [probe/run.sh](probe/run.sh)。
  - 每种模式单独起一个进程，用 `/usr/bin/time -v` 记峰值 RSS。
  - 两侧的输出都用 liblzma 的 raw LZMA2 解码器解回，字典按输出大小设置，与 SeedArc 读帧的方式相同；然后逐字节比对输入。
- **输入**：DEV-050 拷进 WSL 的 dup-local-dev-r1 整树（按 DEV-040 清单逐文件核对过）。
  - 按相对路径的字节序排列，内容相同的文件只保留第一份，模拟去重配方的单帧。共 13 040 个文件，491 439 783 B，SHA256 `1d6acc90…`。文件清单见 [wsl/list-relative.txt](wsl/list-relative.txt)。
  - 这是"一帧"的近似：比较只在本记录内部的各模式之间进行，不和 DEV-050 的归档字节直接对比。
- **模式**：
  - `xz 9e`：liblzma 的 `lzma_lzma_preset(9 | EXTREME)`，字典 256 MiB，等同 SeedArc 的 `lzma2-9e-dict256MiB`。
  - `sdk 9e`：SDK 设成与 liblzma 9e 相同的搜索参数，即 BT4、4 字节哈希、nice/fb 273、depth/mc 512、lc3 lp0 pb2、字典 256 MiB。
  - `sdk mx9`：7-Zip 自己 `-mx9` 的搜索参数，fb 64、mc 48（= 16 + fb/2）。
  - `mf1` / `mf2`：匹配查找在主线程里做，还是单独开一个线程。
  - 块模式：每 256 MiB 重启一次 LZMA2，块线程数 1 / 2 / 3。
- **机器**：WSL2，Ryzen 7 7840H，16 线程，15 GiB；gcc / g++ 15.2，`-O2`。环境见 [wsl/environment.txt](wsl/environment.txt)。
- **轮次**：先完整跑一轮，再把三种不分块的模式换个顺序交替重跑两轮（[probe/recheck.sh](probe/recheck.sh)）。原始数据见 [wsl/raw.jsonl](wsl/raw.jsonl)，时间与内存见 [wsl/time-summary.txt](wsl/time-summary.txt)。

## 结果

所有输出都被 liblzma 的 raw 解码器原样解开，解码耗时 2.2–3.1 s。

| 模式 | 字节 | 相对 xz 9e | 编码 s | CPU | 峰值 |
| --- | ---: | ---: | --- | ---: | ---: |
| xz 9e | 64 146 550 | — | 220.1 / 218.5（首轮 380.5，见下） | 99% | 3.57 GiB |
| sdk 9e mf1 | 63 823 008 | **−0.50%** | 267.1 / 235.4 / 233.9 | 99% | 3.20 GiB |
| sdk 9e mf2 | 63 826 141 | **−0.50%** | 149.9 / 155.4 / 137.5 / 141.5 | 131–140% | 3.20 GiB |
| sdk mx9 mf1 | 64 635 750 | +0.76% | 211.9 | 99% | 3.20 GiB |
| sdk mx9 mf2 | 64 626 670 | +0.75% | 132.8 | 139% | 3.20 GiB |
| sdk 9e mf2，256 MiB 分块 ×1 | 64 668 585 | +0.81% | 218.4 | 134% | 3.20 GiB |
| 同上 ×2 | 64 668 585 | +0.81% | 95.5 | 231% | 5.18 GiB |
| 同上 ×3 | 64 668 585 | +0.81% | 81.9 | 234% | 5.18 GiB |

### 体积

- 搜索参数相同时，SDK 比 liblzma **小 0.50%**（−323 542 B），峰值内存还少 0.37 GiB。原因没有查，可能在于两者参数选择或匹配查找的实现细节不同。
- 7-Zip 自己的 `-mx9` 参数比 9e 大 1.27%，所以 7z 的结果偏大，有一部分来自它默认的搜索参数比 9e 弱。
- 256 MiB 分块比不分块大 1.32%，与 SeedArc 自己的 256 MiB 帧是同一量级（DEV-050："全部"树上 +0.93%，数据不同，不能直接比）。分块只有两块（491 MB），所以 3 个块线程只比 2 个快 14%。

### 速度

- 第一轮里，xz 9e 用了 380.5 s，比 DEV-050 中同一配方在这台机器上的 217 s 慢得多；它是第一个跑的，sdk mf1 的第一次（267 s）也偏慢。交替重测两轮后，xz 9e 为 218–220 s，与 DEV-050 一致，所以第一轮的前两项计时作废，大概是笔记本降频。下文只用重测的数字。
- SDK 单线程比 liblzma **慢约 7%**（234–235 s 对 219–220 s）。
- **匹配查找单独开线程后，比 liblzma 快 1.55–1.60×**（137.5–141.5 s），CPU 约 1.35–1.4 核，体积不变。
- 块模式 ×3：82 s，+0.81%。WSL 上 DEV-050 的参照点是：SeedArc 256 MiB 帧 2–3 个 worker 约 119–124 s、+0.9–1.7%；7z 多线程 62 s、+4.25%。

### 字节确定性

- **块线程数不改变字节**：256 MiB 分块下，×1 / ×2 / ×3 三者逐字节相同（`12509312…`）。
- **匹配查找线程模式会改变字节**：mf1 与 mf2 相差 3 133 B，SHA 不同。小样本冒烟（3 MB）时两者相同，到 491 MB 才出现差别。
- **同一模式可重复**：mf2 在本机跑了 4 次，字节都相同（`a473664c…`）；mf1 跑了 3 次也都相同（`ba8b9d79…`）；xz 9e 3 次相同。
- **用户的决定**（2026-11-29）："线程也写进种子里面"，"作为基线的严格版就应该严格一些，后面可以衍生出各种不严格的版本"。因此，如果采用 SDK，严格版种子要锁定编码器及其版本、mf 模式和分块大小；块线程数不进种子。见 [policy-layers §0](../../ideas/seed-policy-layers-r0.md)。

## 跨机器字节核对（用户 2026-11-29："做跨机器核对"）

us2 和 hk1 上没有 SeedArc 的数据集，上传数据需要用户另行同意，所以用确定性的合成数据：[probe/gen_input.py](probe/gen_input.py) 由 splitmix64 驱动，不依赖 Python 的 `random`，每台机器自己生成，并先核对 SHA。脚本见 [probe/crosscheck.sh](probe/crosscheck.sh)。

**合成数据碰不到真实数据上那处差别**：WSL 上用 96 MiB 输入、16 / 64 MiB 字典，以及 256 MiB 输入、256 MiB 字典，mf1 与 mf2 的字节都相同。所以用合成数据只能核对"同一模式在不同机器上是否相同"，不能复现"mf1 与 mf2 为何不同"的那条代码路径。后者留给印度用真实数据。

| 机器 | 情形 | 结果 |
| --- | --- | --- |
| WSL（Ryzen 7 7840H，16 线程，gcc 15.2） | 参照：96 MiB，16 MiB 字典 `5b64bffe`，64 MiB 字典 `e51f5c19` | — |
| us2（Sandy Bridge，**无 AVX2**，3 vCPU，gcc 14.2，在那边编译） | 16 / 64 MiB 字典 × mf1 / mf2；16 MiB mf2 三份同时跑（3 vCPU 占满） | 7 次**全部与参照相同** |
| hk1（Zen 3，**1 vCPU**，961 MB，用 us2 编出的同一个二进制 `2f9478df…`） | 16 MiB 字典 × mf1 / mf2 | 2 次**全部与参照相同** |

- us2 任务 `20261129T062247Z-e18a9cbf`，hk1 任务 `20261129T064037Z-a74fb1f1`，都是 exit 0，取回后核验通过，现场已清理。证据见 [us2/](us2/) 和 [hk1/](hk1/)。
- hk1 第一次提交的任务 `20261129T063902Z-3e5f9af6` 失败了：us2 打包时文件名是 `probe`，解包时脚本却去找 `lzma_sdk_probe`，是脚本错误，压缩一步都没跑。改正后重跑。
- 所有输出 liblzma 都能原样解开。
- **印度（真实数据，491 MB、256 MiB 字典，含负载）**：任务 `20261129T071030Z-80fc8e59`，脚本见 [lzma_sdk_india_task.py](../../scripts/lzma_sdk_india_task.py)。
  - 运行：独占模式，监控补丁 `d88dc2fc…`，07:10–07:55 UTC，exit 0，日志未截断，取回的 bundle `9cab46ec…` 核验通过，现场已清理。
  - 构建：用固定的 g++-14 工具链编译探针，0 warning，探针 SHA256 `61248208…`。
  - 输入：数据来自服务器上的 DEV-040 副本，逐文件核对；拼出的单帧输入 SHA 与 WSL 相同（`1d6acc90…`）。
  - 证据见 [india/](india/)；随包上传的 SDK 源码压缩包没有放进仓库。

| 运行 | 输出 | 与 WSL |
| --- | --- | --- |
| xz 9e ×2 | `c317d4bc…` | 相同 |
| sdk 9e mf1 ×2 | `ba8b9d79…` | 相同 |
| sdk 9e mf2 ×2 | `a473664c…` | 相同 |
| sdk 9e mf2，4 个忙循环进程把 CPU 占满 | `a473664c…` | 相同 |
| 合成 96 MiB，16 MiB 字典，mf2，三份同时跑 | `5b64bffe…` ×3 | 相同 |

  **10 次运行，0 处不一致**。其中包括真实数据上 mf1 与 mf2 出现分歧的那条代码路径：两种模式在印度各自得出与 WSL 相同的字节。

- **印度正式计时**（4 vCPU，AMD EPYC 7K62，同一份 491 MB 输入，每种跑两轮，交替进行）：

| 模式 | 字节 | 编码 s | 相对 xz 9e | 峰值 |
| --- | ---: | --- | ---: | ---: |
| xz 9e | 64 146 550 | 374.8 / 394.2 | — | 3 658 MiB |
| sdk 9e mf1 | 63 823 008（−0.50%） | 409.7 / 406.8 | 慢 6% | 3 274 MiB |
| sdk 9e mf2 | 63 826 141（−0.50%） | 268.6 / 262.3 | **快 1.43–1.47×** | 3 274 MiB |
| sdk 9e mf2，CPU 占满 | 63 826 141 | 338.1 | 快 1.14× | 3 274 MiB |

  结论与 WSL 一致（WSL 上双线程快 1.55–1.60 倍）。

## mf1 与 mf2 为什么不同（读源码与定位，2026-11-29）

**定位**：探针加了 `LZMA_PROBE_OUT`，可以把 LZMA2 流原样存下来。用 [probe/lzma2_chunks.py](probe/lzma2_chunks.py) 逐块对比真实数据的 mf1 和 mf2 两个流：
- 两边都是 1 317 个 LZMA2 块，块边界相同；
- 前 1 110 块逐字节相同；
- 第一处差别出现在第 1 111 块，解压后偏移 419 500 304（400.07 MiB），后面共有 205 块不同；
- 这个偏移落在 `rustup/.../bin/wasm-component-ld.exe` 文件内约 381 KB 处，是普通的 x86 机器码。

**原因**（读 `LzFind.c` 与 `LzFindMt.c`）：两种匹配查找给编码器的**候选列表规则不同**。

| | 单线程 BT4（`Bt4_MatchFinder_GetMatches`） | 多线程（`MatchFinderMt_GetMatches` + `MixMatches4`） |
| --- | --- | --- |
| 短哈希候选（2/3 字节表）的距离限制 | 字典窗口内都收（`d2 < cyclicBufferSize`） | 树有匹配时，只收比树的第一个匹配更近的 |
| 短哈希候选的长度 | 一直延伸到最长；延伸到上限 273 时直接返回，树只更新不搜索 | 只核对到 2/3/4 字节，不延伸 |
| 树的匹配 | 只报告比短哈希候选更长的 | 全部保留 |

当某个短哈希表项比树的匹配更远，或者被同哈希的其他字节组合覆盖过时，两边的候选列表就不同，最优解析选中的距离也随之不同。小词表的文字几乎碰不到这种情况，所以合成数据（纯文字，以及加了成片重复字节的版本）都没有复现出差别；机器码里偶尔会碰到，总共只差 3 KB。

起初的猜测是"成片重复字节触发了长度 273 的捷径"，但加了长串的合成数据并没有让 mf1 与 mf2 出现差别，所以这个猜测**不成立**；上表的规则差别是读代码得出的，没有缩小到具体的触发字节。

**是否只由数据决定**：多线程版本的线程之间只按固定大小的块交接，消费方总是等生产方填满一块并发出信号才读，没有哪一处判断依赖"对方跑到哪里了"；缓冲区搬移时同时持有两把锁。因此从代码看，输出只由输入决定，与核数、调度和负载无关。这与 us2、hk1 的实测一致。

**ThreadSanitizer**：用 clang `-fsanitize=thread` 编译探针，在 16 MiB 带长串的合成输入上，mf2 和分块 ×3 各跑 3 次。
- 只报出**一处**数据竞争：`LzFindMt.c:176`，`MtSync_StopWriting` 写 `stopWriting` 标志，哈希线程在 `:496` 读它，中间没有同步。
- **对输出的影响**：只决定后台线程停下前会不会多算一块，那一块会被丢弃，下次开始时 `MatchFinderMt_Init` 和 `MtSync_Init` 会重置全部状态；停止函数也会等哈希线程确认停下后才返回。TSan 构建下的输出与普通构建逐字节相同。
- **但这仍是 C 标准意义上的未定义行为**（非原子变量上的数据竞争），按 AGENTS.md §2 不能带进项目。如果采用 SDK，需要把这个标志改成原子变量，作为本地修改按 third_party 规范记录，必要时报告给上游。

## 结论与限制

- SDK 在同样的搜索参数下比 liblzma 小 0.5%；开了匹配查找线程以后，还快约 1.6 倍，内存更少。只看这次的单帧近似，它在体积和速度上都优于现在最小的配方。
- 块模式提供了与块线程数无关的帧内并行，可以补一部分中间档：+0.81% / 82 s，7z 多线程是 +4.25% / 62 s。
- **已验证**：
  - 同一模式在 4 台机器上逐字节相同：WSL / Zen 4，us2 / Sandy Bridge 无 AVX2，hk1 / Zen 3 1 vCPU，印度 / Zen 2。
  - 编译器换了（gcc 15 与 gcc 14）、CPU 被占满、多份同时跑，字节都不变。
  - 印度正式计时：双线程匹配查找快 1.43–1.47 倍，体积 −0.50%。
  - mf1 与 mf2 的差别来自候选列表规则，不来自调度时机。
- **采用之前还要做的**：
  1. 把 `stopWriting` 标志改成原子变量（TSan 报出的那一处），作为本地修改记录。
  2. 用真实配方的完整归档来比较，而不是单帧近似；同时测一测分块模式与 SeedArc 自己的分帧哪个更好。
  3. 引入 SDK 属于 B 级（新依赖）。把它加进配方，或者让严格版种子锁定编码器、mf 模式和分块，属于 C 级（扩大配方允许集），需要另写 ADR，由用户决定。
- 每种模式在重测中跑了 2–4 次，体积数字是确定的，计时数字只看量级。

## 收尾（用户 2026-11-29："开始LZMA SDK的收尾吧"）

### 1. `stopWriting` 改成原子访问

- 补丁脚本是 [sdk-patch/apply_stopwriting_atomic.py](sdk-patch/apply_stopwriting_atomic.py)，生成的 diff 见 [sdk-patch/stopwriting-atomic.diff](sdk-patch/stopwriting-atomic.diff)。
  - 改动只在 `LzFindMt.c` 一个文件里：标志的 2 处写、2 处读改用宏。
  - GCC / Clang 用 `__atomic_load_n` / `__atomic_store_n`（relaxed）。顺序本来就由信号量和 `wasStopped` 事件保证，这里只需要消除竞争。
  - MSVC 用 `_InterlockedOr` / `_InterlockedExchange`。这一支**没有编译过**。
  - 脚本只接受未改过的 26.06：锚点或待改语句的个数不对，就拒绝，不会半途改坏。
  - 打过补丁的 `LzFindMt.c` 的 SHA256 是 `951b82b6…`，原文件是 `3dcf0383…`。
- 验证（WSL，[sdk-patch/atomic_check.sh](sdk-patch/atomic_check.sh)，日志见 [sdk-patch/wsl/atomic-check.log](sdk-patch/wsl/atomic-check.log)）：
  - 编译：clang 的 TSan 构建和 gcc 的 `-O2 -Wall -Wextra` 构建，SDK 源码都是 0 warning。
  - TSan：与补丁前相同的输入（16 MiB 带长串的合成数据），mf2 和分块 ×3 各跑 3 次，**0 条报告**。补丁前每次都报 `LzFindMt.c:176`。
  - 字节：在真实的 491 MB 输入上与补丁前逐字节相同，mf2 `a473664c…`，mf1 `ba8b9d79…`，256 MiB 分块 ×3 `12509312…`。
  - 这一轮的计时不能用，因为同时在编译研究工具。

### 1b. UBSan 查出的未定义行为（第二个本地补丁）

- **怎么发现的**：在 WSL 用 ASan+UBSan 构建，SDK 的 C 源码也加上检查，跑完整 CTest。只有 `research.lzma_sdk` 失败：`LzmaEnc.c:3077` 往没有对齐的地址写 `UInt32`。
- **全部位置**：再用"报错后继续运行"的模式，让探针在合成数据上跑 mf1 / mf2 / 分块 ×3，再加一次 level 1 参数（探针固定用 BT4），汇总所有报告（[ubsan-sites.sh](sdk-patch/ubsan-sites.sh)，结果见 [wsl/ubsan-sites-before.txt](sdk-patch/wsl/ubsan-sites-before.txt)），共 3 个位置：
  - `LzFindMt.c:402`：不对齐的读。来源是 `CpuArch.h` 在 `MY_CPU_LE_UNALIGN`（x86 / arm64）下的 `GetUi16` / `GetUi32`，它们直接做指针强转。
  - `LzmaEnc.c:3077`：不对齐的写，来源同上（`SetUi32`）。
  - `LzFindOpt.c:338`：对负的 `ptrdiff_t` 左移（`(diff + …) << 1`）。同样的写法在 `:512` 还有一处（2026-12-10 更正：这一处在 404–578 行的 `/* */` 注释里，即 `GetMatchesSpecN_3`，不编译；补丁顺手改了它，无影响）。
  - 源码里另有 3 处 `UInt64` 强转，都在 `#if 0` 里，不编译。
- **补丁**：[sdk-patch/apply_ub_fixes.py](sdk-patch/apply_ub_fixes.py)，生成的 diff 见 [sdk-patch/ub-fixes.diff](sdk-patch/ub-fixes.diff)：
  - `CpuArch.h`：`MY_CPU_LE_UNALIGN` 分支下的 `GetUi16/32/64` 和 `SetUi16/32/64` 改为通过 `memcpy` 读写的强制内联函数；
  - `LzFindOpt.c`：两处 `<< 1` 改成 `* 2`，对所有取值合法的操作数结果都相同；
  - SeedArc 的 CMake 在 GCC / Clang 下给 SDK 加 `-fno-strict-aliasing`，这样 SDK 其余地方的类型双关也有明确定义。MSVC 本来就不做基于类型的别名分析。
  - CMake 现在要求两个补丁都打上：用原版 SDK、或只打了补丁 1 的 SDK 去配置，都会报错退出（已实测）。
- **验证**（[sdk-patch/ub-check.sh](sdk-patch/ub-check.sh)，日志见 [sdk-patch/wsl/ub-check.log](sdk-patch/wsl/ub-check.log)）：
  - UBSan：与上面相同的 4 种模式，**0 个位置**。
  - 字节：真实的 491 MB 输入上，mf2 `a473664c…`、mf1 `ba8b9d79…`、分块 ×3 `12509312…`，与补丁前相同。
  - 机器码：同样加 `-fno-strict-aliasing` 编译，补丁 1 与补丁 1+2 的 11 个 SDK 目标文件反汇编逐条相同。所以补丁 2 不会改变 x86 上的速度。
  - 那两轮计时（202 / 212 s 对 193 / 170 s）是机器负载的噪声：同一时段 mf1 用了 393 s，平时是 235 s。
  - `-fno-strict-aliasing` 本身改变了 5 个文件（LzFind、LzFindMt、LzmaEnc、Lzma2Enc、MtDec）的机器码，但不改变字节。它对速度的影响**还没测**：本机噪声太大，要放到印度的下一次任务里测。
  - 打过补丁的文件 SHA256：`CpuArch.h` 为 `acef459c…`，`LzFindOpt.c` 为 `acf32a37…`。
- **两个补丁都打上后的构建与测试**：
  - WSL clang ASan+UBSan（SDK 的 C 源码也加检查）：构建 0 warning，完整 CTest **52/52** 通过。只打补丁 1 时这里有 1 项失败。
  - MSVC 2026 Release：构建 0 warning。补丁 1 的 MSVC 分支（`_InterlockedOr` / `_InterlockedExchange`）和补丁 2 的 `memcpy` 函数都编译过了。只打补丁 1 时完整 CTest 51/51 通过；打上补丁 2 后又重跑了 `research.lzma_sdk`，也通过。
  - WSL gcc Release：`research.lzma_sdk` 与 `research.lzma_sdk_absent` 都通过（补丁 1 时测的）。
- **DEV-057 的说明**：印度任务是在补丁 2 之前启动的，用的是只打了补丁 1 的 SDK，也没有加 `-fno-strict-aliasing`。字节不受影响，因为上面已经证实补丁 2 和这个选项都不改变输出；速度上的差别只可能来自 `-fno-strict-aliasing`。

### 2. 接进研究工具，比较完整归档

- 适配层是 `core/codec/lzma_sdk.{hpp,cpp}`，SDK 的头文件只在 .cpp 里出现。
  - 只有在 CMake 指定了 `SEEDARC_LZMA_SDK_DIR` 时才构建，指向的必须是打过补丁的 SDK 目录，没打补丁 CMake 直接报错。默认构建里没有它。
  - 搜索参数逐项取自 liblzma 的 `lzma_lzma_preset`：模式、匹配查找方式、nice、depth（0 按 liblzma 的自动规则换算）、lc / lp / pb；字典规则与 `compress_solid_codec` 相同。
  - 预设 0 用的是 liblzma 的 HC3，SDK 没有对应的匹配查找方式，直接拒绝。
- 研究工具新增 `--lzma2-encoder liblzma|sdk-mf1|sdk-mf2[-block<N>MiB-x<T>]`：
  - 只替换配方代中 LZMA2 帧的编码器；配方、Seed 和解码都不变，Zstd 配方不受影响。
  - 所用的编码器写在 stderr 上。用 SDK 写出的包，单凭配方不能重现字节。
  - 没有 SDK 的构建遇到这个选项会报错退出，不会悄悄忽略。
- CTest：
  - `research.lzma_sdk`（只在 SDK 构建里有）覆盖：往返；字典确实传到了 SDK（预设 1 不带字典时找不到 4 MiB 外的重复，带 dict128MiB 时能找到）；字节与块线程数、worker 数无关；Zstd 配方不受影响；14 种非法拼写被拒绝且不留下输出；预设 0 被拒绝。
  - `research.lzma_sdk_absent`（普通构建）：确认选项被拒绝。
  - WSL 的 gcc Release 下两项都通过。
- **后来的变化（DEV-058）**：ADR-0012 被接受并实现以后，SDK 收进了 `third_party/lzma-sdk/`。`SEEDARC_LZMA_SDK_DIR`、`--lzma2-encoder` 和 `research.lzma_sdk_absent` 都已删除，改由配方的 `-sdk` 字段选编码器。本节描述的是当时（tree `7632c265`）的状态。
- 完整归档的比较放在印度，记为 DEV-057：[../20261129-lzma-sdk-matrix-main-001/record.md](../20261129-lzma-sdk-matrix-main-001/record.md)。

### 3. ADR

[ADR-0012](../../../docs/decisions/0012-lzma-sdk-encoder.md) 是提议稿，由用户决定。
