# ADR-0009：固实编码的 worker 数按内存预算自动选择

状态：**已接受**（用户 2026-11-27 选择"auto, 50% RAM"）。研究工具已实现 `--jobs auto`；正式 CLI 还没有固实编码，接入固实编码时按本 ADR 设默认值。日期：2026-11-27。起草：主 Agent（Claude）。决定人：用户。

本 ADR 只决定资源政策：worker 数只影响速度和内存，不影响归档字节（DEV-035、DEV-039 实测）。所以它不进入配方、Seed 或归档格式，属于 AGENTS.md 第 3 节的 B 级（默认性能参数）。

## 输入

- **DEV-035**（[记录](../../research/experiments/20261126-parallel-frames-main-001/record.md)）：帧之间相互独立，并行编码的字节与 worker 数无关。印度 4 核机器上，慢配方快 3.3–3.4 倍。
- **DEV-039**（[记录](../../research/experiments/20261127-parallel-memory-main-001/record.md)）：
  - 每个 worker 的内存，在 32 MiB 分帧下是 Zstd-19 111 MiB、LZMA2-9 273 MiB，在 128 MiB 分帧下是 LZMA2-9 799 MiB；
  - 用压缩库给出的估算（`solid_encoder_memory`）算，8 个配方都不低于实测，偏大 1.16–1.59 倍；
  - 8 线程时，慢配方快 4.2–5.2 倍，快速 Zstd 只快 1.2–1.5 倍。

## 决定

1. **默认 `auto`**。正式 CLI 接入固实编码时，默认按下面的规则选 worker 数；用户可以用 `--jobs N` 指定 1–16。
2. **规则**（每一代独立计算）：

   ```text
   预算       = 物理内存 × 50%      （可用 --memory-budget 覆盖）
   可用       = 预算 − 当前常驻内存 − 本代原始字节（编码结果在写出之前的上界）
   每个 worker = 本代最大帧 + solid_encoder_memory(该帧)
   jobs       = clamp(floor(可用 / 每个 worker), 1, min(16, 逻辑核数, 帧数))
   ```

3. **超出预算时**：仍用 1 个 worker 并明确报告（`memory_over_budget`），不悄悄换成更轻的配方，也不改变输出。
4. **快速 Zstd 也适用同一规则**。加速有限，但内存风险也小，不单独设例外。
5. **报告**：每次选择都报告选了几个、受什么限制（内存、核数、帧数、上限 16）以及各项数值。研究工具输出到 stderr。

## 不做

- 不在运行中途根据内存变化调整 worker 数；
- 不把 worker 数写进归档；
- 不改研究工具的默认值（仍为 1），以便和以前实验的计时比较。研究工具需要显式写 `--jobs auto`。

## 风险与限制

- 估算偏大，所以在内存小的机器上可能少开 worker，速度偏保守，但不会超出预算。
- "估算 ≥ 实测"只在 Windows 上用峰值工作集验证过，Linux 和 commit charge 都还没测。正式发布前要补。
- "当前常驻内存"反映的是研究工具整树读入的情况。正式 CLI 流式读入后，这一项会变小，规则本身不用改。
- 物理内存一半是针对单个进程的；同时运行多个压缩任务时，各个任务的预算会叠加。

## 实现（研究工具，2026-11-27）

- `study_common.hpp`：`physical_memory_bytes`、`resident_bytes`（Windows / Linux）。
- `append4_study.cpp`：`choose_jobs`、`--jobs auto [--memory-budget BYTES]`；在 `encode_pending` 里每一代计算一次，并把结果报告到 stderr。
- `core/codec/dictionary.{hpp,cpp}`：`solid_encoder_memory`（DEV-039）。
- 测试 `research.solid_recipe`：
  - `auto` 与固定 worker 数的字节相同；
  - 1 字节预算时报告 `memory_over_budget` 并用 1 个 worker；
  - 预算极大时受帧数或核数限制；
  - 拒绝非法拼写和 0 预算，以及没有 `auto` 时单独给出的 `--memory-budget`。

## 实现补记：流式 recipe-pack（DEV-048，2026-11-28）

- `recipe-pack` 改为流式读写后，编码好的帧按顺序立即写盘，不再保留到排版，所以规则里的"本代原始字节"一项在该路径上取 0；"当前常驻内存"也只剩文件清单。其余各项和公式不变。
- 为了让"立即写盘"有上界，并行时在途的帧不超过 worker 数（第一个未写出的帧之后最多 worker 个）。
- 其他命令（追加、合并、旧模式）仍是内存路径，预留项照旧。

## 实现补记：流式在途窗口（DEV-052，2026-11-29）

- DEV-049 / DEV-052 实测，"在途帧不超过 worker 数"会让 worker 空等慢帧：在印度 4 vCPU 上，多帧打包比内存路径慢 13–27%。窗口放宽到 2 × worker 后，等待为 0，速度与内存路径持平，峰值仍比内存路径低 11–36%。见[记录](../../research/experiments/20261128-stream-window-main-001/record.md)。
- 新的默认窗口：
  - 显式 `--jobs N`：2 × worker，不超过帧数。
  - `--jobs auto`：worker 数仍按上面的公式选出，不受窗口影响。多出来的在途帧只从剩余预算里出，即 (可用 − worker × 每 worker 估算) / (最大帧 + 最大帧 / 16 + 1 MiB)，最多 worker 个。实际窗口写进 `jobs_auto` 报告的 `stream_window` 字段。这样最坏情况下（每个等待帧都接近原始大小）也不超出预算。
- 字节不变；研究选项 `--stream-window jobs|all|N` 可以复现旧规则或其他窗口。

## 实现补记：SDK 配方的核数上限（DEV-061，2026-11-29）

- SDK mf2 的 worker 会另开一个匹配查找线程，实测每个 worker 占约 1.5 个 CPU。按一个 worker 一个 CPU 来算会超订。
  - 印度 4 vCPU（[DEV-060](../../research/experiments/20261129-mf2-workers-main-001/record.md)）：3 个 worker 比 4 个快 5–7%。
  - 笔记本 WSL 16 线程（[DEV-061](../../research/experiments/20261129-mf2-workers-wsl-main-001/record.md)），16 MiB 帧：10–14 个 worker 比 16 个快到 8%，峰值内存低约 30%。
  - 32 MiB 帧那一组噪声很大，16 个反而最好，结论只靠 16 MiB 帧和印度的数据。
- 新规则：编码器字段为 SDK 时，公式里的"核数"取 max(1, round(核数 / 1.4))，用整数算就是 `(核数 × 5 + 3) / 7`。4 核得 3，16 核得 11。liblzma 和 Zstd 仍按全部核数。
- 用户 2026-11-29 选定这个公式。另一个候选"核数 − 1"在 16 核上得 15，几乎等于不改。
- `jobs_auto` 报告新增两个字段：`hardware_cores`（硬件线程数）和 `cores`（计入公式的核数）。`limited_by` 的取值不变。
- 只影响 `--jobs auto` 选出的 worker 数，字节不变。显式 `--jobs N` 不受影响。
