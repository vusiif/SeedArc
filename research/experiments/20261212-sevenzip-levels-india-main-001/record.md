# 7-Zip 五档对照，印度轮（sevenzip-levels-r1）

- 日期：2026-12-12（服务器时间 2026-12-11 17:09 UTC 起）；用户同意分派与上传。
- 计划：[sevenzip-levels-r1](../../ideas/sevenzip-levels-r1.md)；us2 那一轮见 [20261208-sevenzip-levels-main-001](../20261208-sevenzip-levels-main-001/record.md)（被 9 h 上限截停，只有 A 组第 1 轮，测的是 `914bc33`）。
- 状态：**已完成**（印度任务 `20261211T170927Z-ce946faf`，在 [P5 测量](../20261212-p5-extract-jobs-main-001/record.md) 之后）。

## 与 us2 轮的不同

- 被测版本换成 `main` `1de8de1`（有 DES-002 方案 A 和 DES-003 多线程解压）。
- [run.py](run.py)、[sz_task.py](sz_task.py) 从 us2 轮复制，只改了一处：DES-003 之后 SeedArc 的 `verify` / `extract` 默认仍是 1 线程，而 7-Zip 默认多线程。新加 `--decode-jobs J`，A、C 组给 SeedArc 的 `verify` / `extract` 加 `--jobs auto`；B 组（单线程）加 `--jobs 1`。打包参数不变。改动共 10 行，可以与原文件 diff。
- 印度 5.8 GiB 内存：us2 上卡住的 7-Zip `-mx9` 压 hard 树、以及 smallest 被内存规则拒绝，这里预计都不会出现。
- 本机 WSL 冒烟（小树，A、B 组 1 轮）：20 次打包、测试退出码全 0，A 组解压核对全部一致。

## 运行

- 输入、上传见 P5 记录（同一次 prepare）。数据是印度 `~/seedarc-data/dev040/`，hard 树在任务里按原规则生成。
- 本实验预计约 5 h；`run.py` 自己的总上限 9 h。

## 结果（2026-12-12 取回）

- 本实验 17:39–21:26 UTC，13 642 s（3 h 47 min），退出码 0；A 组 3 轮、B 组、C 组全部跑完。构建 0 警告，短 CTest 通过。
- **没有失败**：所有打包、测试、解压退出码为 0，A 组第 1 轮全部解压与源树一致（[extract_ratios.py](extract_ratios.py)）。us2 上卡住的 7-Zip `-mx9` 压 hard 树在这里正常完成；smallest 也没有被内存规则拒绝。
- 固定分析脚本（us2 轮的 [analyze.py](../20261208-sevenzip-levels-main-001/analyze.py)，未改）输出 [results/summary.md](results/summary.md)、[summary.json](results/summary.json)。下表是 A 组中位数的 SeedArc / 7-Zip 比值，小于 1 表示 SeedArc 更小或更快：

| 树 | 配对 | 体积 | 打包 | 测试 | 解压* |
| --- | --- | ---: | ---: | ---: | ---: |
| all | 1 / fastest | 0.989 | 0.28 | 0.34 | 0.77 |
| all | 5 / medium | 0.974 | 1.07 | 0.79 | 0.96 |
| all | 9 / smallest | 0.957 | 1.51 | 1.19 | 1.19 |
| cargo | 5 / medium | 0.958 | 1.03 | 0.74 | 0.93 |
| cargo | 9 / smallest | 0.979 | 1.43 | 1.15 | 1.04 |
| rustup | 1 / fastest | **1.105** | 0.28 | 0.28 | 0.64 |
| rustup | 5 / medium | 0.982 | 0.94 | 0.46 | 0.54 |
| rustup | 9 / smallest | 0.947 | 1.71 | 1.13 | 1.13 |
| hard | 5 / medium | 1.000 | 0.77 | 0.80 | 0.90 |
| hard | 9 / smallest | 1.000 | 1.70 | 1.85 | 1.60 |

\* 解压只在第 1 轮做，单次值，SeedArc 带 `--jobs auto`。

### 差距清单（对照"正式产品"，不是胜负）

1. **最小 / 较小两档打包慢**：比 7-Zip `-mx7/-mx9` 慢 1.25–1.7 倍，体积小 2–5%；打包峰值内存相近。
2. **单帧档的测试和解压比 7-Zip 慢**（smaller、smallest 1.04–1.6 倍）：解码只能单线程，DES-003 的并行帮不上；hard 树上 smallest 测试 1.85 倍。
3. **不可压数据上中高档白费时间**：hard 树上 medium、smaller、smallest 体积与 7-Zip 相同却更慢，被判"被支配"。7-Zip 同样白费，但它的 `-mx1/3` 只用 13.7 / 83.9 s，我们的 fastest 2.0 s、faster 7.7 s，这一点上我们反而好。
4. **rustup 上 fastest 比 7-Zip `-mx1` 大 10.5%**，faster 大 4.2%（zstd 对 LZMA 在这类数据上的固有差距）。
5. **快档内存高**：fastest 打包峰值 RSS 是 7-Zip `-mx1` 的 6.6–7.7 倍（多 worker 并行，帧 32 MiB），速度则快 3.5 倍左右。

### 分诊（2026-12-12，主 Agent / Claude，用户"按顺序把这些都做完吧"；只是判断与下一步建议，均未实施）

| 项 | 判断 | 受什么限制 | 建议的下一步 |
| --- | --- | --- | --- |
| 1 两个慢档打包慢 | 可研究。单帧（整体 / 256 MiB）的 SDK LZMA2 在帧内只用一个编码线程；7-Zip 的 LZMA2 会在流内分块多线程 | 帧内分块会改变输出字节，只能作为新配方 / 新档位定义（档位表未冻结，解码器不用改）；默认档要改由用户决定 | 先在服务器上测 SDK `Lzma2Enc` 多线程（块大小 × 线程数）对体积和时间的影响，再提方案 |
| 2 单帧档解码慢 | 可研究。单个 LZMA2 流本来就只能单线程解；差别可能在解码器实现（liblzma 对 7-Zip 自己的解码器） | 换解码器是新增依赖面（SDK 解码源码进 third_party，B 级）；格式不变 | 先离线比较 liblzma 和 SDK `Lzma2Dec` 对同一批帧的解码速度；差距不到约 15% 就不做 |
| 3 不可压数据上中高档白费时间 | v1 内无法根治。v1 的编码由每代配方决定，没有逐帧 Store / 换编码器 | 格式版本 1 已冻结；逐帧选择编码器需要新格式版本（C 级） | 记作下一格式版本的候选；v1 内能做的只有 CLI 提示（例如打包后报告"压缩率接近 1，建议 fastest"），要用户定是否需要 |
| 4 rustup 上 fastest 比 `-mx1` 大 10.5% | 接受。zstd-3 对 LZMA 在这类数据上的固有差距，换来 3.5 倍左右的速度 | 档位定义是用户的取舍 | 不动；GUI / 文档里说明 fastest 偏速度 |
| 5 快档内存高 | 部分已缓解。REV-002 4.1 第 1 项让压缩帧只留自己的大小，本机 fastest `--jobs 8` 峰值 RSS 降约 26%（[rev002-memory-local](../20261212-rev002-memory-local-001/record.md)）；其余来自并行 worker 数 × 32 MiB 帧，属设计 | `--memory-budget` 已能限制 | 下次服务器批次在同一台机器上复测 fastest 的峰值，更新这一项的倍数 |

**第 1、2 项的测量结果（2026-12-12，[lzma2-mt-india](../20261212-lzma2-mt-india-main-001/record.md)）**：都按预先的规则**不改**。第 1 项：帧内分块能把慢档编码墙钟降到 0.28–0.51 倍，但流字节大 1.8–17%，最温和的 128 MiB × 2 线程在 rustup 上也大 7–9%，超过 1.01 倍的门槛。第 2 项：SDK 的 C 版 `Lzma2Dec` 比 liblzma 慢 29–36%，不换；而且解码本身只要 1–3 s，解压差距多半不在解码这一步（未测）。

与 us2 轮相比：那一轮测的是 `914bc33`，cargo 解压 36–40 s；现在 cargo 各档 1.4–2.9 s（机器不同，不能直接相减，但量级变化来自 DES-002 / DES-003）。B 组（单线程）、C 组（7-Zip 关过滤器）的数字在 summary.json 里，本记录不展开。
