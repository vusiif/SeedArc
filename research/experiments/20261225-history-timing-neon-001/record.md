# 20261225-history-timing-neon-001：带历史的包（V2-F1）第 3 步耗时与内存测量

状态：计划（脚本已写好并通过本机 `--smoke` 试跑，0 校验失败；印度服务器当前被占用，正式运行延后，上传前须征得用户同意）。
负责人：V2-F1 执行 Agent（Gemini Neon）；关联 STATUS 任务：`V2-F1`；起止时间（含时区）：未运行。

## 问题、假设与相关工作

承接第 2 步大小测量（[20261225-history-size-neon-001](../20261225-history-size-neon-001/record.md)），按 [archive-history-r0](../../ideas/archive-history-r0.md) 第 3 节，在不修改产品代码的前提下，回答第 3 个问题：

- 连续存入 21 次历史以后，从增量历史包 B 中取回最新快照（`s21`）会比直接解压完整包 `A_s21` 慢多少？峰值内存占多少？

同时顺带观测（不设门槛，仅作设计参考）：

- 跳过落盘重读（`--no-recheck`）后的纯解码/写盘耗时比例；
- 取回中间历史快照（`s11`）的耗时；
- 末次增量原地续写（`append --in-place --into s21`）相比重新打完整包 `A_s21` 的写入加速；
- `verify`、`list`、`describe` 在 21 代包 B 与单代包 `A_s21` 上的开销差异。

## 实验设计（开跑前锁定，之后不改）

1. **运行环境与独占要求**：在印度 Linux 服务器上以 `in-long-task` **独占模式**（`--exclusive`，无其他并发任务，4 逻辑处理器、`--jobs 4`、GCC 14 Release）运行，使用 `--disk-gib 6`（工作目录含编译与 S3 临时解压）。每次上传、下载前均须先征得用户同意。
2. **容器与选项**：与第 2 步完全一致——`--format sarc2 --front-tables off`，B 每次续写均用 `append --in-place --into s{k:02d}` 并显式指定 `--tier`（`fastest` 与 `medium` 两档）。
3. **数据集**：沿用第 2 步的 S1 / S2 / S3（各 21 快照，`f5c9cb4` 与 `S3_SEED=20261225`）。S3 为合成数据，单独报告，不参与主判定。
4. **轮次、预热与顺序**：
   - 先完整构建并 `verify` 四个静态测试包（`A_s11`、`A_s21`、`B_s20`、`B_s21`），不计入计时；
   - 每组（数据集 × 档位）先执行 **1 轮预热**（预热轮顺便核对 `extract_a_last`、`extract_b_latest_paths`、`extract_a_mid`、`extract_b_mid_paths` 解出文件的逐字节 SHA-256 完整性，校验不计入计时）；
   - 随后执行 **3 轮正式计时**，奇数轮先测 A 后测 B，偶数轮先测 B 后测 A（交替消除缓存与温度漂移）；
   - 每轮记录墙钟秒数（取 3 轮中位数）与峰值常驻内存 RSS（Linux `os.wait4` `ru_maxrss`，取 3 轮最大值）。
5. **取回最新快照的两种口径**：
   - **`extract_b_latest_paths`**（主口径）：将 `s21` 仍存活的文件在 B 中的归档路径（约 12,879 条，Linux 约 700 KB，远低于 `ARG_MAX`）传给 `seedarc extract B.sarc -o out --jobs 4 -- <paths...>`，模拟历史读取端只写出/重读最新版本文件、跳过已覆盖或删除文件；
   - **`extract_b_all`**（保守上界）：整包解压 B 的全部 21 代。

### 锁定判定标准（与 `archive-history-r0.md` §3 一致，开跑后不改）

| 观察项 | 标准 | 不过如何处理 |
| --- | --- | --- |
| **取回最新快照耗时**（S1、S2，`fastest` 与 `medium`，默认开启重读校验） | `extract_b_latest_paths` 中位耗时 `<= 2.0×` `extract_a_last` | 超过 `2.0×` 时在设计中提醒用户整理（`consolidate`）或调整读取/布局做法 |

S3 单独报告，不参与主判定。

## 代码、环境与输入

- 脚本（纯 Python 3.12+ 标准库）及 SHA-256：
  - `research/scripts/history_datasets.py`：`4cd6b517617955417b1e2ef233bc9144dfb5132224314a961aa2f8f755dab691`
  - `research/scripts/history_timing.py`：`450a3da2dd204512cd235235119e00a174131a99640194aae5098f1a085e1e19`
  - `research/scripts/history_timing_analyze.py`：`257892acda7fe2d0fd5948a62fb03cd82b3869993bdc9fb022242764fc5d2650`
- 本机试跑验证（2026-12-25，`--smoke --jobs 2 --rounds 2 --warmup 1 --low-priority`，不作正式计时）：S1/S2/S3 × `fastest`/`medium` 全路径跑通，退出码 `0`，0 失败（全部解压重建逐字节 SHA-256 校验通过）。
- 产品源码：未修改；待印度空闲并获用户批准上传后，在印度服务器以 GCC 14 Release 编译 `v2` / `try/history` 对应产品代码（提交 `b29bbf7` 相同源码）并记录 ELF SHA-256。
- 上传物计划（尚未上传，届时逐项报批）：
  1. 精简 `source.zip`（编译 CLI 所需源码，不含 `research/` 历史记录）+ `libsodium-1.0.22.tar.gz` + `sodium.cmake` + 测量脚本（`< 16 MiB`，走 `in-long-task --input-dir`）；
  2. 公开的本仓库历史 bundle（含 `f5c9cb4` 主线提交，约 25 MiB；如超 16 MiB 则在获批后走 `rclone-transfer` 传入只读数据目录，不传任何私人或本地 `L1` 数据）。

## 复现命令

```sh
# 1. 本机小数据试跑（验证脚本逻辑，不作正式计时）
python -X utf8 research/scripts/history_timing.py \
  --seedarc <seedarc_exe> --repo . \
  --work research/local/history-timing-smoke \
  --out research/local/history-timing-smoke/raw_timing.jsonl \
  --jobs 2 --rounds 2 --warmup 1 --machine local-smoke --smoke --low-priority

python -X utf8 research/scripts/history_timing_analyze.py \
  research/local/history-timing-smoke/raw_timing.jsonl

# 2. 印度服务器正式独占运行（待服务器空闲并获批后执行）
python3 -I history_timing.py \
  --seedarc release/cli/seedarc --repo repo.git \
  --work "$TASK_WORK/timing" \
  --out "$TASK_RESULTS/raw_timing.jsonl" \
  --jobs 4 --rounds 3 --warmup 1 --machine india-linux

python3 -I history_timing_analyze.py \
  "$TASK_RESULTS/raw_timing.jsonl" \
  --out-md "$TASK_RESULTS/summary.md"
```

## 执行与原始结果

未运行（印度服务器暂时被占用，延后执行）。

## 分析与结论

尚无结论。

## 独立验证与更正

尚未独立验证。
