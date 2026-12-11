# Windows 上解压的刷盘代价（windows-flush，DES-002 方案 B）

- 日期：2026-12-11；用户："我们先测一下Windows吧，之后我再想想还有没有更好的解决方法"。
- 问题：在 Linux 上，逐个文件 fsync 让解压慢了约 11 倍（[perceived-speed 记录](../20261210-perceived-speed-main-001/record.md)）。Windows 上的情况如何？设计稿 [extract-durability](../../ideas/extract-durability.md) 里的候选做法 B1（并行刷盘）、B2（写完再刷一遍）能省多少？
- 本地短测试，没有上传任何东西。

## 环境

- 本机：AMD Ryzen 7 7840H，16 个逻辑核，31 GB 内存，Windows 10 Pro 19045。C 盘为 NTFS，在 NVMe SSD 上（WD_BLACK SN7100）。
- 卡巴斯基和 Windows Defender 都在运行，没有改动它们，测到的是含实时扫描的真实开销。
- SeedArc：`build/msvc-sdk` 的 Release `seedarc.exe`，代码为 `914bc33`。
- 7-Zip：本机的 `7za` 26.03（x64）。
- 脚本：[flush_bench.py](flush_bench.py)，Python 3.15.2。

## 数据

- cargo 池，取自本机那份 dev040（SHA256 与印度一致）：14 888 个文件，268 434 309 B，与印度、WSL 上测的是同一棵树。
- SeedArc：`--tier medium`，20 951 870 B，与 Linux 上打出的大小一致。
- 7-Zip：`-t7z -mx5`，21 869 418 B。

## 方法

脚本把整棵树读进内存，然后按下面几种写法写出。每种写法都是先写临时文件、再改名，与解压时的做法相同。每一轮轮换起始顺序；每次写出前删掉旧的输出，删除的时间不计入。

| 写法 | 做法 |
| --- | --- |
| `seedarc` | 真实的 `seedarc extract`（当前做法：每个文件 `FlushFileBuffers`，再读回核对） |
| `7z` | 真实的 `7za x`（不刷盘） |
| `each` | 模拟当前做法：写临时文件、刷盘、关闭、改名，单线程 |
| `none` | 同上，但不刷盘 |
| `parallel4`、`parallel8` | B1：同 `each`，用 4 或 8 个线程同时写 |
| `deferred`、`deferred8` | B2：先按 `none` 全部写完，再重新打开每个文件刷盘；单线程或 8 线程 |

Python 里的 `os.fsync` 在 Windows 上就是 `FlushFileBuffers`。模拟脚本不解压，也不算 CRC。

共两组，每组 3 轮：第 1 组跑后 7 种写法（`7z` 除外）；第 2 组在用户指出本机有 7-Zip 之后补测，跑 `seedarc`、`7z`、`each`、`none`、`parallel8`。原始数据：[results/raw-schemes.jsonl](results/raw-schemes.jsonl)、[results/raw-7z.jsonl](results/raw-7z.jsonl)，所有运行都成功。

## 结果（墙钟中位数，单位 s）

| 写法 | 第 1 组 | 第 2 组 |
| --- | ---: | ---: |
| `seedarc` | 18.59 | 20.61 |
| `7z` | — | 10.79 |
| `each` | 14.65 | 15.87 |
| `none` | 9.01 | 10.38 |
| `parallel4` | 6.32 | — |
| `parallel8` | 5.49 | 5.76 |
| `deferred` | 12.68 | — |
| `deferred8` | 9.93 | — |

## 分析

1. **Windows 上与 7-Zip 的差距约 1.9 倍**（20.6 s 对 10.8 s），比印度的约 8.7 倍小得多。
2. **刷盘的代价约 5–6 s**（`each` 减 `none`），约占 SeedArc 解压时间的三成；Linux 上则占九成。
3. **不刷盘时，单线程逐个写文件本身就要约 9–10 s**，与 7-Zip 的 10.8 s 几乎相同。在这台机器上，每个文件的固定开销（创建、关闭、改名，以及杀毒软件的扫描）才是大头，约 0.6 ms 一个文件。这是推测，没有单独拆分。
4. **并行写出是最大的杠杆**：8 个线程、每个文件照样刷盘（`parallel8`），只要 5.5–5.8 s，比单线程不刷盘还快，也比 7-Zip 快将近一倍。它不放松任何保证，只是同时处理多个文件。
5. 写完再刷一遍（`deferred`）只省约 2 s，用 8 线程也只到 9.9 s，不如边写边并行刷。
6. 模拟与真实程序的差：`seedarc` 比 `each` 多约 4–5 s，来自解压、CRC、读回核对，以及程序自身的开销。
7. 两组之间整体慢了约 5–10%，可能与机器状态（温度、后台任务）有关。组内是轮换比较的，结论不受影响。

## 结论与限制

- Windows 上，B2（写完再刷一遍）收益小，不推荐。B1（并行）收益大，而且推广开来，就是"把写出文件这一步并行化"。这不只是刷盘的问题，Linux 上可能也有用：ext4 会把同时到达的多个 fsync 合并成一次日志提交。是否如此，还没有测。
- SeedArc 的解压现在是单线程的（`core/solid/extract.cpp`、`decode.cpp` 里没有线程）。把写出改成并行，需要重新安排写文件的顺序和错误处理，属于较大的改动，需要另写设计。这里只记录测量结果，**没有作决定**：用户要先想一想有没有更好的办法。
- 限制：
  - 只测了一台机器、一块 NVMe 盘、一棵树，各 3 轮；
  - 杀毒软件的影响没有单独测量；
  - 模拟脚本是 Python，每个文件的固定开销比 C++ 略大；
  - 并行写的线程数只试了 4 和 8。

## 追加：Linux 上的并行写出（2026-12-11，本机 WSL）

- 用户同意先测再写候选 D 的设计稿。方案 A 已经实现（ADR-0004 §11），所以这里比较的是"写完统一 `syncfs` 一次"前提下的单线程与多线程。
- 环境：WSL2（ext4，虚拟磁盘），16 个逻辑核，Python 3.14.4。程序是 `914bc33` 加上方案 A 改动的 GCC Release CLI。数据与上文相同，3 轮。原始数据：[results/raw-linux.jsonl](results/raw-linux.jsonl)，所有运行都成功。
- 新增写法：`none-syncfs`（单线程不逐个刷盘，最后 `syncfs` 一次）、`p4/p8/p16-syncfs`（多线程写，最后 `syncfs` 一次）。

| 写法 | 中位数（s） |
| --- | ---: |
| `seedarc`（真实程序，方案 A） | 3.34 |
| `none` | 1.26 |
| `none-syncfs` | 1.61 |
| `p4-syncfs` | 2.23 |
| `p8-syncfs` | 2.36 |
| `p16-syncfs` | 2.31 |
| `each`（单线程逐个刷盘） | 17.57 |
| `parallel8`（8 线程逐个刷盘） | 4.42 |

- **结论**：
  - Linux 上有了方案 A 之后，多线程写文件比单线程慢约 40%。推测原因是同一目录的锁争用，以及 Python 本身的开销；这一点没有单独拆分。
  - 只有在逐个刷盘时，并发才明显有用（17.6 s 对 4.4 s），这与 Windows 一致。
  - 真实程序 3.34 s 比模拟的 1.61 s 多出约 1.7 s，多出的部分是解码、CRC、提交时的读回，以及发布前对每个文件的第二遍核对，都是 CPU 活。Linux 上要再快，应该从这些 CPU 活入手，而不是并行地写文件。
- **限制**：Python 模拟，线程在 Python 里有额外开销，C++ 实现的结果可能不同；只测了一台机器，各 3 轮。
