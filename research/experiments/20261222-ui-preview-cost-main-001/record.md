# 20261222-ui-preview-cost-main-001：从包里单独取一个文件要多久

状态：已完成（探索性，单机单数据集）。负责人：主 Agent（Claude）；STATUS 任务 GUI-006 第零阶段；2026-12-22。

## 问题

界面重做计划想在选中文件后自动预览，先定的界线是“要解的数据不超过 64 MiB”。要确认这条界线对应多长的等待，以及五档各要多久。

## 方法

- 每档取 5 个文件：大小在第 10% 和第 50% 位置的、最大的、要解数据最少的、最多的。
- 每个文件连续取 6 次，第 1 次预热不计，报告其余 5 次的中位数与最慢值；每次都与原文件逐字节比较。
- 时间是整个 `seedarc extract` 进程的墙钟时间：含启动、读索引、解码、写出、发布前重读。默认线程数。
- 都是热缓存，没有测冷盘、机械盘和 U 盘。

## 代码、环境与输入

- 可执行文件由 2026-12-21 的 Release 构建产生，SHA-256 `5F421E4FDA151C927F7A799FC373408A388139209106D4DCE613507E906B96E6`；仓库在 `ec31582`，当时另有未提交的文档改动。
- Windows 10.0.19045，Ryzen 7 7840H，32 GB，时区 +08:00；MSVC（Visual Studio 18 2026 生成器）Release。
- 数据：Qt 6.12.0 msvc2022_64 的 `include` 与 `bin`，按路径排序依次选入，总量上限 300 MiB：5,854 个文件，314,567,907 字节。清单与每个文件的 SHA-256 见 [manifest.txt](manifest.txt)（其 SHA-256 `AD66EE6E257758C5341A5EA3D7D455AEDA749CBAE39BD0AC7C688D602774F5F9`）。Qt 文件本身不入库，副本与五个包在被忽略的 `research/local/20261222-ui-preview-cost-main-001/`。

## 命令

```text
python preview_cost.py prepare --exe <seedarc.exe> --qt <Qt 目录> --work <工作目录> --out <本目录>
python preview_cost.py measure --exe <seedarc.exe> --work <工作目录> --out <本目录> --decode-col "decode bytes"
```

第一次 prepare 因为可执行文件用了相对路径而失败，没有产出包；脚本改为先取绝对路径后重跑。五档是同时打包的，打包时间不作为结果。

## 结果

原始数据 [raw.jsonl](raw.jsonl)（150 次，全部成功且逐字节相同），汇总 [summary.md](summary.md)。

- **medium、faster、fastest**：两个小文件 0.05–0.23 秒；最大的文件（52 MiB）中位 0.23–0.64 秒，单次最慢 0.82 秒。
- **smaller**：0.9–1.8 秒（要解 92–206 MiB）。
- **smallest**：约 2.7 秒，与文件大小几乎无关；这批数据每次都要解 298 MiB，取 0.1 KiB 也一样。

## 结论与限制

- 64 MiB 的界线可用：这台机器上对应不到 1 秒。smaller、smallest 的大包会超过界线，改为显示要解多少并给按钮。
- smallest 里连着看几个文件，每次都要重解同一大片数据。
- 只有一台机器、一套以程序和头文件为主的数据；没有测更大的包、慢盘和界面里的额外开销。
