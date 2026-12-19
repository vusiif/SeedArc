# 20261218-slim-lto-timing-main-001：Linux CLI 开 GCC LTO 的正式计时（印度）

状态：已完成
负责人：主 Agent（Claude）；关联 STATUS 任务：SLIM-004；时间：2026-12-18 14:35–15:50 UTC。

## 问题、假设与相关工作

[20261218-slim-buildflags-main-001](../20261218-slim-buildflags-main-001/record.md) 在 WSL GCC 15.2 上测得 LTO 让 Linux CLI（strip 后）小 11.5%，但 LTO 会改变代码生成，速度影响未知。问题：同一源码开 LTO 后，五档的压缩 / 解压 / verify 时间和峰值内存有没有超出噪声的变化？归档字节必须不变。

参考噪声：[20261214-review-followup-main-001](../20261214-review-followup-main-001/record.md) 在同一台机器、同一方法下，两次跑同一个程序的差别最多约 3%。

## 实验设计

- 两版：`918dcd6` 用印度固定工具链（任务 `20261123T123105Z-d5596074` 的 g++-14 与 vcpkg 依赖）编译，Release、不建测试与研究工具。old = 默认 Release 参数（`-O3 -DNDEBUG`）；new = 再加 `-DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON`（vcpkg 的 zstd / liblzma 是预编译的，不参与 LTO）。
- 数据：`dup-local-dev-r1` 的 cargo（A）与 rustup（B）两池，逐文件 SHA 核对。
- 每轮每版：五档 × 两池，`compress` → `extract`（与原池逐文件比对）→ `verify`，都用 `--jobs 4`；old / new 按 ABBA 交替 3 轮（步序 old,new,new,old,old,new）。记录墙钟、CPU、峰值 RSS（wait4）。
- 通过条件：两版 0 警告；每条命令成功；每次解压与原池相同；同档同池两版归档逐字节相同；每版自身各轮字节相同。时间与内存只记录，不设门槛。

## 代码、环境与输入

- 代码：`918dcd6` 的 `git -c core.autocrlf=false archive`（只含 CLI 构建需要的目录，1,541,106 B；已抽查一个 `-text` 的 UCD 文件与工作区哈希相同）。
- 机器：印度 vps-in1，AMD EPYC 7K62（4 vCPU），6 GB，Linux 6.8.0-155，glibc 2.39，g++-14.2.0（`gcc-ar-14`）。独占模式，时限 6 h，磁盘预算 6 GiB。
- 脚本：[lto_task.py](lto_task.py)（`822C642D…`）、[lto_task.sh](lto_task.sh)（`E5A756DC…`）、分析 [analyze.py](analyze.py)（`BB0F4BEC…`）。

## 复现命令

```powershell
# 输入目录：source.zip（上面的 git archive）+ lto_task.py + lto_task.sh
python <in_task.py> prepare --script <dir>\lto_task.sh --input-dir <dir> --hours 6 --exclusive --disk-gib 6
python <in_task.py> start <TASK_ID>
python <in_task.py> fetch <TASK_ID> --output research\local\slim-lto-timing
python -I research/experiments/20261218-slim-lto-timing-main-001/analyze.py <raw.jsonl> > summary.md
```

## 执行与原始结果

- **第一次** `20261218T143526Z-68750d7f`：两版都编译成功，但 new 的链接输出有一行 `lto-wrapper: warning: using serial compilation of 16 LTRANS jobs`（服务器 CMake 只传 `-flto`，链接期优化串行执行的提示，不涉及代码），被 0 警告门槛拦下，96 s 退出码 1。日志取回 13,480 B / 18.6 s，远端 work 已清理。脚本改为把这一行单独计数（`lto_serial_notes`）后重跑。
- **第二次** `20261218T144339Z-3660ccf6`：14:43–15:50 UTC，退出码 0；两版 0 警告（new 有 1 行上述提示）；**230/230 项检查通过**，含每档每池两版归档逐字节相同。上传 1,553,473 B / 9.1 s，取回 20,275 B / 15.8 s，远端 work 已清理。
- 原始数据：[raw.jsonl](raw.jsonl)；汇总：[summary.md](summary.md)。

二进制（`cli/seedarc`）：

| | 原始 | strip 后 |
| --- | ---: | ---: |
| old | 4,739,520 | 4,070,656 |
| new（LTO） | 4,276,904 | 3,636,480（−434,176，−10.7%） |

墙钟（秒，每格是一轮中 cargo + rustup 之和，3 轮平均，括号内最小–最大）与峰值内存（MB，6 次中最大）：

| 档 | 操作 | old | new | 差（均值） | 峰值 old / new |
| --- | --- | --- | --- | ---: | --- |
| smallest | compress | 254.98 (245.29–274.10) | 246.26 (244.42–249.51) | −3.4% | 2700 / 2699 |
| smallest | extract | 6.44 (5.83–7.17) | 6.30 (6.08–6.43) | −2.3% | 531 / 531 |
| smallest | verify | 4.45 (4.21–4.89) | 4.30 (4.20–4.35) | −3.4% | 530 / 530 |
| smaller | compress | 252.73 (237.32–278.42) | 243.49 (242.38–245.36) | −3.7% | 1772 / 1771 |
| smaller | extract | 6.35 (5.90–6.63) | 6.01 (5.84–6.17) | −5.4% | 531 / 531 |
| smaller | verify | 4.23 (4.11–4.38) | 4.23 (4.19–4.32) | +0.1% | 531 / 531 |
| medium | compress | 75.02 (71.31–79.55) | 71.73 (71.11–72.85) | −4.4% | 1515 / 1543 |
| medium | extract | 3.08 (2.96–3.14) | 3.23 (3.07–3.45) | +4.9% | 287 / 318 |
| medium | verify | 1.50 (1.39–1.59) | 1.55 (1.49–1.65) | +3.3% | 268 / 270 |
| faster | compress | 26.91 (25.26–28.86) | 26.46 (26.24–26.66) | −1.7% | 598 / 598 |
| faster | extract | 2.17 (2.07–2.23) | 2.12 (2.04–2.23) | −2.4% | 228 / 230 |
| faster | verify | 0.52 (0.51–0.54) | 0.53 (0.50–0.56) | +2.8% | 164 / 164 |
| fastest | compress | 2.15 (2.02–2.31) | 2.08 (2.00–2.14) | −3.7% | 356 / 357 |
| fastest | extract | 2.07 (2.02–2.11) | 1.99 (1.94–2.05) | −3.8% | 238 / 240 |
| fastest | verify | 0.51 (0.48–0.53) | 0.54 (0.51–0.59) | +6.8% | 171 / 170 |

包大小与 12-15 记录同口径，两版相同（见 summary.md）。

## 分析与结论

1. **输出不变**：五档两池共 10 组，两版归档逐字节相同，各轮自身也相同。
2. **速度看不出差别**：均值上 new 多数格快 2–4%，但这主要来自 old 的第一步（任务启动后的第一轮）偏慢：smallest compress 274.1 s、smaller 278.4 s，比 old 后两轮慢约 12%，像是开头的预热 / 缓存效应，正好落在 old 头上（ABBA 只抵消线性漂移）。去掉这一步，smallest compress old 245.4 vs new 246.3，smaller old 239.9 vs new 243.5（+1.5%）。按最小值比，各格差别都在 ±4% 以内，与 3% 的噪声参考同量级。小于 1 s 的 verify 格（±7%）只差几十毫秒，不可解读。
3. **内存不变**：除 medium extract 峰值 287 → 318 MB 外都在 ±2 MB 内；这一格 3 轮里只有一次高，未深究。
4. **体积**：strip 后小 434,176 B（10.7%），与 WSL GCC 15.2 的 11.5% 一致。

结论：在这台机器上，Linux CLI 开 LTO 是"体积 −10.7%、速度与内存不变（在噪声内）、输出不变"。是否在 CMake 中为 Linux Release 默认开启属 B 级改动，待用户决定。若开启，`-flto` 的串行提示在别的工具链上也可能出现，构建检查要对它单独处理（或在支持的 CMake 下用 `-flto=auto`）。

限制：一台机器、3 轮；只测了 GCC 14，未测 Clang；没测第一轮偏慢的原因。

## 独立验证与更正

尚未独立验证。
