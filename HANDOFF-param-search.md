# 交接：离线参数搜索 / 学习式选种（DEV-071）

写于 2026-12-15，基线 `main` `3a6af08`（另有未提交的文档改动，见 [HANDOFF.md](HANDOFF.md)）。用户原话："我想要把搜索实验分出去给其他 agent 做……另外那个服务器也交给它吧"。

接手的 Agent 从这里开始读。**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**：本文件只交代这条研究线，不是另一份台账。任务开始、取得结果、遇到阻塞、交接时，都更新 STATUS 任务表里的 DEV-071 这一行。

## 1. 你负责什么

- **整条研究线**：想法稿 [offline-param-search-r0](research/ideas/offline-param-search-r0.md)，路线写在 [开发计划 M6](docs/development-plan.md) 的"离线参数搜索与学习式选种"一节。目标是在研究阶段用服务器整包试压，把"什么数据配什么配方最好"学成一张可读、带版本号、可以确定执行的规则表。产品仍然只查表，不试压。
- **印度服务器上正在跑的第一轮**：`20261215T044331Z-0978ab38`，由你接手（见第 3 节）。
- **不归你**：GUI、安装包和右键集成、M4 验收、`core/` 的产品改动，以及 HANDOFF 里其余的待办，这些仍归主会话。第二轮如果要改产品代码或映射，先在 STATUS 里和协调者（主 Agent）说好。

## 1.1 分支（用户 2026-12-15："让它开一个新分支做吧"）

- 这条线的所有改动都在新分支 **`param-search`** 上做，不直接改 `main`。建议用独立 worktree，不要在主会话的检出目录里切分支，免得动到主会话的工作区。
- 分支从包含本交接文档的 `main` 提交切出。本文件和相关文档改动在写下时还未提交；如果 `main` 上还找不到 `HANDOFF-param-search.md`，先请用户把这批文档提交到 `main`（或由协调者提交），再切分支。
- 在分支上可以按阶段提交（提交前照例逐个 stage、grep 本机路径 / 用户名 / 服务器地址 / 邮箱）；**推送分支、合并回 `main` 都要用户同意**，合并由协调者（主 Agent）审核。
- 分支上要改的共享文件只限 STATUS 的 DEV-071 行和自己的交接条目；合并时由协调者处理冲突。

## 2. 开工前必读

1. [AGENTS.md](AGENTS.md)，尤其是第 2、3、9 节：权限分级、诚实报告、研究归档。
2. [research/README.md](research/README.md)：实验目录和记录格式都按它来。
3. 想法稿 [offline-param-search-r0](research/ideas/offline-param-search-r0.md) 全文。§5 是采纳门槛，§6 是学习式选种的扩展，§7 是待定项。
4. 第一轮记录 [ops-headroom](research/experiments/20261215-ops-headroom-main-001/record.md)。§3 是预登记的判定规则，**不得修改**。
5. 背景（按需读）：[preference-search-r1](research/ideas/preference-search-r1.md)，产品默认不试压；E1（DEV-065），抽样预测整包已判失败；[ADR-0019](docs/decisions/0019-mapping-revision-5-x86-bcj.md)，映射修订 5 的先例；`docs/users_idea/` 和 [user-vision](docs/user-vision.md)。

## 3. 印度任务（已在运行）

- 任务 `20261215T044331Z-0978ab38`：2026-12-15 04:43 UTC 开始，独占印度，时限 12 h，磁盘 6 GiB，估计约 5 h。
- 客户端：`~/.claude/skills/in-long-task/scripts/in_task.py`，用法见 `in-long-task` skill。
  - `status`：查状态。没有挂后台等待进程，直接查就行；不要轮询。
  - `fetch --output <目录>`：取回结果。
  - `clean --receipt <fetch 目录>/<id>.receipt.json`：清理服务器上的任务。注意要用 **fetch 写出的回执**，不是 prepare 回执。
- 本机文件（都被 git 忽略）：`research/local/` 不进 git，**新开的 worktree 里没有它**。这些文件只在主检出目录的 `research/local/` 下，用它们时要去主检出目录取，可以读或引用，但不要移动或删除。dev040 的数据也在那里（`dev040-data/`），研究用的 `dup-local-dev-r1/`、`bin-local-dev-r1/` 同样在那里。prepare 回执在 `research/local/ops-headroom/receipts/`，输入包在 `research/local/ops-headroom/input/`（`source.zip`、`ops_task.py`）。
- 结果是 `raw.jsonl`。每行的 `kind` 是 inputs / start / tree / mix / eval / end 之一。eval 行带这些字段：part、tree、role、recipe、bytes、compress{wall_s,user_s,sys_s,maxrss_bytes,exit}、verify_exit。

### 结束后的步骤

1. **先征得用户的下载同意**：说明文件、来源和大小，用户点头后再 fetch。下载要计时，并在 `research/local/transfer-log.jsonl` 追加一条记录（这条规矩对上传同样适用）。
2. 核对：`end` 行的 failures 为空；所有 `compress.exit` 和 `verify_exit` 都是 0。有不为 0 的，如实记录，不能悄悄丢掉。
3. 在实验目录里写 `analyze.py`，按 record §3 算出每棵树的 H_S、H_size、H_time，墙钟取两次中较小的值。把结果和"有没有可学的余量"的结论写在 record §5 之后，原始指标的摘要也放进实验目录。
4. 分析核对完以后再 `clean`。
5. 用户在长任务期间会停掉服务器的 `apt-daily-upgrade.timer`。任务结束时提醒用户把它重新启动。

## 4. 第一轮之后

- **10 棵树都没有可学的余量**：学习式选种这一轮到此为止。如实写进 record 和 STATUS，失败的结果照样保留。
- **有余量**：围绕有余量的那几类数据设计第二轮，写成新的实验目录和配置，判定规则在开测前写定。
  - 想法稿 §7 的待定项要在第二轮开测前定下来：每类数据几棵树、每棵多大、搜索预算，以及 lc / lp / pb 要不要先做一次很小的试探。会显著改变方向的取舍，先问用户。
  - 按想法稿 §6 做：按比例混合造树，打标签（smallest 取字节最少的配方，其余档取"字节–时间"前沿上的点），特征只用打包时本来就有的廉价全量统计，**不能试压**，学成决策表或小决策树，不用黑箱模型。
  - 服务器按内存分工（想法稿 §4）：大字典的候选只放印度；us2 只跑字典小的候选；hk1 只跑 fastest 到 medium 几档的候选。字节数和机器无关，可以三台并行；**计时只在印度**。us2、hk1 目前空闲，主会话也可能用到，开任务前先在 STATUS 里写明占用。
  - 规则采纳按想法稿 §5 第 2–3 条走：先在研究集上达到门槛，再在**新建的**留出集上复验一次。研究期间不碰任何留出集。新规则要作为新的规则修订；配方空间外的参数需要新的映射修订，属于 C 级，先经用户同意。

## 5. 规矩速记（详见 AGENTS.md）

- 每次上传、下载都要用户逐次同意，并计时、记入 transfer-log。上传走 `rclone-transfer` skill；大文件按记忆里的分块并行方式传。上传慢多半是本地代理绕道美国所致。
- 公司数据（tt、星闪）不上传，也不参与实验。本机 Music / Desktop / Downloads 的数据可以用于测试，但只能在本机用；提交里不能出现本机路径。
- 本机只做构建和短检查，长测试放服务器，正式计时只在印度。
- 只有用户说了才提交或推送。提交前逐个 stage，并 grep 一遍本机路径、用户名、服务器地址和邮箱。
- 写入范围：`research/ideas/offline-param-search-*`、`research/experiments/<本线的 run-id>/`、`research/configs/`、`research/scripts/`（新增的脚本）、`research/local/ops-headroom*/`，以及 STATUS 里 DEV-071 这一行和你自己的交接条目。别的共享文件要改，先和协调者说好。
- 构建、测试、实验没有实际运行，就明确写"未运行"。负面结果和中途停止的结果都要记录。
- 省着用额度。
