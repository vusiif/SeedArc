# perceived-speed-r1（20261210-perceived-speed-main-001）

- 计划：[perceived-speed-r1](../../ideas/perceived-speed-r1.md)（第 7 节用户"都按推荐"）。用户 2026-12-10 冻结合并后说"开始吧"。
- 执行：主 Agent（Claude）。
- 状态：**脚本已写，WSL 冒烟通过；冒烟里查出的 100 ms 已修（用户"先修再测"）；印度任务 `20261210T163050Z-4ed625fc` 已启动，运行中**。

## 文件

| 文件 | 作用 |
| --- | --- |
| `ps_task.py` | 印度任务：用固定工具链构建 Release（0 警告、短 CTest），解开 dev 数据的 cargo、rustup 两个池，生成 many-1000 / 10000 / 100000，再调用 `run.py` |
| `run.py` | 测量：每棵大树打 SeedArc 五档、最小档加 `--max-extract 32 MiB`、7-Zip `-mx=1/5/9`；many 树只打常规档和 `-mx=5`。然后按"重复 → 树 → 包 → 工具"做 5 次：列清单、逐个样本预览、读 / 测试 / 全量解压。第 1 次重复逐文件比对全量解压的结果 |
| `analyze.py` | 判定与汇总，规则写在文件头，运行前定下 |
| `task.sh` | 任务入口 |

计划里没写死、在脚本里定下的细节（都在运行前）：
- "小文件"指 1 B 到 64 KiB、只在一个帧里、不是别名的文件；样本取含小文件的第一、中间、最后一帧，每帧按索引顺序取头、中、尾。
- 7-Zip 的包预览与它配对档位相同的样本（1↔最快，5↔常规，9↔最小）；含 `*`、`?` 的路径不抽样。
- 原始结果里样本路径换成路径的 SHA256 前 16 位；带真实路径的样本表 `samples-local.json` 只留在本机，不提交（数据来自用户本机）。
- H1 要求每个有三个样本的帧都满足；H2 要求每棵大树的最小档每个样本都满足。

## 冒烟（WSL，2026-12-10，不是测量）

- 用 `~/SeedArc-tune` 的 GCC Release（`f8c2236`，有 `list`）和 WSL 的 `7z` 26.00，在一棵合成小树（300 个文本、一个 40 MiB 随机文件、一个空文件、带空格的文件名、一个空目录）和 many-1000 上跑 2 次重复，用时 41 s。
- 230 行原始结果，0 个失败；9 次全量解压逐文件相同；抽样、7-Zip 的 `e`、分析脚本都按预期工作。结果放在 `research/local/perceived-speed-smoke/`，不提交。

### 冒烟中发现：Linux 上每条命令多出约 100 ms

- 现象：冒烟里 SeedArc 的 `verify`、`extract`、单文件预览，时间都正好落在 0.10 s 或 0.20 s 上；只读索引的 `list` 和 `describe` 是 0.002 s。一个只装 6 字节文件的包，`verify` 也是 0.10 s。
- 原因（读代码）：`cli/main.cpp` 的 `CancelOnSignal`。在 Linux 上，它开一个线程，用 `sigtimedwait` 每次等 100 ms 的信号。析构时 `jthread` 请求停止并等它退出，但线程要等这一轮 100 ms 超时才看得到停止请求。所以每条装了它的命令，退出前都要多等最多 100 ms。Windows 走控制台事件，没有这个问题。
- 影响：在 Linux 上，预览一个小文件的真实耗时会被这 100 ms 盖住。这正是本轮要量的东西。

### 修复（2026-12-11，用户"先修再测"）

- 用户选了先修再测，所以本轮不再是计划里的"只量不改"：印度上量的是修复之后的提交。
- 改法（`cli/main.cpp`）：多阻塞一个 `SIGUSR2`，只用来叫醒等信号的线程。析构时先请求停止，再用 `pthread_kill` 给它发 `SIGUSR2`。信号被阻塞时会一直挂着，所以就算线程还没进 `sigtimedwait`，这次叫醒也不会丢。`sigtimedwait` 的超时改成 1 s，只作兜底。
- 副作用：外部发给 `seedarc` 进程的 `SIGUSR2` 不再终止它，而是被忽略。
- 验证：
  - WSL（`~/SeedArc-tune` 切到 `origin/main` 加这一处改动）：GCC Release 与 Clang ASan+UBSan 都是 0 警告，`solid.archive`、`cli.*`、`golden.*` 各 22/22 通过。
  - 同一个 6 字节的包：`verify` 0.10 s → 0.00 s，`extract` 也是 0.00 s（`/usr/bin/time`，精度 0.01 s）。
  - Ctrl+C 仍然有效：打包中途发 `SIGINT`，退出码 4，没有输出，也没有留下临时文件；`SIGTERM` 同样退出码 4。
  - MSVC Release：0 警告，solid / cli / golden 21/21（Windows 不走这段代码）。
  - CLion 诊断没做：CLion 的连接这会儿不可用；改动只在 `#ifndef _WIN32` 分支里，MSVC 的 IDE 检查也看不到它。

## 运行经过

- 2026-12-10 16:30 UTC，用户"同意上传并启动"。上传 5 个文件共 4 896 339 B，10.6 s：源码 zip（`b3c22b2` 中构建所需的部分，1 991 915 B，SHA256 前缀 `ac9e69c5d1de`）、`7zz` 26.06（前缀 `f94066e93f9a`）、`ps_task.py`、`run.py`、`task.sh`。
- 任务 `20261210T163050Z-4ed625fc`：独占，上限 6 h，磁盘 6 GiB。预计 2.5–3 h，不跨 06:00 UTC 的自动升级窗口。
