# holdout-r2 正式评估（20261208-holdout-r2-main-001）

状态：**判定脚本和测量脚本已写好，数据集已建好（2026-12-09），未运行**。

负责人：主 Agent（Claude）。关联：
- [计划 holdout-r2](../../ideas/holdout-r2.md)，§7 用户 2026-12-08 选"Yes, all four"；
- [数据集 holdout-r2](../../datasets/holdout-r2.md)：第 2 次建库（修订 2），7 个池共 55 890 个文件、16 979 020 783 B，`--check` 通过。第 1 次建库已封存，不再使用。
  - large-file 是一个 7.2 GiB 的文件，H6 的退出码 5 情形在印度上应该能测到。
  - 驱动脚本、判定脚本按池名逐个处理，不依赖池的个数，所以不用改。写任务脚本时要按 17 GB 重新估算磁盘和时间。

被评估的是 tier-fix-r1 提交 `322284c` 的 core CLI。

## 文件

- [holdout_analyze.py](holdout_analyze.py)：判定，在任何数据和结果出现之前写好。
  - H1–H5 照搬 r1 的判定脚本。只有一处是计划 §2 事先定下的改动：默认档以退出码 5 拒绝时，不算 H1 失败；H2、H3 里涉及它的那一对记为 `refused`，跳过。
  - H6：默认档的每一次运行，要么成功且打包峰值不超过 `memory_limit_bytes`，要么退出码 5 且错误信息里有 "memory"；其余情况都算失败，包括被信号杀掉、其他退出码、峰值超限、拿不到内存上限。
  - 约束情形被拒绝时，仍算 H5 失败，与 r1 相同。
- [holdout_run.py](holdout_run.py)：每个池的测量，由 r1 的同名脚本复制而来，r1 的原件不动。改了三处：
  - 去掉外部参照，用户决定不做；
  - 池那一行记下 `MemTotal`、cgroup v2 的 `memory.max`，以及两者中的小者 `memory_limit_bytes`，读法与 core 一致；
  - 每个池先记一行 `/bin/true`，作为峰值的下限。
- 选择脚本在 [research/scripts/holdout_r2.py](../../scripts/holdout_r2.py)，由 r1 的脚本复制而来，r1 的原件不动。改了三处：
  - 盐改为 `holdout-r2:`；
  - 跳过内存快照、转储和休眠或分页文件：`.vmem`、`.vmss`、`.vmsn`、`.dmp`、`.hdmp`、`.mdmp`，以及 `hiberfil.sys`、`pagefile.sys`、`swapfile.sys`；
  - large 池收 1–3 GiB 的文件，池上限 3 GiB。
- 还没写：
  - 印度任务脚本；
  - `cases.json`：规则选出的配方要用被测提交实际算出，tier-fix 提交后再定。

## 判定脚本的自检（伪造数据，不是测量）

在 scratchpad 里用伪造的行跑了一次，确认三件事：
- 退出码 5 加内存信息时，记为拒绝，H6 归为情形 b，不算 H1 失败；
- 退出码 −9（模拟 OOM）时，H1 和 H6 都判失败；
- 缺约束情形时，H5 判为不通过。

## 运行经过

（尚未运行。）
