# SeedArc 交接快照

更新：2026-12-15，写于 REVIEW-1214 收尾（`27a540b`）与 GUI-002 合并（`3a6af08`）都推送之后；`main` 与 `origin/main` 同步，另有下面列出的未提交改动。新会话的 Agent 从这里开始读。

**当前进度的唯一入口仍是 [STATUS.md](STATUS.md)**。本文件只是交接快照，不是任务台账：领任务、记结果、记阻塞都写进 STATUS。上一版快照：`git show 3a6af08:HANDOFF.md`（2026-12-13）。

**为什么换会话**：上下文已压缩多次。用户 2026-12-15 说"我们这个会话任务也基本完成了，你写个交接文档吧，我开一个新的会话，服务器也交给那个新会话"。没有工具故障。

用户："我们这个会话任务也基本完成了，你写个交接文档吧，我开一个新的会话，服务器也交给那个新会话"。本节取代原"暂停待办"清单（那份清单里的第 1–3 项已全部完成）。

## 已完成（本会话）

- 三台服务器的 REVIEW-1214 结果都已取回、核对、clean，结果写进 [review-followup 记录](research/experiments/20261214-review-followup-main-001/record.md)：印度计时、us2 Clang 全量与 fuzz、hk1 fuzz，全部通过。
- REVIEW-1214 收尾提交 `27a540b` 已推送。
- GUI-002 终审与合并 `3a6af08`（合并 `origin/gui-ui1b` `c418ee3`）已推送。
- 用户决定了安装包与右键集成的细节，写进 [gui-feature-plan](docs/gui-feature-plan.md) §5 和新稿 [shell-integration-plan](docs/shell-integration-plan.md)（未排期）。
- 离线参数搜索想法稿 [offline-param-search-r0](research/ideas/offline-param-search-r0.md)；第一轮已开跑（见下）。

## 正在运行：已交给搜索 Agent（DEV-071）

用户 2026-12-15 把搜索实验连同印度这个任务分给另一个 Agent，交接见 [HANDOFF-param-search.md](HANDOFF-param-search.md)。主会话不再取回或清理这个任务；下面的细节保留作参考。

- **印度 `20261215T044331Z-0978ab38`**，ops-headroom 第一轮，2026-12-15 04:43 UTC 起，独占，时限 12 h，磁盘 6 GiB，估计约 5 h。
  - 记录与预登记判定规则：[ops-headroom 记录](research/experiments/20261215-ops-headroom-main-001/record.md)；脚本 `ops_task.py` / `ops_task.sh` 同目录。
  - 客户端：`~/.claude/skills/in-long-task/scripts/in_task.py`（`status` / `fetch --output <目录>` / `clean --receipt <fetch 目录>/<id>.receipt.json`；注意 clean 要用 fetch 写出的回执，不是 prepare 回执）。prepare 回执在 `research/local/ops-headroom/receipts/`，输入包在 `research/local/ops-headroom/input/`（均 git 忽略）。
  - 没有挂后台等待进程，直接 `status` 查。
  - 结果是 `raw.jsonl`（kind = inputs / start / tree / mix / eval / end；eval 行有 part、tree、role、recipe、bytes、compress{wall_s,user_s,sys_s,maxrss_bytes,exit}、verify_exit）。
  - 下一步：结束后**先征得用户下载同意**（说明文件、来源、大小），fetch 并计时、记进 `research/local/transfer-log.jsonl`；核对 `end` 行 failures 为空、所有 exit 与 verify_exit 为 0；写 `analyze.py`（放实验目录，按 record §3 算 H_S、H_size、H_time，墙钟取两次中较小值），把结果和结论写进 record §5 之后；然后 clean。判定规则不得改。
- us2、hk1 当前没有任务。

## 未提交的改动（提交须用户同意）

`HANDOFF.md`、`STATUS.md`、`docs/gui-feature-plan.md`、`research/experiments/20261214-review-followup-main-001/record.md`（hk1 结果），新文件 `docs/shell-integration-plan.md`、`research/ideas/offline-param-search-r0.md`、`research/experiments/20261215-ops-headroom-main-001/`。提交前照例逐个 stage、grep 本机路径 / 用户名 / 服务器地址 / 邮箱。

## 额度重置后（约 2026-12-18）再做

1. 用户上手试用 GUI；核心库小事：追加时大小写冲突的报错不带路径（改 `core/`，需评估）。
2. 安装包与右键集成按 [shell-integration-plan](docs/shell-integration-plan.md) 实施（在用户机器上跑安装程序、改注册表属 C 级，先确认）；签名方案待用户选。
3. M4 验收与 M5 / 发布门槛的选择。
4. **离线参数搜索与学习式选种**——**已分给搜索 Agent（DEV-071），见 [HANDOFF-param-search.md](HANDOFF-param-search.md)**；主会话只做协调（用户 2026-12-15 要求列入计划；[想法稿](research/ideas/offline-param-search-r0.md)，路线见 [开发计划 M6](docs/development-plan.md)）：
   - 先完成上面印度第一轮 ops-headroom 的取回与分析，按 record §3 判定每棵树有没有"可学的余量"；
   - 全部没有余量：学习式选种到此为止，如实记录；
   - 有余量：围绕那几类数据设计第二轮（加密搜索、按比例混合造树、打标签、设计廉价特征），判定规则开测前写定；按内存分配到三台服务器（大字典只在印度，us2 小字典，hk1 fastest–medium），字节数可并行，计时只在印度；
   - 想法稿 §7 的待定项（每类树数和大小、搜索预算、lc / lp / pb 是否先小试）在第二轮开测前定；
   - 规则采纳要过新留出集复验，改映射属 C 级。
5. 杂项：
   - **已清理（2026-12-15，用户"只清第一类"）**：R29、R30 的 worktree 和本地分支，以及两条失效的 worktree 记录；本机 `.sandbox-test/`、11 月以后没用过的 `build/` 子目录、`__pycache__`；WSL 上的 `SeedArc-r30`、`seedarc-338cb97`、`hk1-smoke`、`ops-smoke`、各类一次性冒烟 / 探测 / 打包目录、源码快照，以及 worktree `SeedArc-merge`、`SeedArc-unicode`、`SeedArc-g5`。
   - 第二类没有删，等用户另行决定：`research/local/` 里的留出集 r1、r2、r2-build1、r3（约 56 GB），旧实验中间产物（约 4.2 GB），WSL 上的 `bench`、`corpora`。WSL `SeedArc-append` 有 9 个未提交的修改，保留。
   - 远端分支 `gui-ui1`、`gui-ui1b` 是否删除先问用户；
   - WSL fuzz 最小化语料 `~/fuzz-review-followup/min-*` 是否并入 `fuzz/corpus/` 待用户定；
   - `in-long-task`、`remote-servers` 两个 skill 仍写"香港只作备用"，用户已说"hk也可以用"（记忆已记，skill 未改）。

## 规矩速记（详见 AGENTS.md 与记忆）

本机不跑长测试，只做构建和短检查；正式计时只在印度；每次上传、下载都要用户逐次同意并计时；公司数据和本机测试数据不上传；只有用户说了才提交 / 推送；省额度。

