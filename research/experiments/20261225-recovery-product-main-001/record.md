# 20261225-recovery-product-main-001：恢复数据的整个流程有多快、占多少内存

状态：已完成（2026-12-25，探索性，单机）。负责人：v2 会话（Claude）；STATUS 任务 V2-001。

## 问题与判定（运行前写下）

[ADR-0033](../../../docs/decisions/0033-recovery-data.md) 第 9、10 节要求实测整个流程。[原型](../20261225-recovery-model-main-001/record.md)只在内存里测过计算。

1. 打包加 5% 恢复数据要多花多少时间？没有预设门槛，只报告。
2. 占多少内存？**判定**：1 GiB 的包，`protect` 的峰值内存不比 `--recovery off` 的 `protect` 多出 350 MiB（设计上限是一批 256 MiB，另加一份表和读入的一段）。
3. 修复对不对？**判定**：坏一段连续的数据（冗余量的九成）、缺任意一卷，修好后逐字节相同。

## 方法

[recovery_product.py](../../scripts/recovery_product.py)：用固定种子生成 1 GiB 随机数据（不可压缩，直接存储，这样时间主要花在读写和冗余上），对每条命令记录墙钟时间和峰值内存。每条跑 3 次取中位数，线程数固定为 4。

环境：Windows 10.0.19045，Ryzen 7 7840H，MSVC 2026 Release，Python 3.15.2；代码是 `d5bb542` 加未提交的恢复数据实现，`seedarc.exe` 的 SHA-256 开头 `8940ecc7`。

```text
python -X utf8 -B research/scripts/recovery_product.py seedarc.exe build/recovery-measure 1024 > results.tsv
```

## 结果

原始数据：[results.tsv](results.tsv)。1 GiB 不可压缩的数据，4 线程，3 次取中位数，内存取最大：

| 步骤 | 时间 | 峰值内存 |
| --- | --- | --- |
| 打包 | 2.7 s | 439 MiB |
| 打包，带 5% | 4.8 s | 441 MiB |
| `protect --recovery off` | 3.4 s | 328 MiB |
| `protect` 5% / 10% / 100% | 5.2 / 6.9 / 21.8 s | 328 MiB |
| `verify`，不带 / 带 5% | 1.1 / 2.5 s | 200 MiB |
| `repair --check`，坏了 51 MiB | 6.8 s | 283 MiB |
| `repair`，坏了 51 MiB | 12.4 s | 283 MiB |
| `repair`，12 卷缺第 5 卷 | 12.6 s | 335 MiB |

1. 1 GiB 的包，5% 大约多花 2 秒。数据不可压缩、又用最快一档，所以比例显得大；平常的打包慢得多，这 2 秒占不了多少。
2. **内存：达标。** 各种比例的 `protect` 都是 328 MiB，和不带恢复数据时相同，因为峰值出在解码校验上。
3. **修复：达标。** 坏一段的包、12 卷里逐一缺每一卷，修好后都逐字节相同；`protect` 出的包也与直接带恢复数据打的包相同。

## 偏差和限制

- 跑了两遍。第一遍本机很忙，`repair` 用了 93.6 秒，100% 的 `protect` 用了 54.6 秒，见 [results-busy.tsv](results-busy.tsv)；用 400 MiB 的包单独重测只要 5 秒，所以整套重跑了一遍，上表用第二遍。两遍的内存和修复结果一致。
- 本机不是空闲的，时间只能当粗略参考；数据在系统缓存里，没有测冷盘。
- 只测了 Windows、单个大文件。
