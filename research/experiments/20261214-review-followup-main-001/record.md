# 审查遗留项（2026-12-14）：TSan、R15 内存、R25 加固、fuzz 实跑（review-followup）

- 日期：2026-12-14；主 Agent（Claude）。用户："可以并行的就并行吧。可以开始"；上传经用户 "Approve both uploads" 批准。
- 来源：[审查整改计划](../../../docs/review-2026-12-14-plan.md) 中延后的 R15 复测、R25 加固选项、R29 / R30、TSan 与 libFuzzer 实跑。
- 代码：基线 `c49fc69`（审查前），当前 `efdf2fb`（四批整改都已合入 main）。源码包按 HANDOFF §6.4 的路径用 `git archive` 打成。
- 状态：本机 TSan、本机 WSL 套件与 fuzz、印度三个任务、us2、hk1 都已完成并通过；R29 / R30、收尾与 GUI-002 均已推送（`3a6af08`）。

## 本机：TSan（WSL，Clang，`clang-linux-tsan` preset，新增）

- 预设：Debug，`-fsanitize=thread -O1 -fno-omit-frame-pointer`；`TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:history_size=4`。
- 代码：`efdf2fb` 加上新 preset（临时快照，未提交）。用 `nm` 确认测试程序和 CLI 都带 TSan 插桩（`__tsan_init`、`__tsan_func_entry`）。
- 结果：编译 0 警告；全量 CTest 36/36 通过，跑了两遍（232 s 和 202 s，用 `-j 4`）；第二遍 ctest 退出码 0。两遍都没有 TSan 报告。
- 局限：
  - vcpkg 的 zstd 和 liblzma 没有插桩。
  - TSan 只能发现测试运行时实际出现的线程交错。
  - 第一遍的退出码和 WSL `/tmp` 里的日志都不可靠：命令行里的 `$` 变量在传给 WSL 时丢失，`/tmp` 也被清空了。所以以第二遍为准，第二遍用脚本运行，日志写在 `~/tsan-logs`。

## 印度：`20261214T130105Z-d2018048`（[task.sh](task.sh)、[review_task.py](review_task.py)）

- 独占运行，时限 6 h，磁盘预算 6 GiB。上传 6 264 976 B，耗时 51.3 s（含 SSH 建立）。
- 方法见脚本开头的说明：
  - 固定工具链 GCC 14，编出 old / new / hard 三个版本。hard = new 加上 `_FORTIFY_SOURCE=3`、`-fstack-protector-strong`、`-fstack-clash-protection`、`-fcf-protection=full`、PIE、`-z relro -z now`。
  - 用 readelf 记录每个程序的加固属性，以及编译器默认开启的宏。
  - R15：old / new × medium / smallest × 三种模式（j4、j4 加 256 MiB 预算、j1），对 extract、verify、splice 各跑 3 次，记录墙钟、CPU 时间和峰值 RSS。
  - R25：new 与 hard 按 ABBA 顺序交替跑四轮，并核对两者产物逐字节相同。
- 数据：dup-local-dev-r1 的 cargo（A）和 rustup（B）两个池，逐文件核对 SHA。A 共 14 888 个文件、268 434 309 B；B 257 342 222 B。
- 结果：**通过**。
  - 退出码 0，用时 1 497 s，165 项检查全部通过，148 条命令全部成功。
  - 三个版本都是 0 警告；hard 的短 CTest 24/24 通过。
  - old 和 new 在 medium、smallest 两档打出的 A、B 共四个包，逐字节相同。
  - 原始数据：`results/raw.jsonl`。取回包 24 333 B，SHA256 `20015fc7…`，放在 `research/local/review-followup/india/fetch/`，不进 Git。

### R15：解码内存预算（每格取 3 次的中位数；RSS 为峰值）

| 档 / 操作 | old j4 | old j4 + 256 MiB 预算 | new j4 | new j4 + 256 MiB 预算 | new j1 |
| --- | --- | --- | --- | --- | --- |
| medium extract | 1.76 s / 291 MB | 1.72 s / 269 MB | 1.64 s / 281 MB | 2.17 s / **121 MB** | 4.00 s / 78 MB |
| medium splice | 1.61 s / 383 MB | 1.61 s / 387 MB | 1.56 s / 379 MB | 4.36 s / **85 MB** | 4.25 s / 85 MB |
| medium verify | 0.55 s / 237 MB | 0.56 s / 237 MB | 0.52 s / 237 MB | 1.26 s / **75 MB** | 1.27 s / 75 MB |
| smallest extract | 2.73 s / 474 MB | 2.62 s / 473 MB | 2.64 s / 474 MB | 2.56 s / 474 MB | 4.04 s / 474 MB |
| smallest splice | 5.01 s / 518 MB | 4.88 s / 518 MB | 4.99 s / 517 MB | 5.04 s / 517 MB | 4.90 s / 517 MB |
| smallest verify | 1.45 s / 471 MB | 1.50 s / 471 MB | 1.44 s / 471 MB | 1.56 s / 470 MB | 1.40 s / 470 MB |

- **R15 证实已修好**：
  - medium 档加 256 MiB 预算时，旧代码几乎等于没设预算（解压 269 MB，拼包 387 MB，后者超过预算）。
  - 新代码守住了预算：解压 121 MB，拼包 85 MB，verify 75 MB。代价是变慢，拼包从 1.6 s 变成 4.4 s，相当于退成单线程。
  - 不设预算时，新旧代码的内存和时间相同。
- smallest 档：一个解码器本身就要约 470 MB，超过 256 MiB 的预算，所以新旧代码都只开 1 个。这符合"预算低于一个解码器所需时，仍开 1 个"的规则。
- splice-servers 那次"设预算后内存反而多约 40 MB"（437 对 397 MB，各只测一次），这次没有复现：旧代码设预算 387 MB，不设 383 MB，各次最大值分别是 396 和 408 MB。所以看作单次测量的波动；那次真正的问题是预算没被遵守，也就是 R15。

### R25：Linux 加固选项

- **hard 与 new 编出的程序逐字节相同**（SHA256 `3fb0e679…`）。
  - 原因：固定工具链是 Ubuntu 的 GCC 14.2.0（`--enable-default-pie --enable-cet`）。它在 `-O2` 下默认定义了 `_FORTIFY_SOURCE=3`、`__SSP_STRONG__`、`__CET__=3` 和 PIE。
  - readelf 显示 old、new 都已经是 PIE，并带 GNU_RELRO 和 BIND_NOW，引用了 `__stack_chk_fail` 以及 `__memcpy_chk` 等加固函数。
- 计时（ABBA 四轮，单位秒，最小 / 中位 / 最大）：

  | 操作 | new | hard |
  | --- | --- | --- |
  | compress fastest | 1.00 / 1.02 / 1.06 | 1.05 / 1.05 / 1.10 |
  | compress medium | 37.93 / 39.06 / 39.15 | 38.50 / 38.52 / 40.18 |
  | extract medium | 1.70 / 1.73 / 1.84 | 1.66 / 1.68 / 1.79 |
  | verify smallest | 1.42 / 1.44 / 1.54 | 1.35 / 1.43 / 1.46 |

  两组跑的是同一个程序，所以差别全是噪声，最多约 3%。这可以作为 in1 上单次比较的噪声参考。
- **结论**：在 in1 的固定工具链上，显式写出这些选项不改变程序，也不改变计时基线。其他工具链未必默认开启，例如 WSL 的 Clang，或别的发行版的 GCC。要不要把它们写进 CMake 作为保底，是一个不影响 in1 基线的选择。**用户 2026-12-14 决定维持现状（"Leave it as is"）**：不在 CMake 里显式写这些选项，R25 的 Linux 部分就此结束。MSVC 的 `/guard:cf` 不在本次范围，还没有测。

## 印度（第二个任务）：拼包代数上限复查 `20261214T134759Z-b46f0f39`（[limit_task.sh](limit_task.sh)、[limit_task.py](limit_task.py)）

- 起因：splice-servers 时，印度上 1024 个单文件包拼接失败，原因是文件描述符用尽。`fab3b07` 修好了，但修正没有在服务器上重跑过。
- 源码：`338cb97`（main，含四批整改和 R29、R30），3 236 517 B，SHA256 `9fe218f8…`。上传 50.9 s。独占运行，时限 3 h，磁盘预算 2 GiB。
- 结果：**通过**。
  - 退出码 0，用时 85 s。用时短是因为输入都是一行的小文件。构建日志共 152 步，0 警告；短 CTest 24/24 通过。
  - 默认的描述符上限是 1024（软限），和那次失败时相同。
  - 1024 代拼接三次（j1、j4、把描述符上限压到 64 的 j4）全部成功，得到的包逐字节相同（115 340 B）。
  - verify 通过，描述符上限 64 时也通过。
  - 拆出 512 个奇数代，再从中拆出第 0 代，结果与原来的第 1 个包逐字节相同。
  - 1025 代时，带不带 `--check` 都以退出码 5 拒绝，也都没有写出文件。
  - 10 项检查全部通过。取回包 14 989 B，远端的 work 目录已清理。
- 结论：拼包不再按输入个数占用描述符。上回的缺陷在服务器上也确认修复了。

## 本机：MSVC `/guard:cf`（R25 的 Windows 部分，[guardcf_bench.py](guardcf_bench.py)）

- 程序：同一份源码（main `338cb97`），MSVC Release，`seedarc.exe` 编两份。
  - base：现有的 `build/msvc-vs2026-release`。
  - guard：`build/msvc-guardcf`，编译和链接都加 `/guard:cf`。vcpkg 的 zstd、liblzma 没有用它重编。
- dumpbin 核对：
  - 两份都已带 High Entropy VA、Dynamic base（ASLR）和 NX compatible（DEP）。
  - 只有 guard 带 CFG：函数表 313 项，Guard Flags `0x17500`；base 是 0 项，`0x100`。
  - 文件大小：1 605 120 B 对 1 610 752 B。
- 数据：本机 dev040 的 cargo 池。用 Python 3.15 自带的 `compression.zstd` 解出，14 888 个文件逐个与清单对上，268 434 309 B，与印度那边相同。
- 方法：ABBA 四轮，都用 `--jobs 4`。测四项：compress fastest、compress medium、extract medium、verify smallest（smallest 包由 base 先打一次，用时 60 s）。
- 结果：两份打出的包逐字节相同，判定通过。墙钟时间如下（秒，最小 / 中位 / 最大，各 4 次）：

  | 操作 | base | guard | 中位差 |
  | --- | --- | --- | --- |
  | compress fastest | 1.53 / 1.58 / 1.60 | 1.59 / 1.61 / 1.62 | +2% |
  | compress medium | 16.46 / 17.46 / 17.56 | 17.51 / 17.69 / 17.72 | +1.3% |
  | extract medium | 4.96 / 5.12 / 5.25 | 4.99 / 5.09 / 6.00 | 0 |
  | verify smallest | 0.82 / 0.83 / 0.84 | 0.82 / 0.82 / 0.85 | 0 |

- 结论：在这台机器上，`/guard:cf` 让打包慢约 1–2%，解压和 verify 看不出差别。这是本机桌面上的参考值，不算正式计时：只有一台机器，每项 4 次。
- 是否默认开启，要留到正式发布 Windows 版时再定。在那之前，README 写明如何自行开启。

## 本机 WSL：合并后的整套测试与 libFuzzer 长跑

- 代码：临时快照 `eb907df`，内容为 main `338cb97` 加上未提交的 TSan 预设。已经通过 git 同步到 WSL 的 `~/SeedArc-splice`，用完后已删除临时 ref。
- 整套测试：
  - GCC 15.2 Release：0 警告，38/38 通过。
  - TSan：0 警告，38/38 通过，无报告。
  - ASan+UBSan：0 警告，37/38 通过。失败的是 `fuzz.replay.solid`，原因是超过了 CTest 的硬时限 30 s。
    - 不带时限单独重跑：22.7 s 通过，119 个输入全部回放，没有报告。
    - 变慢的原因是第三批改动后，每个输入都要用 1 线程和 2 线程各解一次做比对，三套测试同时跑时就超过了 30 s。
    - 处理：在 `fuzz/CMakeLists.txt` 把 replay 时限改为 120 s，并加注释说明这是防挂死的上限，不是速度检查。
- libFuzzer：Clang，preset `clang-linux-fuzz`，构建 0 警告。x86、recipe、frame 三路并行，每路 9 000 s（2.5 h）。
  - 单条输入时限 30 s，RSS 上限 2048 MB，malloc 上限 1536 MB，`-seed=20261214`。
  - 用软超时包装：软限 3 h，硬限 4.5 h。三路都按时自然结束，没有碰到任何一个时限。

  | 目标 | 种子 | 执行次数 | 峰值 RSS | 结束时语料 | 最小化后 |
  | --- | --- | --- | --- | --- | --- |
  | x86 | 42 | 1 260 700 176 | 431 MB | 140 | 23 |
  | recipe | 53 | 506 293 665 | 486 MB | 182 | 134 |
  | frame | 33 | 448 539 346 | 376 MB | 68 | 29 |

  - 三路退出码都是 0，没有崩溃、超时、OOM 文件，也没有 ASan / UBSan 报告。
  - 最小化后的语料留在 WSL 的 `~/fuzz-review-followup/min-*`，没有并入仓库。

## us2：`20261214T130348Z-71d5f1e1`（[us2_task.sh](us2_task.sh)）

- 独占运行，时限 12 h，磁盘预算 4 GiB。上传 5 655 283 B，耗时 95.1 s。
- 先准备的 `20261214T130210Z-4b7798f5` 磁盘预算只有默认的 2 GiB（上次同一脚本用的是 4 GiB），没有启动。
- 内容：
  - Clang 20 Release，全量 CTest。
  - libFuzzer + ASan + UBSan，solid（输入上限 128 KiB）和 frame（输入上限 16 KiB）两路并行，各跑 28 800 s，`-seed=20261215`。
- 种子：solid 215 个（仓库语料、`tests/golden/v1-bad`、上回 us2 合并后的语料、splice-small 样本）；frame 26 个（仓库语料）。
- 结果：**通过**，见下面的"us2 结果"一节。

## 印度（第三个任务）：整改前后的正式计时 `20261214T170038Z-b204158d`（[timing_task.sh](timing_task.sh)、[timing_task.py](timing_task.py)）

- 用户 2026-12-15 又暂停了本机长测试（"本地就先不跑长测试了，看看服务器上可以跑什么，本地可以构建"），并选择"Both, timing first"。
- old 用 `c49fc69`（3 112 446 B），new 用 `338cb97`（3 236 517 B）。独占运行，时限 6 h，磁盘预算 6 GiB。上传 6 360 749 B，用时 8.9 s。
- 方法见脚本开头。五档 × cargo / rustup 两个数据池，每次跑 compress、extract、verify，都用 `--jobs 4`。新旧交替跑 3 轮（old-new、new-old、old-new）。
- 通过条件：每条命令成功；解压结果与数据池相同；同档同池的新旧两包逐字节相同。时间和内存只记录，不设门槛。
- 末尾只读地查一下机器上有哪些 clang。
- 结果：**通过**。
  - 17:00–18:04 UTC，用时 3 812 s，退出码 0。
  - 两版都是 0 警告。230 项检查全部通过，包括：
    - 每档每池新旧两包逐字节相同；
    - 每轮自身的字节都相同；
    - 每次解压都与数据池一致。
  - 印度上没有任何 clang，所以印度跑不了 libFuzzer。
  - 取回 19 507 B，用时 16.9 s；远端 work 已清理。
- 墙钟时间：每格是一轮里 cargo 与 rustup 两池之和，取 3 轮的平均（秒）。内存是 6 次里的最大峰值（MB）：

  | 档 | 操作 | old | new | 差 | 峰值 old / new |
  | --- | --- | --- | --- | --- | --- |
  | smallest | compress | 240.73 | 238.88 | −0.8% | 2575 / 2574 |
  | smallest | extract | 5.99 | 6.00 | +0.3% | 506 / 507 |
  | smallest | verify | 4.22 | 4.22 | −0.1% | 506 / 506 |
  | smaller | compress | 238.04 | 236.93 | −0.5% | 1629 / 1631 |
  | smaller | extract | 6.12 | 6.02 | −1.6% | 507 / 507 |
  | smaller | verify | 4.45 | 4.22 | −5.2% | 506 / 507 |
  | medium | compress | 72.46 | 72.70 | +0.3% | 1434 / 1458 |
  | medium | extract | 3.16 | 3.05 | −3.4% | 277 / 273 |
  | medium | verify | 1.47 | 1.41 | −3.5% | 255 / 256 |
  | faster | compress | 26.90 | 26.35 | −2.1% | 549 / 549 |
  | faster | extract | 2.16 | 2.05 | −5.2% | 221 / 228 |
  | faster | verify | 0.59 | 0.54 | −9.3% | 158 / 156 |
  | fastest | compress | 1.91 | 1.88 | −1.3% | 286 / 286 |
  | fastest | extract | 2.07 | 2.03 | −1.8% | 231 / 232 |
  | fastest | verify | 0.55 | 0.52 | −5.9% | 162 / 163 |

- 包大小（字节，新旧相同）：

  | 档 | cargo | rustup |
  | --- | --- | --- |
  | smallest | 18 481 258 | 43 651 815 |
  | smaller | 18 491 384 | 44 218 555 |
  | medium | 20 951 870 | 50 446 883 |
  | faster | 24 303 745 | 62 684 955 |
  | fastest | 30 517 039 | 72 839 483 |

- 结论：四批整改没有改变产物，速度和内存都没有回归。
  - 打包相差在 ±2% 以内。
  - 解压和 verify 新版持平或略快。快得最多的是 verify faster（−9.3%），但它本身只有 0.5 s 左右，差值很小，只算方向，不当成收益宣称。
  - 这只是一台机器跑 3 轮的结果。

## hk1：x86 与 recipe 的 fuzz `20261214T170053Z-3a778c54`（[hk1_task.sh](hk1_task.sh)）

- 用户 2026-12-15 说"hk也可以用"。原先"hk1 要用户点名才用"的规矩出自 `in-long-task`、`remote-servers` 两个 skill，不是用户定的。
- 程序在 WSL 从 `338cb97` 的干净 git archive 编出：
  - Clang 21.1.8，libFuzzer + ASan + UBSan，RelWithDebInfo，`-static-libstdc++ -static-libgcc`，编完去掉调试信息。
  - 0 警告；所需 glibc 最高 2.38（hk1 是 2.39）。
- 种子：仓库语料，加上本机 2.5 h 那次运行最小化后的语料。x86 共 65 个，recipe 共 187 个。
- 包 `hk1-pkg.tgz` 3 246 252 B，SHA256 `ed42231c144fe7dfd99846288fe03cd92f6da96bd4565df50076cc3730120774`。prepare 上传 3 248 766 B，用时 2.1 s。
- 先 x86 18 000 s，再 recipe 18 000 s，各自之后合并语料。硬限制：单条输入 30 s，RSS 800 MB，单次分配 600 MB，`-seed=20261215`。独占运行，时限 11 h。
- 本机冒烟：同一脚本每项 5 s，退出码 0，没有产出崩溃样本；recipe 峰值 444 MB。
- 结果：**通过**。17:00–03:01 UTC，退出码 0，没有崩溃样本，没有 sanitizer 报告。hk1 上 glibc 2.39、1 核。

  | 目标 | 种子 | 执行次数 | 峰值 RSS | 结束时语料 | 最小化后 |
  | --- | --- | --- | --- | --- | --- |
  | x86 | 65 | 974 934 548 | 418 MB | 66 | 23 |
  | recipe | 187 | 273 028 455 | 444 MB | 217 | 131 |

  x86 跑完 5 h 只多了 1 个语料，最小化后仍是 23 个，说明已经接近饱和。取回 20 044 B，用时 12.6 s；远端 work 已清理。最小化后的语料在本机 `research/local/review-followup/hk1/fetch/x/results/`，没有并入仓库。

## us2 结果（2026-12-15 取回）

- 任务 `20261214T130348Z-71d5f1e1`：**通过**，退出码 0。
- 机器：Clang 20.1.2；Sandy Bridge，3 核，无 AVX2。
- Release：0 警告，全量 CTest 49/49 通过（1 953 s）。
- fuzz 构建 0 警告。两路各 28 800 s，没有崩溃样本：

  | 目标 | 种子 | 执行次数 | 峰值 RSS | 结束时语料 | 最小化后 |
  | --- | --- | --- | --- | --- | --- |
  | solid | 215 | 2 978 397 | 540 MB | 270 | 142 |
  | frame | 26 | 794 598 046 | 388 MB | 38 | 33 |

  solid 每次都要做完整解码，所以速度只有约 100 次/s，与以往 us2 上的 solid 长跑同一量级。
- 取回 1 815 030 B，用时 16.1 s；远端 work 已清理。最小化后的语料在本机 `research/local/review-followup/us2/fetch/x/results/`，没有并入仓库。

## 分支上的代码任务（不属于服务器运行）

- R29 `refs/heads/claude/review-r29-fuzzers-57d1dc`（`6388ebf`）：新增 x86 和 recipe 两个 fuzzer，frame 加了多块种子。MSVC 37/37；本机每个目标实跑 5 分钟，没有产物。未合并，所以这次 us2 没有跑这两个新目标。
- R30 `refs/heads/claude/review-r30-asserts-a1e100`（`12c2ab2`）：约 100 处失败断言改为检查确切的错误码，另加 x86 拼包用例。MSVC 35/35，WSL GCC 36/36。未合并。
