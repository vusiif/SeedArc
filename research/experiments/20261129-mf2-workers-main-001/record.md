# SDK mf2 的帧 worker 数与 `-fno-strict-aliasing`（DEV-060）

- 日期：2026-11-29
- 执行：主 Agent（Claude）
- 代码：`4627f6b`
- 用户同意了这次的上传和下载（"印度测 mf2 与别名选项"）。

## 问题

1. `--jobs auto` 按一个 worker 占一个 CPU 来算。可 SDK mf2 的匹配查找另开一个线程：DEV-057 估计每个 worker 约占 1.4 个 CPU，在 4 vCPU 上自动选出 3–4 个 worker 时只快了 1.09–1.45×。那么在 4 vCPU 上，显式指定 1、2、3、4 个 worker 时，真实的墙钟时间和 CPU 占用各是多少？这是决定核数上限怎么改的依据（HANDOFF 第 7 节第 3 步，B 级，测完再定）。
2. GCC 编译 SDK 时带了 `-fno-strict-aliasing`（ADR-0012 的补丁 2），它改变了 5 个文件的机器码。对速度有没有影响？去掉之后字节是否不变？

## 方法

规则在运行前定好，写在 [mf2_workers_task.py](../../scripts/mf2_workers_task.py) 的开头：

- **机器**：印度，4 vCPU，独占任务 `20261129T151754Z-19cca9ef`，6 h 上限。监控补丁 `d88dc2fc…`，与前几次相同，见 [monitor-patch.json](monitor-patch.json)。
- **工具链**：固定的，借用 `20261123T123105Z-d5596074`，与 DEV-057 相同。
- **两份构建**：
  - A 是提交时的源码：跑完整 CTest，写包哈希与 MSVC 参考核对；
  - B 是同一份源码，只从 `core/CMakeLists.txt` 删掉 `-fno-strict-aliasing` 那一行，只构建研究工具。
  - 两份都要求 0 warning，并从 Ninja 的编译命令行确认 SDK 的 `.c` 文件有没有带这个选项。
- **数据**：服务器上的 DEV-040 副本，"全部"树（`dup-local-dev-r1`），逐文件核对 SHA。没有上传用户数据。
- **配方**：`solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup` 和 `…/frame-64MiB/dedup`。
- **格子**：配方 × jobs（1、2、3、4）× 构建（A、B），跑两轮。
  - 同一格的 A 和 B 紧挨着跑：第 1 轮 A 在前，第 2 轮 B 在前。
  - 每次用 `wait4` 记下墙钟时间、user 和 sys CPU 时间、最大 RSS。
- **字节**：同一配方的所有包，不论 jobs、构建和轮次，SHA 都必须相同。每个配方的第一个包用 `verify` 读回。

## 结果

### 任务与检查

- 15:18–16:40 UTC，exit 0，日志没有截断。
  - 取回的 bundle `6c39811f…` 已核验，之后 clean。bundle 不入库，放在 `research/local/dev060-artifacts/`。
  - 原始数据：[remote/runs.jsonl](remote/runs.jsonl)，共 32 次。
- **构建 A**：
  - 0 warning；完整 CTest 52/52，857 s，见 [remote/A-ctest.log](remote/A-ctest.log)；
  - 写包哈希与 MSVC 相同（[remote/linux-cross-hashes.json](remote/linux-cross-hashes.json)）；
  - SDK 的 `.c` 编译命令带 `-fno-strict-aliasing`。
- **构建 B**：0 warning；SDK 的 `.c` 编译命令不带这个选项。
- 两个二进制的 SHA 见 [remote/environment.json](remote/environment.json)。
- **字节**：每个配方的 16 个包（4 种 jobs × 2 份构建 × 2 轮）SHA 全部相同，见 [remote/recipe-hashes.json](remote/recipe-hashes.json)。两个配方的第一个包都 `verify` 通过。
  - 32 MiB 帧：73 514 934 B；64 MiB 帧：75 011 565 B。

### 1. worker 数（印度 4 vCPU；两轮 × A / B，每格共 4 次）

| 帧 | jobs | 墙钟均值 | 相对 jobs 1 | CPU / 墙钟 | 峰值 RSS |
| --- | --- | --- | --- | --- | --- |
| 32 MiB | 1 | 204.9 s | 1.00× | 1.52–1.55 | 437 MiB |
| 32 MiB | 2 | 97.5 s | 2.10× | 2.82–2.87 | 901 MiB |
| 32 MiB | **3** | **80.7 s** | **2.54×** | 3.42–3.45 | 1 183 MiB |
| 32 MiB | 4 | 84.6 s | 2.42× | 3.49–3.55 | 1 486 MiB |
| 64 MiB | 1 | 216.6 s | 1.00× | 1.50–1.51 | 726 MiB |
| 64 MiB | 2 | 108.1 s | 2.00× | 2.81–2.84 | 1 297 MiB |
| 64 MiB | **3** | **88.0 s** | **2.46×** | 3.38–3.45 | 1 824 MiB |
| 64 MiB | 4 | 94.4 s | 2.29× | 3.37–3.40 | 2 337 MiB |

- 一个 worker 实际占约 1.5 个 CPU，与 DEV-057 估计的 1.4 相近。3 个 worker 时已经占到约 3.4 个 CPU，接近 4 vCPU 的上限。
- **在 4 vCPU 上，3 个 worker 最快**。4 个 worker 在 32 MiB 帧上慢 5%，在 64 MiB 帧上慢 7%，峰值内存还多了 26–28%。
- 但"核数 ÷ 1.4 取整"在这里得到 2 个 worker，比 3 个慢 19–23%。所以不能直接照这个公式改，见"结论"。
- **jobs 1 → 2 快了 2.0–2.1 倍，超过线性**，CPU 总时间也是 jobs 1 时更多（约 290–340 s，jobs 2 时约 275–310 s）。原因不明。猜测与流式读入有关：只有一个 worker 时，读文件和编码不能重叠。没有验证。

### 2. `-fno-strict-aliasing`

- 16 对同格的 A / B（B 是去掉选项后的构建）：B / A 墙钟比的几何均值是 **0.986**，范围 0.913–1.018。
- 同一构建两轮之间的差别可以到 ±10%（例如 32 MiB、jobs 4、A：79.5 s 和 90.2 s），所以 1.4% 在噪声范围内。
- **结论**：看不出速度影响，字节也相同。保留这个选项，因为它让 SDK 的类型双关成为有定义的行为。

## 结论

- 4 vCPU 上 SDK mf2 的最优是 3 个 worker，而现在 `--jobs auto` 会给到 4 个（内存够、帧也够时）。
- 候选改法（都没实现，属于 B 级）：
  - (a) SDK 配方的 worker 上限取 max(1, 核数 − 1)；
  - (b) 取 round(核数 ÷ 1.4)。
- 两者在 4 vCPU 上都得 3。在 16 线程上，(a) 得 15，(b) 得 11，差别很大，只有这一台机器的数据还分不出哪个对。要定下来，还得在核数更多的机器上测一次（例如 WSL 16 线程，或者 us2 的 3 vCPU）。

## 限制

- 只用了印度这一台机器、一棵树、两个配方，每格 4 次。
- 墙钟包含流式读入。
