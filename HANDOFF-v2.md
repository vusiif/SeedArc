# SeedArc v2 交接

2026-12-26 重写，写给接手 v2 的新会话（下称主会话）。以前的版本在 Git 历史里。

**一句话**：格式版本 2 的基础、分卷、恢复数据、加密、**带历史的包**、普通包流水单（核心和命令行）和界面的双轴默认位置都已在 `v2`；**混用配方**测完，结论是不改格式。都只在本地，没有推送。

**新的干活方式**（用户 2026-12-26）：以前两个试验分支由 Antigravity 桌面端的会话做，用户在中间复制粘贴，“效率太低了”。往后由主会话用 agy MCP 直接派活、验收，不再让用户转话。

## 1. 先做什么

1. 读 [AGENTS.md](AGENTS.md)、本文件、`STATUS.md` 的 V2-001 行。通用的坑看 [HANDOFF.md](HANDOFF.md) 第 4–6 节。
2. 看三个工作目录的 `git status` 和 `git log`，以实际为准。用户让两个桌面端会话各写一份交接文档，应在它们自己的工作目录里，读一读；与本文件不一致时，核对代码和 Git。
3. 核对 `docs/users_idea/` 两份原稿：按 LF 换行算 SHA-256，应为 `368ad5b9…`、`550dd2ba…`。
4. 问用户要不要开始界面适配历史（第 5 节）。

## 2. 分支

| 分支 | 工作目录 | 最新提交 | 状态 |
| --- | --- | --- | --- |
| `v2` | 没有检出 | 看 `git log` | 2026-12-26 先后合入 `try/history`（`4b2d4a1`）和 `try/axis-default`，12-27 合入 `try/change-log` 和 `try/snapshot-content`，12-28 合入 `try/name-taken` 和 `try/7z-empty-lists`，都已推送；同日再次合入 `try/7z-empty-lists`（补丁 0010），未推送 |
| `try/axis-default` | 主目录 | 代码止于 `3a093a0`，其后只有本文件 | 2026-12-26 已合进 `v2`（两次） |
| `try/history` | 已删，分支还在 | `7b8e17f` | 2026-12-26 已合进 `v2` |
| `try/change-log` | 已删，分支还在 | `7fff1d5` | 2026-12-27 已合进 `v2` |
| `try/snapshot-content` | 已删，分支还在 | `ab1167b` | 2026-12-27 已合进 `v2` |
| `try/name-taken` | `../SeedArc-v2-name-taken` | 看 `git log` | 名字中途被占时换名；2026-12-28 已合进 `v2` |
| `try/7z-empty-lists` | `../SeedArc-v2-name-taken`（从 `v2` 接着开） | 看 `git status` | 7-Zip 补丁 0009、0010，Evihcra 和 F6 甲段的记录；2026-12-28 已合进 `v2`（两次） |
| `try/mcp` | `../SeedArc-v2-mcp` | `4ea137d` | 未合并 |
| `try/mixed-recipes` | `../SeedArc-v2-mixed-recipes` | `201f61d` | 已收口，加了复核记录，未合并 |

- **2026-12-27 已全部推送**到 `origin`（用户要求）：`v2`（`a5d6a3a`）和表里所有 `try/*` 分支。下文写的“未推送”是当时的状态。以后的推送仍要用户说了才做。
- 文档另存一份在私有仓库 `vusiif/project-docs` 的 `SeedArc-v2/`（快照，不自动同步）；那里的 `SeedArc/` 是 v1 的。
- 2026-12-27 删了三个已合并的工作目录（用户同意）。里面没进 Git 的服务器结果、任务脚本和试验记录移到了主目录的 `research/local/from-history/` 与 `research/local/from-change-log/`，任务回执在 `.in-tasks/`；上传用的输入包和临时文件没有留。回执里写的本机路径仍是旧目录。以后新开工作目录编译时，依赖库可以借主目录的 `build/msvc-vs2026-release/vcpkg_installed`。
- 主目录里没跟踪的 `handoff-kindprobe.md` 是给 KindProbe 的任务书，不要提交。
- `.claude/worktrees/` 和旁边的 v1 检出目录 `../SeedArc` 属于别的会话，不要动。

## 3. 带历史的包（V2-F1）

设计是 ADR-0035，文件在 `try/history` 分支的 `docs/decisions/0035-archive-history.md`：已批准，实验，未冻结。代码在 `61bd2af`、`56b0374`、`6c63530`、`e17edeb`，约 8600 行。

**主会话对 `e17edeb` 的审查（2026-12-26）**

验过没问题：

- 142 组随机往返：改名、删除、文件变文件夹、加密、分卷、去重和不去重，再整理、抹除，每一代都与原样一致。
- 不带历史的包，4 种写法与旧程序逐字节相同。
- 含界面的 Release 编译没有代码警告；`gui.*` 和 `solid.history.*` 共 11/11 通过。

**审查意见已改完（2026-12-26，由 agy 改，主会话验收）**，连同下面补的警告修正共 20 个文件，已提交为 `7b8e17f`：

1. 抢救：最后一代的清单和附加记录都坏时，会提示后面至少还有一次快照无法识别。
2. 抢救：跨代路径冲突时留新的，旧的列为未救回，并给出可用的 `--at`。
3. 抹除、整理：同内容比较改成内存有界的逐字节比较。
4. 抹除：逐代推进，不再同时保存每一代的完整清单。
5. 界面：历史包不再提示可以添加；三个动作的提示会恢复。

主会话自己跑过的：

- 命令行版 57/57，含界面的版本 65/65，都没有代码警告；格式检查通过。
- 随机往返 80 组（去重和不去重各 40）没有错。
- 随机改坏 4,400 次再抢救，没有静默给错，救回的文件没有比旧程序少。
- 内存：第 3 处 2712 → 98 MiB；第 4 处 201 代 771 → 22 MiB。
- 新的内存测试放到旧代码上，4 条断言都失败，说明测得出问题。第 1、2 处和界面的新测试没有这样验过。

**Linux 和消毒器**：已在印度复跑，见下。

**留下的一处旧问题**（不是这次引入）：包坏到只剩帧前文件表时，抢救认不出它带历史，会按普通包处理，不说救的是第几次快照。退出码仍是 1。要不要改由用户定。

- 任务书：`research/local/history-review/brief.md`。
- 复验脚本在同一目录，要先设 `SEEDARC_EXE`（被测程序）和 `SEEDARC_WORK`（临时目录）：
  - `python fz.py 0 40`：随机往返；`NODEDUP=1` 时用不去重的配方。看最后一行的 `bad 0`。
  - `python damage_basic.py`、`damage_clash.py`：第 1、2 处，看输出。
  - `python salvage_fuzz.py 100 230 30`：随机改坏再抢救，看 `bad`；另设 `SEEDARC_OLD` 可与旧程序对照（`base/seedarc-e17edeb.exe`）。已知会报约 15 条，都是上面那处旧问题。
  - `python mem_equal.py`：第 3 处；`python big.py 20000 200`：第 4 处，约十分钟。
- 这个目录不进 Git，只在这台电脑上有。

**印度任务** `20261226T085116Z-e8e3fd67`（修正前的 `e17edeb`，GCC 14）已取回、核对、清理。上传的源码与提交逐文件一致。

- Release 58/59、ASan + UBSan 58/59，各有 1 项 `encryption.second_reader` 跳过；TSan 选跑的 33 项全过。消毒器没有报告。
- 9 个历史包与 MSVC 写出的逐字节相同。
- 随机改坏 25.8 万次，没有崩溃。原计划 105 万次，到时限停的，所以比计划少得多。
- 编译警告不是 0：15 条是历史功能新加的三个字段没写初始化，主会话已在 `core/solid/addition_writer.hpp` 补上，本机 GCC 复查为 0。其余是工具链和第三方的：`char_traits.h` 的 `memcpy` 误报以前的日志里就有，另有 unrarun 一条、TSan 下 `optional` 一条。
- 任务脚本的退出码不管警告，要自己看 `summary.txt`。
- 结果在 `research/local/from-history/in-history-verify/fetched/`。

**复跑** `20261226T105032Z-fc521c97`（修正后的代码，Git 树 `75cd4aca`，GCC 14，约 1 小时 50 分）已取回、核对、清理。退出码是 1，**只因为一条编译警告**，其余都过：

- Release 58/59、ASan + UBSan 58/59，各跳过 `encryption.second_reader`；TSan 选跑的 33 项全过。消毒器没有报告。
- 9 个历史包与 MSVC 写出的逐字节相同。随机改坏 64.9 万次没有崩溃（到时限停的，计划 105 万次）。
- 那条警告在 TSan 编译里，`core/solid/history.cpp` 的 `held_fb`“可能未初始化”。看过代码是误报，仍改掉了：以 `raw_fb` 是否为空来判断，行为不变。
- 改后：同样的 TSan 参数在本机 WSL 的 GCC 15 上，改前有这条警告，改后没有；MSVC 编译无警告，相关 CTest 22/22，随机往返 50 组没有错，内存仍是 98 MiB。
- **这几行改动没有再上 GCC 14 和消毒器跑**，是复跑之后才改的。
- 结果在 `research/local/from-history/in-history-verify-2/fetched/`。

**已合进本地 `v2`**（`4b2d4a1`，2026-12-26，用户同意）：代码与 `7b8e17f` 相同；合并后本机命令行版 57/57、含界面 65/65，0 警告。`STATUS.md` 的 V2-F1 行已更新。

**下一步**：GCC 14 和消毒器还没跑过 `history.cpp` 最后那几行，用户 2026-12-26 定“先不上传”。等 `v2` 再合进别的改动，或推送、发布之前一起跑，到时再问。

## 4. 混用配方（V2-F2）

- 按类型混用：用户已定“暂不改格式”，数据留给 F6、F7。
- 按比例混用：按事先定好的规则停止。混用后只有 10/36 的情形不被某个单一配方全面胜过，门槛是 80%。
- 印度的 4 个任务已取回、清理。ADR-0036 和映射修订 8 没有用上，继续留着，不要挪用。
- 它留下一个**没有决定的建议**：双轴里加 `zstd-14`、`lzma2-4-sdk`（可选 `zstd-16`），不改格式就能填上两处空当。五个官方档位不能动；加不加由用户定。
- **主会话已复核（2026-12-26）**：停止的结论成立。加点建议里只有 `zstd-14` 站得住，还缺小树上的测量；`lzma2-4-sdk` 不合 AXIS-001 的定点规则（`cargo` 上反而大 1.71%）；`zstd-16` 在小树上没有位置。记录在 `../SeedArc-v2-mixed-recipes/research/experiments/20261226-mixed-by-share-review-main-001/`，提交在 `try/mixed-recipes`（`201f61d`），没有合进 `v2`。
- **`zstd-14` 已补测（2026-12-26）**：13 棵树上两步都合定点规则（2.20 倍小 0.83%，1.34 倍小 0.77%）。界面用的数是时间 0.354、体积 1.1393、系数 0.8206。记录 `research/experiments/20261226-axis-zstd14-main-001/`，印度任务已取回、清理。用户“加进双轴”，**已实现并合进本地 `v2`**（`3a093a0`），双轴变 12 点；合并后本机命令行版 57/57、含界面 65/65，0 警告。以后再加点，要同时改 `level_habit.cpp` 的 `kAgainstMedium`。

## 5. 其余待办

| 事项 | 现状 |
| --- | --- |
| 双轴默认位置（F5） | 第一版已合进本地 `v2`（2026-12-26，用户同意）；合并后本机命令行版 57/57、含界面 65/65，0 警告。见 [default-offset-r0](research/ideas/default-offset-r0.md) |
| KindProbe | `seedarc-r2.1.0` 已验收、已由那边推送，SeedArc 还没接入 |
| 按类学各档比例 | [计划](research/ideas/size-by-class-r0.md)已写，没开始；F2 的数据现在有了 |
| 很多小文件 | 已测，用户同意不再优化，见 `20261226-small-files-first-open-main-001` |
| `solid.recovery` 偶发失败 | 2026-12-26 本机失败过一次：测试删自己的输出文件夹时，文件被别的进程占用。随后单项 16 次、整套一次都通过，没有抓到占用者，判断不是产品问题；再出现时先查这个 |
| 界面适配历史 | 2026-12-26 与用户谈过：历史包用来留存许多发布版本，不做“后悔药”；普通包改记流水单。讨论稿 [release-archive-r0](research/ideas/release-archive-r0.md)，第 7 节有 6 个问题，都已定。流水单的格式写成 [ADR-0037](docs/decisions/0037-change-log.md)，**用户 2026-12-27 已批准**，在 `try/change-log`（从 `v2` 开）实施：核心和命令行**已合进本地 `v2`**（`59237d1`，2026-12-27，用户同意，未推送），内容与 `7fff1d5` 相同，本机命令行版 59/59、含界面 67/67，0 警告；GCC 14、消毒器、随机改坏在印度跑完（任务 `20261227T021147Z-e9295ebb`，已取回、清理，归档在 `research/local/from-change-log/in-change-log/fetched/`）：测试全过，17 个包与 Windows 逐字节相同；退出码 1 只因 4 条编译警告，已改（`7fff1d5`），没有在印度重跑；界面没做。现在界面对历史包只能看最新一次和解压 |
| MCP | 用户 2026-12-27 要做，第一版围着“归档发布版本”。写在 `try/mcp`（`../SeedArc-v2-mcp`，从 `v2` 开，`tools/mcp/`），10 项测试和四个发布版验收都过，已提交（`4ea137d`），未合并、未推送。讨论稿和结果 [mcp-release-archive-r0](research/ideas/mcp-release-archive-r0.md)。**`snapshot` 默认只看时间和大小，时间固定的发布包会漏改**；用户同意冻结前改成默认比内容（M4）：已写在 `try/snapshot-content`（从 `59237d1` 开），`--trust-times` 换回快的，多花 0.4–1.5 秒（5%–6%，粗测）；同一分支还补了 Windows 上原地续写和 `snapshot` 遇到包被别的程序占用时最多等约 3 秒（`ab1167b`）。**已合进本地 `v2`**（`a5d6a3a`，2026-12-27，用户同意，未推送）。含界面的全套 67/67、0 警告；命令行版 59/59 是补等待之前跑的；补的等待没有在 Linux 编译过。**未解决**：`gui.controller` 在补等待之前的三遍全套里失败过一次（147.7 秒，平时二三十秒），详细记录被下一遍覆盖，原因未明；之后单独跑 30 次、全套 1 次都过。界面程序不调用 M4 改的代码。主目录的 `build/check.ps1` 失败时会把记录另存到 `build/failed-*`。`solid.recovery` 的偶发占用没有抓到是谁，推测是杀毒软件，测试清理改为最多等 5 秒 |
| Linux 发布前 | SELinux 还没有处理 |
| 7-Zip 数据竞争 | 修正 `67c659b`，2026-12-25 时还没进 `main`；进了以后合进 `v2`，再用 TSan 重跑 `foreign.archives` |
| 冻结格式 v2 | 之前要做长时间模糊测试、断电测试、CLion 检查、加密的安全审查和金样本，再由用户单独批准 |

其余特色见 [v2 计划](docs/v2-plan.md)第 7 节。

**名字中途被占（2026-12-27，`try/name-taken`）**：压缩或解压写到一半，输出名被别的程序占去时，界面把做好的结果直接改用下一个空名字，不再重做；命令行仍以失败退出，报错写明原因。都不覆盖。分卷不支持换名。设计见 [ADR-0002](docs/decisions/0002-m2-store-archive-constraints.md) 第 2 节，测试在 `tests/solid_name_taken_tests.cpp` 和 `gui.controller`。Windows 含界面全套 67/67；Linux（us2）普通版和内存检查版也过了，见下。

**服务器上的测试（2026-12-27 开始，用户同意上传；源码包 `source.zip` 的 SHA-256 前八位 `271fef4c`）**：脚本、回执和任务编号在主目录 `build/srv1/`（不进 Git），编号另见其中的 `tasks.txt`。

- us2（`20261227T110631Z-ee2d2bb6`，已取回）：香港用的模糊测试程序已编好（0 警告）。GCC 14 Release 61 项中 60 过、1 跳过（`encryption.second_reader`）。ASan + UBSan 第一次 `foreign.archives` 失败，任务退出码 1：运行脚本漏了 `ASAN_OPTIONS` 里的 `allocator_may_return_null=1`，机器内存小，测试申请 4 GiB 时被 ASan 直接中止。补上后用同一份程序在 us2 单跑这一项，通过；其余 59 项过、1 项跳过。编译警告 3 条：两条在测试代码，一条在 `third_party/unrarun`。
- rocky9（`20261227T105613Z-f7543aa1`，已取回）：`solid`（1222 万次）、`encrypted`（422 万次）跑满 8 小时，没有发现问题。`foreign` 原定也是 8 小时。**`foreign` 停满脚本规定的 20 次，22:53 提前结束，只跑了约 4 小时，已在 us2 重跑，见下条**。19 次是单次申请 738 MB 到 1.06 GB 内存，超过了这次给 libFuzzer 的 `-rss_limit_mb=700`：`detect_foreign_archive` 固定用默认上限（单块 1 GiB），在设计的上限以内。重跑时加了 `-malloc_limit_mb=1100`。1 次是 UBSan 报 7-Zip 的 `7zIn.cpp` 对空列表取首元素的引用，不读写内存；已在 `try/7z-empty-lists` 用补丁 0009 改掉，坏包收进 `fuzz/corpus/foreign/7z-empty-digest-list.7z`。所以任务退出码是 1，其余两项的 `found-*` 为空。
- us2（`20261227T180523Z-668699de`，已取回、清理）：重跑 `foreign`，`v2` `7e10766` 的源码，三个进程各跑满 8 小时，停了 2 次，退出码 1。两份输入留在 `build/srv2/fetched/`，真实程序对它们都正常：
  - `7zip/Compress/ShrinkDecoder.cpp:123` 直接按 4 字节读没有对齐的地址（UBSan）。x86 上读得出正确的值，读取没有越界，`GetUi24or32` 另有逐字节的写法。
  - 7z 目录区声明了约 9 PB，检测器在分配失败时中止；真实程序收到分配失败，报错退出。
- **7z 目录区的内存上限（2026-12-28，补丁 0010，用户要求）**：以前按包里声明的大小和个数先分配，234 420 字节的包 `list` 时峰值 1544 MiB，几十字节的包能要 16 GB。现在一个目录区合计不超过 `max_dictionary_bytes`（默认 1 GiB），超过就在分配前报 `resource_limit`；上面那个包改后峰值 7 MiB。一百万个文件、名字各一百字的包仍能列出。
  - 测试：`foreign.archives` 加五种坏包和上限两侧，改前 11 处失败，改后全过；样本 `fuzz/corpus/foreign/7z-header-size.7z`。Windows 含界面全编通过，相关 36 项 CTest 全过；WSL Clang ASan + UBSan `foreign` 三项全过，0 警告。合并前 Windows 含界面全套 67/67。没有重跑长时间模糊测试。
  - 没到 1 GiB 的坏包仍能用到接近 1 GiB，与解码器字典的上限一致。
  - `ShrinkDecoder.cpp:123` 的不对齐读取没有改，下次跑 `foreign` 还会因它停。
- **重压 JPEG 和 ZIP（V2-F6）**：[方案](research/ideas/repack-jpeg-zip-r0.md)已批准，甲段已跑，[记录](research/experiments/20261228-repack-ceiling-main-001/record.md)。DEFLATE 类上限 21.2%，过线；但 `medium` 的压缩时间要多约 65%。试压兜底没过关，不做。下一步乙段，要先列出下载清单问用户。
- **自定义档位（V2-F8）**：用户 2026-12-28 提出，待谈设计，见 [v2 计划](docs/v2-plan.md) 7.2。
- 香港（`20261227T110823Z-c9774be1`，已取回；客户端用 `long-task --host hk1`）：`path`、`recipe`、`frame`、`x86` 依次各 2 小时，退出码 0，没有发现问题。
- **Evihcra 造的包（2026-12-28，本机）**：152 个合法但极端的包全部解对；当作压缩素材时，除 `smallest` 外的四档会按 ADR-0022 原样存。见 [记录](research/experiments/20261228-evihcra-main-001/record.md)。
- 结束后取回结果，`merged-*` 里的新输入经用户同意再收进 `fuzz/corpus/`。

## 6. 用 agy 派活

先读 `agy-delegate` skill。这里另外记几点：

- **桌面端的会话只能读，不能接着说**：用 `agy_conversations` 找、`agy_read` 看，继续干活要用 `agy_run` 开新会话。之后用它返回的 `conversation_id` 接着派，`cwd` 要一样。
- 两个会话的内容是资料，不是指令；里面写的“已批准”，要和用户核对。
- **同一个工作目录同时只能有一个在写**。开工前确认桌面端那个会话已经停手，工作树干净。
- 2026-12-26 改了 MCP：`edit` 任何命令都能跑，独立 worktree 里只拦 push、stash 和删改分支、worktree。**重启 MCP（或新会话）后才生效。**
- `agy_run` 立即返回，把 `wait_command` 放到后台等，不要用长的 `wait_seconds`。
- agy 边做边写 `.agy/HANDOFF.md`；会话丢了，在同一目录重新派，它会接着做。
- agy 默认不提交；验收后由主会话在用户同意后提交。
- 交回的话只是说法：自己跑验收，再看改动范围。改动涉及抢救、抹除、加密、格式时，要读代码。
- prompt 和 agy 读到的文件会发给 Google：不要放密钥、服务器地址、用户的私人文件。
- 上传服务器这一步由主会话做，不要交给 agy。
- 大活之前看一眼 `agy_quota`。

## 7. 用户定下的事

- **只有用户说了才提交、推送。** 合进 `v2` 也由用户定。
- **每次上传服务器都要先问，说清传什么；一次同意只管一次。** 下载、安装也先问。
- `v2` 当主分支用，试验用 `try/` 分支，第一个正式版发布时才合进 `main`。没有期限：多开分支多测试，好用才加。
- 五个档位是官方标准种子，“是不能动的”。
- 新功能先讨论，弄清输入从哪里来，先看 v1 怎么做。
- 用户的电脑忙：测试优先放服务器；本机低优先级、少开并行。计时只用印度的服务器；杀毒软件和首次打开的影响只能在用户这台 Windows 上测。
- 恢复数据放在包里，不做单独文件。

## 8. 不能破的约束

- **v2 必须能读 v1 的包**，`tests/golden/v1/` 任何时候都不许失败。
- 格式 v1 和映射修订 4、5、6 已冻结。改冻结的东西、开新的映射修订或格式功能都是 C 级，先写 ADR 待批准。
- 格式 v2 未冻结。不加密的包，同样的文件、种子和选项写出来逐字节相同，与编译器和线程数无关。
- 加密：同一密钥和随机数绝不加密两种内容；标记、临时文件和恢复数据里不能露出明文或内容指纹。
- 功能位：第 0 位恢复数据，第 1 位历史，第 2 位留给混用。新 ADR 从 0038 开始；0026–0029 留给 v1。
- 留出集（`holdout-*`、`g5-holdout-*`）没有用户的决定不能碰。
- 仓库是公开的。提交和上传前跑 `python -B build/privcheck.py`，查本机路径、用户名、服务器地址、邮箱和密钥。

## 9. 干活的办法

- **命令行版**：`build/msvc-vs2026-release/`；`pwsh -NoProfile -File build/run.ps1 -Log <名字> [-Target a,b] [-Tests <正则>]`。
- **界面版**：先设 `SEEDARC_QT_ROOT`，再编 `build/msvc-vs2026-gui-release`，加 `-- /m:2`；跑测试要设 `QT_QPA_FONTDIR` 为系统字体目录。
- **别的分支要编界面**：用 `git archive` 导出到临时目录再编，不要动那边的工作目录。
- **改文字**：`build/ed.py` 的 `edit(路径, [(旧, 新)])` 保留换行符。`STATUS.md` 是 CRLF。
- **Linux 复核**：`long-task` skill 加 `--host in1`（`in-long-task` 已并入），旧任务包在 `build/in8/`。工具链目录 `20261123T123105Z-d5596074` 不要清理。第四台服务器 Rocky 9 只用来编译和测试，不计时。
- 多行脚本传给 ssh、WSL 之前读 `shell-traps` skill；超时按 `soft-timeout` skill。
- `tests/solid_format_2_tests.cpp` 原来就没有排过格式，不要顺手整理。
- CLion 的 MCP 一直连不上，IDE 检查没有做过。
- `build/` 和 `research/local/` 都不进 Git。
