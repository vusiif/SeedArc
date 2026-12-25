# 20261225-encryption-speed-main-001：加密候选算法的速度粗测

状态：已完成（2026-12-25，探索性，只看量级）。负责人：v2 会话（Claude）；STATUS 任务 V2-001。

## 问题

写 [ADR-0034](../../../docs/decisions/0034-encryption.md) 前要知道两件事：加密会不会拖慢打包；Argon2id 取多少内存，打开一个包时等得起。没有设通过标准，结果只用来选默认值的量级。

## 方法

```text
bash research/scripts/encryption_speed.sh > results.txt
```

- 代码：[encryption_speed.sh](../../scripts/encryption_speed.sh)，用 Git for Windows 自带的 OpenSSL 3.5.7，没有用到 SeedArc 的代码（当时 `v2` 在 `ac2486e`）。
- 每种算法 64 KiB 一块，单线程，每次 2 秒；Argon2id 每次是一个新进程的总时间。全部重复 3 轮。
- 机器：Windows 10.0.19045，Ryzen 7 7840H。没有数据集，也没有随机种子。

## 结果

原始输出：[results.txt](results.txt)。中位数：

| 项目 | 结果 |
| --- | --- |
| ChaCha20-Poly1305 | 3.75 GB/s |
| AES-256-GCM | 12.5 GB/s |
| Argon2id 64 MiB，3 遍，并行度 4 / 1 | 190 / 190 ms |
| Argon2id 256 MiB，3 遍，并行度 1 | 573 ms |
| Argon2id 1 GiB，3 遍，并行度 1 | 2 250 ms |

## 限制

- 测的是 OpenSSL，**不是**打算使用的 libsodium；接入后要用产品代码重测。
- 本机不空闲，也只有这一台机器；老机器会慢不少。
- 时间包含进程启动，没有另外扣除。
