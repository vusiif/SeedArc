# 20261225-recovery-model-main-001：恢复数据的原型

状态：已完成（2026-12-25，探索性，单机）。负责人：v2 会话（Claude）；STATUS 任务 V2-001。

## 问题与判定（运行前写下）

[ADR-0033](../../../docs/decisions/0033-recovery-data.md) 要定纠错方法。候选：GF(2^8) 上的 Reed-Solomon（Cauchy 矩阵），把受保护的字节切成 k 段、算出 m 段，k + m 不超过 256；每段按块核对，每一“列”单独修复。

1. 修得对吗？**判定**：随机丢块、每列不超过 m 块时，全部逐字节修回；一次例外都不行。
2. 够快吗？**判定**：10% 冗余、单线程、只用 SSSE3，编码不低于 200 MB/s（按受保护的字节算）；低于它就要考虑现成的库或 O(n log n) 的方法。
3. 能修多少？给出三种损坏下的数字：连成一片的损坏、随机分散的坏扇区、丢整卷。没有预设门槛，用来定默认比例。

## 方法

- [recovery_model.cpp](../../scripts/recovery_model.cpp)：编码和修复的原型。修复测试的 k、m、丢失位置都随机，三种实现交叉使用；速度取多次里最快的一次，每段 256 KiB。
- [recovery_layout.py](../../scripts/recovery_layout.py)：只算布局，不碰真实的包。坏扇区每格试 400 次，丢卷每格随机试 300 次。

环境：Windows 10.0.19045，Ryzen 7 7840H，GCC 16.2（MSYS2）`-O2`，单线程；种子 20261225。

```text
g++ -std=c++23 -O2 -static recovery_model.cpp -o recovery_model
recovery_model > speed.txt
python -X utf8 recovery_layout.py > layout.txt
```

## 结果

原始数据：[speed.txt](speed.txt)、[layout.txt](layout.txt)。

1. **修得对：达标。** 1.8 万次随机丢失全部逐字节修回。
2. **够快：达标。** 10%、SSSE3、单线程 684 MB/s，AVX2 1 080 MB/s。普通代码只有 95 MB/s，所以需要 SSSE3 这条路。
3. **能修多少**：连片的损坏基本等于冗余的比例；分散的坏扇区差得多，1 GiB 的包 3% 冗余时 100 个能修，300 个只有 6% 的机会。丢卷的情形全部补回，多占的空间接近理论最小值，卷数很多时例外。

## 偏差和限制

- 第一次测速用最低优先级、每段 1 MiB，被本机其他程序打乱，20% 反而比 50% 慢。那次的数据留在 [speed-idle-busy.txt](speed-idle-busy.txt)，不采用。改成低于正常优先级、小段、多次取最快后重测。本机仍不是空闲的，50% 和 100% 两行也不平稳，只能当粗略参考。
- 速度在内存里测，不含读盘、算哈希和写盘。
- 布局脚本用 64 KiB 的块、冗余最少 1 段，并假设恢复数据是单独的文件。ADR 第二稿这三处都改了，布局的数字以[后一次比较](../20261225-recovery-place-main-001/record.md)为准；修复正确性和速度仍以本次为准。
- “多丢一块就拒绝”只查了数量，没有别的含义。
