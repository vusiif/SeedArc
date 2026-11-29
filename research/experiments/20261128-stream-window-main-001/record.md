# 流式打包的在途窗口：是不是 DEV-049 变慢的原因（DEV-052）

2026-11-28 至 29，主 Agent（Claude），无委派。状态：执行者报告，**未经独立审计**。

## 问题

[DEV-049](../20261128-stream-retest-main-001/record.md) 中，流式 `recipe-pack`（`634c7a3`）的多帧格子在 worker 数不变的情况下，比内存版（`813679f`）慢了 0–40%。怀疑的原因是：流式规定从第一个未写出的帧算起，在途帧不超过 worker 数。前面的帧编得慢，后面编完的帧就占着名额干等，空闲的 worker 领不到新帧。

## 方法

- **研究旋钮**：`append4_study --stream-window jobs|all|N`，提交 `6670b8b`。只改变在途帧数，不改变字节。显式给出时，在 stderr 报告实际窗口，以及 worker 因窗口而等待的累计时间。
- **印度任务** `20261128T172557Z-803bbd0d`：独占模式，监控补丁 `d88dc2fc…`，17:26–18:59 UTC 共 5 594 s，exit 0，日志未截断。取回的 bundle `da198b11…` 核验通过，现场已清理。脚本见 [window_ab_task.py](../../scripts/window_ab_task.py)。
  - 先编译新工具，跑 GCC Release 全量 CTest 51/51，再做写包交叉检查，结果与 MSVC 参考一致；然后编译 `813679f` 的内存版工具。
  - 数据：服务器上的 DEV-040 副本，逐文件核对 SHA。
  - 四个对照组：`mem`（内存版）、`w-jobs`（窗口 = worker 数，即 DEV-048 规则）、`w-2x`（2 × worker）、`w-all`（不设窗口）。
  - 四个格子：DEV-049 里 worker 数不变却变慢的多帧格子，加上"全部"树 64 MiB 帧。`--jobs` 固定，不用 auto。
  - 跑 3 轮，每轮轮换四组的先后顺序。计的是进程墙钟，峰值取子进程 `ru_maxrss`。同一格子的所有运行必须 SHA 相同。
  - 第一次提交的任务 `20261128T170746Z-d5061b6e` 失败了：编译 zstd 命令行工具时，configure 漏传了 C++ 编译器，是脚本的错误。失败前它已跑完 CTest 51/51 和交叉检查。日志已取回，现场已清理。
- **us2 任务** `20261128T170838Z-39f5e7bf`：同一份源码，Clang 20 ASan+UBSan 全量 50/50，solid_recipe 直接运行通过（2 653 s），0 warning，0 个 sanitizer 报告。见 [us2/](us2/)，现场已清理。
- **报表**：[report.md](report.md)，由 [window_ab_report.py](../../scripts/window_ab_report.py) 生成。原始数据在 `india/results/raw.jsonl`。

## 结果

48 次运行，每个格子的归档全部逐字节相同。

| 格子（帧数，worker） | mem | w-jobs | w-2x | w-all | w-jobs 窗口等待 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 全部 32 MiB（18，4） | 89.1 s | 113.3 s（**+27.2%**） | 88.8 s（−0.3%） | 88.8 s（−0.3%） | 69.6 s |
| cargo 32 MiB（9，4） | 48.2 s | 54.8 s（**+13.5%**） | 46.8 s（−2.9%） | 47.1 s（−2.3%） | 52.1 s |
| 全部 64 MiB（9，3） | 122.0 s | 120.4 s（−1.3%） | 117.7 s（−3.6%） | 117.3 s（−3.9%） | 0.4 s |
| append-r1 dev 64 MiB（4，3） | 114.7 s | 138.8 s（**+21.0%**） | 114.4 s（−0.2%） | 123.1 s（+7.4%） | 24.6 s |

表中是 3 轮的中位数；"窗口等待"是所有 worker 等待时间之和，也取中位数。

- **原因确认**：凡是变慢的格子，w-jobs 都有可观的窗口等待（25–70 s）。窗口放宽到 2 × worker 后，等待降为 0，速度回到内存版的水平。"全部"64 MiB 帧几乎没有等待，也就没有变慢，与 DEV-049 中 worker 数从 2 升到 3 后它反而变快一致。
- **噪声**：append-r1 dev 只有 4 帧，w-2x 和 w-all 的实际窗口都是 4，配置完全相同，中位数却差 7%（114.4 对 123.1 s）。这台机器上单格的差异小于 ±7% 时不作结论。
- **峰值内存**（最大值）：

| 格子 | mem | w-jobs | w-2x | w-all |
| --- | ---: | ---: | ---: | ---: |
| 全部 32 MiB | 2 199 MiB | 1 395 MiB | 1 398 MiB | 1 415 MiB |
| cargo 32 MiB | 1 665 MiB | 1 382 MiB | 1 387 MiB | 1 391 MiB |
| 全部 64 MiB | 2 608 MiB | 1 861 MiB | 1 878 MiB | 1 870 MiB |
| append-r1 dev 64 MiB | 2 049 MiB | 1 369 MiB | 1 817 MiB | 1 818 MiB |

  放宽窗口后，峰值仍比内存版低 11–36%。append-r1 dev 一格在 w-jobs 下低约 450 MiB，原因是那时 worker 在空等，3 个编码器同时工作的时间少；不是窗口本身省下的内存。

## 采取的改动

B 级：改的是默认性能参数，外部契约和字节都不变，可以验证。

- **流式默认窗口改为 2 × worker**，且不超过帧数。
- **`--jobs auto` 时**，多出来的在途帧只从内存预算的余量里出：先按原规则选好 worker 数，再用余量除以每个等待帧的上界（最大帧 + 1/16 + 1 MiB），最多多放 worker 数个。所以 worker 数从不因此减少，最坏情况（数据不可压缩）下也仍在预算之内。实际窗口写进 `jobs_auto` 报告的 `stream_window` 字段。
- **显式 `--jobs N` 时**，直接用 2 × worker，因为显式指定本来就不承诺预算。
- `--stream-window jobs` 仍表示旧规则（1 × worker），用于复现本实验。
- 用 DEV-049 的报告重算：如果把"每个 worker 额外留一个最大帧"直接加进每 worker 的估算，cargo dict128 128 MiB 帧会从 2 个 worker 降到 1 个，丢掉 DEV-049 的 −40%。所以选了"只从余量里出"的做法。
- [ADR-0009](../../../docs/decisions/0009-solid-encode-worker-budget.md) 已补记。
- 测试：`check_solid_recipe.cmake` 新增两例。预算极大时窗口 = min(帧数, 2 × worker)；预算不足一个 worker 时窗口 = 1；两例写出的字节都与默认相同。
- 验证（2026-11-29，本机）：
  - MSVC Release：构建 0 warning，全量 CTest 50/50。新用例第一次写了 13 位的预算值，超过研究工具数字解析的 12 位上限，被拒绝；改成 512 GiB 后通过。
  - WSL GCC Release：全量 51/51，0 warning。
  - WSL Clang ASan+UBSan：全量 51/51，0 warning，0 个 sanitizer 报告。
  - WSL Clang TSan：只跑了 `check_solid_recipe.cmake`，因为这次改的是并行交付代码。通过，0 个 ThreadSanitizer 报告。
  - 日志见 [wsl/](wsl/)，源码为临时提交 `de0e1af`，与本次提交内容相同。

## 结论与限制

- DEV-049 的变慢来自在途窗口，不是宿主噪声，也不是流式读盘。放宽到 2 × worker 就能消除，且只多用很少的内存。
- 只测了 4 vCPU 的印度机和 4 个格子。worker 更多时，2 倍窗口是否仍然够用，没有测过。
- 改动后的默认窗口本身还没有在印度跑过速度矩阵；本次的 w-2x 组与它的显式 `--jobs` 情形相同。`--jobs auto` 下的窗口取决于预算余量，印度上 32 / 64 MiB 帧余量充足，预计和 w-2x 一样，但没有实测。
