# E1：抽样能不能代表整包的排序（DEV-065）

- 日期：2026-12-01（本机时间，UTC−08:00）
- 执行：主 Agent（Claude）
- 用户同意开工（"Start E1"）。原计划本机运行，后按用户要求改到印度（见"运行"）。只上传源码和脚本，数据用服务器上已有的 dev 副本，不碰留出集。
- **结论：E1 未通过**（见"结果"）。
- 属于：[preference-search-r0](../../ideas/preference-search-r0.md) §7 的 E1。

## 问题

偏好搜索打算先在抽样上给候选配方排序，再只对前一两名做整包确认（§5.1）。前提是：抽样排出的名次和整包排出的名次大体一致。这次就是要检验这个前提。如果不成立，搜索就退化为"按约束在偏好档里挑"（§7）。

## 方法

规则在运行前写死在 [e1_sample_rank.py](e1_sample_rank.py) 的开头。这份是运行时的副本，与 `research/scripts/e1_sample_rank.py` 相同，SHA256 `bd0d7894…`。

- **数据**：[dup-local-dev-r1](../../datasets/dup-local-dev-r1.md)，dev 集，本机专用。
  - 三棵树：all（16 258 个文件，544 740 699 B）、cargo（14 888 个文件，268 434 309 B）、rustup（283 个文件，257 342 222 B）。
  - npm 只有 19 MB，比最小的抽样还小，不单独当一棵树，但它包含在 all 里。
- **候选**：13 个映射修订 3 的配方，顺序固定（同字节时按这个顺序排）：
  - 三个偏好档本身；
  - 它们的帧和字典邻居；
  - 无 dedup 和 liblzma 各一个；
  - LZMA2-6；
  - Zstd 19 / 9 / 3 的 32 MiB 帧，以及 Zstd 19 的 128 MiB 帧。
- **抽样**：两条规则，整个文件要么全取，要么不取。
  - **file**：按 `sha256("e1-r0:file:" + 路径)` 打乱，贪心填满。
  - **run**：按路径排序后切成 8 MiB 的连续段，段按哈希打乱，整段取用。这样同一个 crate 的不同版本留在一起。
  - 大小：all 取 64 / 128 / 256 MiB，cargo 和 rustup 取 64 / 128 MiB。抽样复制到 `research/local/e1-sample-rank-001/samples/`，不用链接。
- **测量**：`--jobs auto recipe-pack seed RECIPE DIR OUT`，记完整归档字节数和 SHA256，然后删掉这个包。字节数与 worker 数无关；墙钟时间只作观察，E1 不用它。
- **判定**（事先定好）：
  - 一个（规则，大小）组合通过，需要在它跑过的每棵树上都满足：
    - 抽样排第一的配方，整包字节比整包最优多不超过 0.5%；
    - 整包相差 2% 以上的每一对配方，抽样给出的先后都对。
  - 只要有一个 128 MiB 以内的组合通过，E1 就算通过。
  - 另外报 Spearman 系数、前三名重合数和抽样里的并列数，只作参考。
- **预先想到的弱点**：帧（或字典）不小于抽样时，配方之间的区别在抽样上会消失。例如 64 MiB 的抽样里，256 MiB 帧和整体帧压出的字节相同，它们在抽样上并列。

## 环境

- AMD Ryzen 7 7840H（8 核 16 线程），31.3 GiB 内存，Windows 10 专业工作站版。
- 工具：`build/msvc-sdk` 的 MSVC Release，`seedarc_append4_study.exe` SHA256 `1e248661…`，代码为 HEAD `29bea3d`（工作区只多了本实验的脚本和文档，源码没改）。
- Python 3.15.2。

## 运行

```powershell
python -I -B research/scripts/e1_sample_rank.py run build/msvc-sdk/research/tools/Release/seedarc_append4_study.exe research/local/dup-local-dev-r1/files research/local/e1-sample-rank-001 research/experiments/20261201-e1-sample-rank-main-001/raw.jsonl
python -I -B research/scripts/e1_sample_rank.py analyse research/experiments/20261201-e1-sample-rank-main-001/raw.jsonl research/experiments/20261201-e1-sample-rank-main-001/summary.json
```

- 冒烟测试：抽样规则在真实数据上算出的大小都在预算内；npm 子树用快档压一次，exit 0。
- **本机运行已中止**：01:28 开始后不久，用户要求长任务不在本机后台跑，改到服务器上（"长时间的工作不要在后台跑吧，尽量在服务器上跑"）。中止时还在复制抽样，没有压过任何包；`raw-local-aborted.jsonl` 只有开始那一行，保留作记录。复制出的抽样（759 MB）已删除。
- **改为印度独占任务（已准备，未启动）**：
  - `e1_sample_rank.py` 改为同一时刻只在磁盘上保留一份抽样，压完即删，以适应任务目录 2 GiB 的磁盘预算。规则、候选、判定都没有变。运行副本已同步。
  - 任务脚本 [e1_task.py](../../scripts/e1_task.py)：沿用 DEV-062 的固定工具链构建、全量 CTest、写包哈希与 MSVC 核对（`cross-reference.json` 用本机 HEAD `29bea3d` 重新生成，与 DEV-062 的相同），用服务器上已有的 dup-local-dev-r1 副本，逐文件核对 SHA。
  - 待上传的输入在 `research/local/dev065-input/`（6 个文件，约 1.88 MB；`source.zip` 只含构建所需的路径，SHA256 `57f711ea…`）。数据不上传。
  - 上传和下载都要用户单独同意：用户 2026-12-01 同意（"Approve both"）。
  - 独占任务 `20261201T102850Z-767b7afc`，8 h 上限，2026-12-01 10:29 UTC 启动。监控补丁 `d88dc2fc…`，见 [monitor-patch.json](monitor-patch.json)。

## 印度运行

- 任务 `20261201T102850Z-767b7afc`：exit 0，10:29–13:17 UTC（2 h 48 min）。结果包 1 755 876 B，SHA256 `ca37e229…`，取回时已校验（用户已同意下载）。任务已 clean。
- 上传的五个输入与本机 `research/local/dev065-input/` 逐个一致（SHA 前缀：`e1_sample_rank.py` `4cf05437…`、`e1_task.py` `168ba20d…`、`source.zip` `57f711ea…`）。
  - 注：`e1_sample_rank.py` 在改成"一次一份抽样"以后的 SHA 是 `4cf05437…`。上面"方法"一节写的 `bd0d7894…` 是改之前的版本；两版的规则、候选和判定相同。
- 环境：AMD EPYC 7K62，4 vCPU，5.8 GiB，glibc 2.39，DEV-062 的固定工具链（GCC 14）。工具 SHA256 `4eeb77af…`。
- 构建 0 warning，CTest 53/53（861 s），写包哈希与 MSVC 参考一致（`check_bounded_solid`，13 条）。
- 数据：服务器上的 dup-local-dev-r1 副本，解压后逐文件核对 SHA；留出集没有动。
- 证据在 [india/](india/)：`raw.jsonl`（240 次压缩，全部 exit 0）、`summary.json`、`e1-analyse.log`、`e1-run.log`、构建与 CTest 日志。服务器上的绝对路径已换成 `<TASK_WORK>` 等占位符，其他内容未改。

## 结果

**E1 未通过**，按事先定的判定，六个组合（file / run × 64 / 128 / 256 MiB）没有一个通过。

| 树 | 抽样 | 遗憾 | 2% 对（对 / 总） | Spearman | 前三重合 | 抽样并列 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| all | file-64 | 17.10% | 61 / 69 | 0.780 | 1 | 3 |
| all | file-128 | 7.25% | 65 / 69 | 0.901 | 2 | 3 |
| all | file-256 | 0.97% | 68 / 69 | 0.951 | 3 | 1 |
| all | run-64 | 7.25% | 64 / 69 | 0.874 | 2 | 2 |
| all | run-128 | 1.80% | 68 / 69 | 0.934 | 3 | 2 |
| all | run-256 | 1.80% | 68 / 69 | 0.934 | 3 | 1 |
| cargo | file-64 | 0.00% | 57 / 67 | 0.786 | 1 | 3 |
| cargo | file-128 | 0.00% | 61 / 67 | 0.896 | 2 | 2 |
| cargo | run-64 | 11.77% | 58 / 67 | 0.780 | 1 | 4 |
| cargo | run-128 | 0.82% | 64 / 67 | 0.918 | 2 | 2 |
| rustup | file-64 | 13.18% | 64 / 71 | 0.896 | 1 | 4 |
| rustup | file-128 | 0.00% | 70 / 71 | 0.967 | 3 | 1 |
| rustup | run-64 | 0.00% | 66 / 71 | 0.923 | 1 | 3 |
| rustup | run-128 | 8.60% | 67 / 71 | 0.934 | 2 | 2 |

- 遗憾最低的 file-256 在 all 上也有 0.97%，超过 0.5%，并且有一对排反了。
- 抽样排第一的常常是 64 MiB 或 128 MiB 帧的配方。它在抽样上和大帧配方差不多（整份抽样落进一两帧），但在整包上要大 7%–17%。
- 草稿 §7 的另一条失败条件也出现了：all 上 file-64 抽样选中的 `frame-64MiB`，整包 75 011 565 B，比兜底的快档（`frame-32MiB`，73 514 934 B）还大。§5.1 第 4 步的兜底规则（只有整包确认更好才换）能挡住这种情况，但前提是要做一次整包压缩。
- 整包最优在三棵树上都是 `dict256MiB / frame-whole`（cargo 和 rustup 上与 `frame-256MiB` 同字节）。

### 排反的是哪些对（描述，不是另一次判定）

- 14 个组合一共排反 65 对。
  - 42 对在 LZMA2-9e 的"帧 / 字典"一族内部：32 / 64 / 128 / 256 MiB 帧，128 / 256 MiB 字典。
  - 其余 23 对：
    - 21 对涉及 Zstd-19 的 128 MiB 帧，或者 dedup 与无 dedup；
    - 2 对是 rustup 上 9e 无 dedup 对 LZMA2-6 有 dedup。
- 这些差异都来自跨越很长距离的结构：帧和字典能看多远，相隔很远的重复文件能不能被 dedup 去掉。抽样只有 64–256 MiB，又把文件打散，这类结构在抽样上大多看不见。"方法"一节预先写下的弱点（帧不小于抽样时差异消失）确实出现了，而且范围比预想的大：dedup 也受影响。
- 整包上 all 的 64 MiB 帧（75 011 565 B）比 32 MiB 帧（73 514 934 B）还大。这只是记录下来的事实，这次没有查原因。

### 事后观察（探索性，不是事先定的判定，不能当独立证据）

- 把候选限制在帧、字典和 dedup 都相同的配对上，即只比编码器和级别：
  - 整包相差 ≥2% 的这种对，三棵树分别有 14 / 13 / 14 对；
  - 14 个抽样组合里没有一对排反。
- 但这些对的差距都很大（Zstd-3 / 9 / 19 对 LZMA2-6 / 9e），本来就容易排对，所以这只说明抽样大概能分清"哪种编码器和级别"，说明不了"帧和字典该多大"。如果以后要用，得另立规则，在别的数据上检验。

## 结论

- 按 [preference-search-r0](../../ideas/preference-search-r0.md) §7 的事先约定，E1 不通过时，偏好搜索退化为"按约束在偏好档里挑"，不做抽样排序。
- 帧、字典和 dedup 正是候选之间最主要的差别，而抽样恰好看不清这几项。所以在这批数据上，"先抽样排序，再整包确认前一两名"不可靠。
- 局限：
  - 只有一个 dev 数据集（三棵相关的树，都是 Rust 工具链和 crate 缓存）；
  - 候选只有 13 个；
  - 抽样规则只试了两种；
  - 墙钟时间没有用于判定。
