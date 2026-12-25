# SeedArc v2 交接

2026-12-25 重写，写给接手 v2 的新会话。最初的版本（2026-12-23，立项前）在 Git 历史里。

**一句话**：格式版本 2 的基础容器、原包续写、抢救、小块、分卷、恢复数据都已实现并推送；[加密](docs/decisions/0034-encryption.md)五步都做完了，已提交在本地 `v2`，**还没有推送**。现在做特色探索的头两样，计划都已写好，还没开始测：**[带历史的包](research/ideas/archive-history-r0.md)**和**[混用配方](research/ideas/mixed-recipes-r0.md)**。用户打算各开一个分支，交给别的 Agent，见第 3.1 节。

## 1. 先做什么

1. 读 [AGENTS.md](AGENTS.md)、本文件、`STATUS.md` 的 **V2-001** 那一行。通用的环境、规矩和踩过的坑看 [HANDOFF.md](HANDOFF.md) 第 4–6 节。
2. `git fetch` 后看 `git status` 和 `git log v2..origin/main`：工作树里可能有还没提交的设计稿，`main` 上可能有该合进来的修正。
3. 核对 `docs/users_idea/` 两份原稿有没有变：按 LF 换行算 SHA256，应为 `368ad5b9…`、`550dd2ba…`（2026-12-25 核对过）。直接对文件算会不同，因为检出时是 CRLF。
4. 看用户交给您的是哪个分支，读第 3.1 节和对应的计划，从计划第 7 节的第 1 步做起。
5. 要改加密时，先通读 ADR-0034，五步都已完成（见第 12–16 节）。E1–E5 都已定：E3 是“做成可选项”，默认不填充，其余按推荐。引入 libsodium 1.0.22 已随 E1 批准。

## 2. 现在到哪一步

| 功能 | 状态 | 说明在哪 | 主要代码（`core/solid/`） |
| --- | --- | --- | --- |
| 基础容器、内容指纹、空包、说明和添加时间 | 已实现 | [ADR-0030](docs/decisions/0030-format-version-2-base.md) | `container_v2` |
| 原包续写、`recover`、撤销 | 已实现 | ADR-0030 第 6 节 | `append_in_place`、`append_marker` |
| 抢救 `extract --salvage` | 已实现 | ADR-0030 第 7 节 | `salvage` |
| 删除、拼接、拆分、整理、`strip` | 已实现 | ADR-0030 第 11 节 | `addition_writer`、`remove`、`splice` |
| 分卷 `--volume-size`、`slice`、`join` | 已实现 | [ADR-0031](docs/decisions/0031-volumes.md) | `volumes`、`append_volumes`、`slice` |
| 小块 `--block`（映射修订 7） | 已实现 | [ADR-0032](docs/decisions/0032-small-blocks.md) | `recipe`、`layout` |
| 恢复数据 `--recovery`、`protect`、`repair` | 已实现，提交 `7a3fc3d` | [ADR-0033](docs/decisions/0033-recovery-data.md)，与原稿的差别在第 13 节 | `recovery`、`repair`，另有 `core/codec/reed_solomon` |
| **加密** | 已实现，提交 `b29bbf7`、`3bf5f3b` | [ADR-0034](docs/decisions/0034-encryption.md)，现状在第 12–16 节 | `encryption`、`encryption_format`、`encrypted_salvage`、`copy_archive`、`sealed_files`，另有 `core/codec/crypto` |
| **带历史的包**（v2 计划 F1） | 计划已写，没有测量，没有代码 | [archive-history-r0](research/ideas/archive-history-r0.md) | |
| **混用配方**（v2 计划 F2） | 计划已写，没有测量，没有代码 | [mixed-recipes-r0](research/ideas/mixed-recipes-r0.md) | |
| 界面 | 没开始 | 用户：“ui先往后推，我们先把cli功能完成的差不多之后再做ui吧” | |
| 冻结格式 v2 | 没开始 | [v2 计划](docs/v2-plan.md)第 5 节 | |

加密（2026-12-25）的验证，细节在 ADR-0034 第 16 节：

- 印度 GCC 14（任务 `20261225T084118Z-7a0e3841`）：Release 54 项通过、1 项跳过，TSan 14 项无报告，约 126 万个改坏的包无崩溃，与 MSVC 写出的逐字节相同。ASan + UBSan 只有 `solid.encryption` 失败，是测试写错。
- 之后改了那处测试、密码的清除和抢救的提示：本机 MSVC Release 无警告，全量 53/53；WSL 的 Clang ASan + UBSan 相关 7 项全过。**改后没有再跑 GCC 14 和 TSan**，下次上服务器时一起补。
- WSL 里留着编好的 libsodium（`~/seedarc-sodium-try/sodium`），再做 Linux 检查时可以直接用。

加密之前最近一次验证（源码 `7a3fc3d`）：

- 印度 GCC 14：Release 和 ASan + UBSan 全量各 51/51，TSan 11/11，263.9 万个改坏的包无崩溃，109 个文件与 MSVC 写出的逐字节相同。
- 本机 MSVC Release：无警告；全量 48/49，没过的 `cli.usage` 改好后重跑相关 31 项全过，之后没有再跑全量。

**没验证的**：libFuzzer 长跑、真断电、CLion 诊断（MCP 连不上）、GUI 编译。

## 3. 接下来的顺序

1. **加密**：已做完。以后改它，最不能出错的是：同一密钥和随机数绝不加密两种内容；标记、临时文件和恢复数据里也不能露出明文或内容指纹。
2. **特色探索**（用户 2026-12-25）：带历史的包、混用配方、流式处理、可复现证明、`roll` 种子、重压 JPEG 和 ZIP、学着分配算法，见 [v2 计划](docs/v2-plan.md)第 7 节。没有期限，一样一个 `try/` 分支，先测，好用才合进 `v2`。
   - **先做带历史的包**（用户 2026-12-25“先做带历史的包吧”）。先量三种存法的大小，再量耗时；去留、H1–H5 和 ADR-0035 都要用户定。
   - **混用配方**可以同时测。共用的记录格式已写在它的计划第 4 节。
   - 两样的第一步都只用现有命令和研究脚本，不改产品代码。上传到服务器之前仍要先问。
3. **界面**（ADR-0030 的 G4：往 v2 包添加文件时默认直接续写原包）。
4. **冻结前**：长时间模糊测试、断电测试、CLion 检查、加密的安全审查、金样本。冻结要用户单独批准。

### 3.1 两个试验分支

| | 带历史的包 | 混用配方 |
| --- | --- | --- |
| 任务、分支 | V2-F1，`try/history` | V2-F2，`try/mixed-recipes` |
| 计划 | [archive-history-r0](research/ideas/archive-history-r0.md) | [mixed-recipes-r0](research/ideas/mixed-recipes-r0.md) |
| 实验目录 | `research/experiments/<日期>-history-*` | `research/experiments/<日期>-mixed-recipes-*` |
| 脚本 | `research/scripts/history_*.py` | `research/scripts/mixed_recipes_*.py` |
| 留给它的编号 | ADR-0035；格式功能位第 1 位 | ADR-0036；映射修订 8，要功能位就用第 2 位 |
| 跑在哪 | 大小在本机低优先级，耗时在印度 | 全部在印度 |

- 编号只是预留，免得两边撞上。真正使用仍要 ADR 先获批准。功能位第 0 位已给恢复数据。
- **各用各的工作目录**：同一个目录同一时间只能在一个分支上。主目录留在 `v2`。
- **第一步都不改产品代码**。程序用 `v2` 编好的 Release，记下提交号和程序的 SHA-256。主目录里有编好的：`build/msvc-vs2026-release/cli/Release/seedarc.exe`，它编译时的产品源码与提交 `b29bbf7` 相同。
- **服务器一次只跑一个独占任务**，两边要错开。开跑前先看有没有别的任务在跑，不要停别人的。
- **共用的文件少动**：`STATUS.md` 只改自己那一行；`docs/v2-plan.md` 和本文件不要在试验分支上改，要改的写进自己的计划，合并时再统一改。
- 进度写在自己计划的末尾，加一节“进度”：做了什么、命令、结果在哪、没验证什么、下一步。
- 结果不好也照实写，照样留下。**去留由用户定**，不要自己合进 `v2`。
- 第 4、5 节的规矩两边都要守，尤其是：用户说了才提交、推送；每次上传、下载都先问；不读用户的私人文件；仓库是公开的，不能写进路径、用户名和服务器地址。
- 两样以后若都要做：历史会让一个包有很多次添加，混用会改变种子怎么表示。写第二份 ADR 的人，要先读第一份。

另外记着：

- **7-Zip 数据竞争**：修正在 `67c659b`（分支 `origin/claude/eloquent-nash-506973`），截至 2026-12-25 还没进 `main`。等它进了 `main`，随 `main` 一起合进 `v2`，再用 TSan 重跑 `foreign.archives`。
- **给种子打分、`roll` 种子**：列为 v2 计划的 F5，**可以在分支上试**；默认权重等还没定，不要直接做进产品。见[想法稿](research/ideas/seed-score-r0.md)。
- 更多算法、插件式界面、混合编码的 zip 都还没做，来源见 v2 计划和[用户思想](docs/user-vision.md)。
- v1 的包不支持恢复数据；“不重压升级成 v2”只是设想。

## 4. 用户定下的事

- **v2 只在分支 `v2` 上开发，把它当主分支**；试验用从 `v2` 分出的 `try/` 分支；v2 第一个正式版发布时才合进 `main`。`main` 的修正定期合进 `v2`。
- v1 和 `main` 归另一个会话；不要改旁边的 v1 检出目录 `..\SeedArc`。`.claude/worktrees/` 下的 worktree 也是别的会话的。
- **内容部分逐字节相同，附加部分不承诺；加密这一步不要求相同。**
- 恢复数据放在包里，不做单独文件：“单独文件其实更容易漏掉从而丢失”。
- **只有用户说了才提交、推送。** 每次上传服务器都要先问，说清传什么，一次同意只管一次。
- 用户的电脑比较忙：测试优先放服务器。本机只编 MSVC Release，低优先级，不编 GUI，除非先问过。

## 5. 不能破的约束

- **v2 必须能读 v1 的包**，`tests/golden/v1/` 的测试任何时候都不许失败。
- 格式 v1 和映射修订 4、5、6 已冻结（[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)）。改冻结的东西、开新的映射修订或格式功能，都是 C 级，先写 ADR 待批准。
- 格式 v2 还没冻结，写出的包都带实验标志。
- 同样的文件、种子和选项，不加密的包逐字节相同，换编译器和线程数也一样。
- 仓库是公开的。提交和上传前查一遍：本机路径、用户名、服务器地址、邮箱、密钥。
- 新 ADR：0035 留给带历史的包，0036 留给混用配方，别的从 0037 开始；0026–0029 留给 v1。

## 6. 干活的办法

- **本机编译和测试**：`pwsh -NoProfile -File build/run.ps1 -Log <名字> [-Target a,b] [-Tests <正则>]`，低优先级，日志在 `build/`。
- **改文字**：`build/ed.py` 的 `edit(路径, [(旧, 新)])` 要求每段旧文字只出现一次，并保留原来的换行符。`STATUS.md` 是 CRLF。
- **Linux 复核**：用 `in-long-task` skill。最近的任务包在 `build/in8/`，里面有 `task.sh`、`input/mutate.py`（随机改坏包）和 `input/pack_bytes.py`（跨编译器比对）。`build/in7/` 那次用独占模式，约 63 分钟。
  - `source.zip` 只装编译和测试需要的目录，不要整仓打包：研究记录有近 30 MB，会超过上传上限。
  - 比对哈希前先去掉 `win.txt` 里的 CR，否则每行都显示不同。
  - 服务器上的工具链目录 `20261123T123105Z-d5596074` 不要清理。
- `build/` 不进 Git，这些小工具只在这台电脑上有。
- `tests/solid_format_2_tests.cpp` 原来就没有按 clang-format 排过，不要顺手整理。
- GCC 编 Release 时，`extract.cpp`、`remove.cpp` 有几条字符串拷贝的警告，早就有；内存检查没有查出问题。
- 测恢复数据的速度要等电脑空闲：忙的时候同一项从 12 秒变成 94 秒。
