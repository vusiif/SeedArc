# SeedArc v2 交接

2026-12-28 重写，写给接手 v2 的新会话。更早的流水和各次验收细节看旧版：`git show 0d49114:HANDOFF-v2.md`。

**一句话**：`v2` 已有格式 2 的基础、分卷、恢复数据、加密、历史包、流水单和双轴，已推送。现在做的是**照片彩蛋** `egg/photos@1`：代码写完、Windows 验过、已提交在 `try/photo-egg`，**没有推送，没有合进 `v2`，Linux 和新照片还没验**。

## 1. 先做什么

1. 到 `../SeedArc-v2-name-taken`（分支 `try/photo-egg`）工作。**主目录 `SeedArc-v2` 停在旧分支 `try/axis-default`，那里的交接文档是旧的。**
2. 读 [AGENTS.md](AGENTS.md)、本文件、`STATUS.md` 的 V2-F6 和 V2-001 行、[ADR-0038](docs/decisions/0038-photo-frames.md)（第 12 节写了做过和没做的检查）。通用的坑看 [HANDOFF.md](HANDOFF.md) 第 4–6 节。
3. 核对 `docs/users_idea/` 两份原稿：按 LF 换行算 SHA-256，应为 `368ad5b9…`、`550dd2ba…`（2026-12-28 核过）。
4. 接着做第 2 节的“还没做的”。第一件是上服务器验 Linux，**上传前先问用户**。

## 2. 照片彩蛋（V2-F6）

**来历**：重压 JPEG 和 ZIP 测了三段，通用档位都没过线。用户改成彩蛋：用户自己选，程序可以提醒，先做照片。[设计稿](research/ideas/photo-egg-r0.md)的 E1–E6 按建议，还原内存上限用户定为 512 MiB，ADR-0038 用户 2026-12-28 批准。冻结格式 2 时再定去留。

**做好的**：

- 映射修订 9（种子 = 修订 7 的种子 + 1,191,552，配方末尾 `/jpeg`）、编解码器 3、保留组 `0xfe`。只用于格式 2。
- 适配层 `core/codec/jpeg.*`；库在 `third_party/brunsli`（带补丁）和 `third_party/brotli`。
- 命令行：`--recipe egg/photos@1`、`egg --list [--json]`、照片多时的提醒（`cli/eggs.*`）。
- 测试：`codec.jpeg`、`solid.photos`、`fuzz.replay.jpeg`，`cli.format_2` 里也有。

**验过的（Windows）**：含界面全套 70/70；五档 × 两种格式与改动前逐字节相同；旧种子逐个核对不变；三种编译器结果相同；照片码流模糊测试 8 分钟（硬上限 1 GiB）没有发现问题。

**还没做的，依次**：

1. **Linux**（us2 或 rocky9）：GCC 14 全套、ASan + UBSan；重点是 `codec.jpeg` 的期望值（`tests/jpeg/expected.inc`）和 Windows 打的包是否逐字节相同。不同就换掉 `log2`，见 ADR 第 6 节。
2. **长时间模糊测试**：`jpeg`、`solid`、`recipe`，进程内存上限 1 GiB。
3. **印度验收**：至少 100 张没见过的照片，要有普通手机拍的，不能用丙段那 34 张。线写死在设计稿第 8 节，不能改：比 `medium` 小 15% 以上，单线程还原 5 MB/s 以上，还原错、崩溃 0 次。来源、下载、上传都要先问。
4. 问用户合不合进 `v2`、推不推送。

**批准稿之外加的**（已告诉用户）：图像结构段不超过 128 KiB、标记不超过 16,384 个；Brotli 内存不足时报错；`compress` 没有 `--json`，所以提醒只有文字；`smallest`、续写、合并时不提醒。

**远端没清理**：印度任务 `20261228T063806Z-08161541` 已取回核对，丙段的照片还在上面，清理会删掉照片，先问用户。回执在本工作目录的 `.long-tasks/`。更早失败的一次是 `20261228T062911Z-bce67f24`。

## 3. 分支

| 分支 | 工作目录 | 状态 |
| --- | --- | --- |
| `v2` | 没有检出 | `0d49114`，与 `origin/v2` 相同 |
| `try/photo-egg` | `../SeedArc-v2-name-taken` | 从 `0d49114` 开；代码 `205b55f`，研究记录 `61a5970`；只在本地 |
| `try/axis-default` | 主目录 | `84157dd`，已合进 `v2`，没有新东西 |
| `try/mcp` | `../SeedArc-v2-mcp` | `4ea137d`，MCP 第一版，验收过，没有合并 |
| `try/mixed-recipes` | `../SeedArc-v2-mixed-recipes` | `201f61d`，混用配方的数据，没有合并 |

其余 `try/*` 都已合进 `v2`。

- `v2` 没有检出，合并用 `git commit-tree` 加 `git update-ref`，或另开工作目录。
- 主目录里没跟踪的 `handoff-kindprobe.md` 不要提交。
- `.claude/worktrees/` 和旁边的 v1 目录 `../SeedArc` 属于别的会话，不要动。
- 文档快照另存在私有仓库 `vusiif/project-docs` 的 `SeedArc-v2/`，不自动同步。

## 4. 其余待办

| 事项 | 现状 |
| --- | --- |
| ZIP 彩蛋 | 还没设计。分段处理只有事后探索的数据（约 11.8%），要先用新数据验证 |
| 自定义档位（F8） | 用户 2026-12-28 提出，待谈设计，见 [v2 计划](docs/v2-plan.md) 7.2 |
| 混用配方（F2） | **搁置，不是放弃**（用户：“先不要一棒子打死”）。F6 已测完，可以用留下的数据重算，把非固实也算进去。ADR-0036 和修订 8 给它留着 |
| MCP | 合不合并由用户定，见 `try/mcp` |
| 界面 | **攒到最后一起做，不要逐个功能加。** 还缺：历史包、流水单、`--block`、自定义档位、彩蛋和提醒 |
| KindProbe `seedarc-r2.1.0` | 已验收，还没接入；接入要开新修订 |
| 按类学各档比例 | [计划](research/ideas/size-by-class-r0.md)已写，没开始 |
| 历史包抢救 | 只剩帧前文件表时认不出是历史包，按普通包处理。改不改由用户定 |
| `ShrinkDecoder.cpp:123` | 没对齐的读取，x86 上结果正确；`foreign` 模糊测试还会因它停 |
| 7-Zip 补丁 0009 | 报不报给上游，用户没定 |
| 7-Zip 数据竞争 | 修正 `67c659b` 2026-12-25 时还没进 `main`；进了再合进 `v2`，用 TSan 重跑 `foreign.archives` |
| 恢复数据的默认比例 | 没定 |
| `solid.recovery` 偶发失败 | 只见过一次，测试删自己的输出时文件被占用，判断不是产品问题 |
| Linux 发布前 | SELinux 还没处理 |
| 冻结格式 2 | 之前要做长时间模糊测试、断电测试、CLion 检查、加密安全审查、金样本，定照片彩蛋的去留，再由用户单独批准 |

## 5. 用户定下的事

- **只有用户说了才提交、推送。** 合进 `v2` 也由用户定。
- **每次上传服务器都要先问，说清传什么；一次同意只管一次。** 下载、安装也先问。
- **本机跑编解码、坏输入、模糊测试前，必须设真正的内存硬上限**：`python -B build/capped.py <MiB> <程序绝对路径> <参数…>`，上限不能填得等于没有。
- 用户的电脑忙：测试优先放服务器；本机低优先级、少开并行。计时只用印度，长时间占满它的 CPU 前先问。
- `v2` 当主分支用，试验用 `try/` 分支，第一个正式版发布时才合进 `main`。没有期限，好用才加。
- 五个档位是官方标准种子，不能动。新功能先讨论，弄清输入从哪里来，先看 v1 怎么做。
- 恢复数据放在包里，不做单独文件。
- 服务器地址不写进任何文件或聊天；`vps-us1` 完全不许碰；jp1 只传文件，不跑任务。

## 6. 不能破的约束

- **v2 必须能读 v1 的包**，`tests/golden/v1/` 不许失败。
- 格式 v1 和映射修订 4、5、6 已冻结。改冻结的东西、开新修订或格式功能都是 C 级，先写 ADR 待批准。下一个 ADR 从 0039 开始；0026–0029 留给 v1。
- 格式 2 未冻结。不加密的包，同样的文件、种子和选项写出来逐字节相同，与编译器和线程数无关。
- 升级 Brunsli 或 Brotli、改它们的补丁、改照片的内存公式，都要开新修订。
- 加密：同一密钥和随机数绝不加密两种内容；标记、临时文件和恢复数据里不能露出明文或内容指纹。
- 功能位：第 0 位恢复数据，第 1 位历史，第 2 位留给混用。
- 留出集（`holdout-*`、`g5-holdout-*`）没有用户的决定不能碰。
- 仓库是公开的。提交和上传前查隐私：在本目录运行 `python -B ../SeedArc-v2/build/privcheck.py`。

## 7. 干活的办法

- **本目录编译和测试**（脚本不进 Git）：
  - `pwsh -NoProfile -File build/check.ps1 gui [目标,目标]` 编译；`check.ps1 test-gui [正则]` 测试，全套约 6 分钟；`check.ps1 format` 查格式。
  - 跑照片测试时外面套 `build/capped.py 4096`。它报的峰值不包括自己另设了上限的测试程序。
- 新工作目录编译时，依赖库借主目录的 `build/msvc-vs2026-release/vcpkg_installed`。
- **换行**：`STATUS.md` 是 CRLF，改文字要保留换行符；可用主目录 `build/ed.py` 的 `edit(路径, [(旧, 新)])`。
- **服务器**：先读 `remote-servers` 和 `long-task` skill。工具链目录 `20261123T123105Z-d5596074` 不要清理。ASan 要设 `allocator_may_return_null=1`；编译警告要自己看，任务退出码不管它。
- 照片的来源和下载脚本：[数据集说明](research/datasets/commons-jpeg-r0.md)、`research/scripts/repack_photos.py`。维基限流：不超过 25 Mbps，并发不超过 2，429 时按 `Retry-After` 等。
- **agy**：先读 `agy-delegate` skill。同一目录同时只能有一个在写；它读到的内容会发给 Google；上传服务器不交给它；验收自己跑。
- 多行脚本传给 ssh、WSL 前读 `shell-traps`；超时按 `soft-timeout`。
- `tests/solid_format_2_tests.cpp` 和第三方源码不要排格式。
- CLion 的 MCP 一直连不上，IDE 检查没有做过。WSL 2026-12-28 起不来，可以再试。
- `build/`、`research/local/`、`.long-tasks/` 都不进 Git，只在这台电脑上有。
