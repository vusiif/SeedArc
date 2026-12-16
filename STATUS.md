# SeedArc 当前状态与协作交接

更新日期：2026-12-15。此文件是当前进度入口；[开发计划](docs/development-plan.md) 保存长期路线，[research](research/README.md) 保存研究证据。

接续阅读：[HANDOFF.md](HANDOFF.md)（2026-12-15 交接快照，写于 GUI-002 合并 `3a6af08` 之后；非独立进度台账，当前状态仍以本文件为准）。

用户思想统一阅读入口：[用户思想汇总](docs/user-vision.md)（2026-11-25，保留原稿及测试后方向演变，最新明确意见优先）。本次原稿两份SHA与已读快照一致；新增汇总采用联合取舍、用户选择、追加/单文件提取并列及中文支持要求，早期位宽、搜索、外置Seed和加密设想保留其候选/修正边界。仅整理文档，没有新增实验或独立审计DEV-023结果。

## 会话交接（2026-12-15）

主 Agent 会话结束，服务器移交新会话，详见 [HANDOFF.md](HANDOFF.md)。要点：印度 ops-headroom 第一轮 `20261215T044331Z-0978ab38` 正在运行（[记录](research/experiments/20261215-ops-headroom-main-001/record.md)），结束后先征得下载同意再取回分析；us2、hk1 空闲；有一批文档改动未提交（清单在 HANDOFF）。原"暂停待办"第 1–3 项已全部完成，其余事项转入 HANDOFF 的"额度重置后再做"。用户 2026-12-15 要求把离线参数搜索 / 学习式选种实验列入计划：已写进 [开发计划 M6](docs/development-plan.md) 和 HANDOFF 第 4 项，ops-headroom 是它的第一轮，第二轮取决于第一轮的余量判定。随后用户把这条研究线连同印度当前任务分给另一个 Agent（任务表 DEV-071，交接见 [HANDOFF-param-search.md](HANDOFF-param-search.md)）。

**从包里删除文件：ADR 草案（2026-12-15，主 Agent）**：用户问"有没有做删除从压缩包里面某一个文件"，答复：没有。用户要求起草 ADR：[ADR-0021](docs/decisions/0021-remove-files.md)，删除 = 写成新包，不改格式、不改映射（B 级）。**用户逐项决定，已接受**：D1 按代重建（不涉及的代原样复制，涉及的代用自己的配方重打剩下的文件，全删的代去掉）；D2 **删空的上级目录记成空目录**（非推荐项，只记最深一层，规则写在 ADR）；D3 命令 `remove`，带只读预检；D4 删完为空拒绝（用户先选"写空包"，得知格式 v1 读取端拒绝空包、要改冻结格式后改选拒绝）；D5 重建的代只用自己的配方。未实现，没有写产品代码，没有提交。

**交接（2026-12-16，主 Agent / Claude，额度不足）**：用户"把交接文档还有其他的文档都写详细一点，我们额度不够了，我要用其他agent接着开发"。新 Agent 从 [HANDOFF.md](HANDOFF.md) 开始读。要点：DEV-072 已提交推送（`0016c81`）；下一步建议 DEV-073（KindProbe 接入前的按格式测量，[想法稿](research/ideas/kindprobe-store-r0.md)），再写接入 ADR；ADR-0021（删除文件）已接受未实现；DEV-071 搜索线已在分支 `param-search` 上收尾（结论不改五档，本行下方任务表里 DEV-071 的状态以该分支为准），三台服务器空闲，合并与否等用户决定。

**KindProbe 只读匹配器（2026-12-16，主 Agent / Claude，任务表 DEV-072）**：用户"先只做纯只读匹配器：按 third_party/README.md 导入 seedarc-r2、写出 C++23 匹配器并跑通 1,386 条向量测试即可，暂不改 tiers.cpp / pack_tree 默认打包行为"，且 vps-in1、vps-us2 正被 Route A 占用、不得动用。已做：`third_party/kindprobe/` 原样导入标签 `seedarc-r2`（提交 `5870973`）的 7 个文件并写 [UPSTREAM.md](third_party/kindprobe/UPSTREAM.md)；`core/kind/`（严格 JSON 读取器 + 按 CHECKS.md 独立实现的 20 个检查）与公共头 `seedarc/kind_probe.hpp`（命名空间 `seedarc::experimental::kind`）；`rules.json` 配置时校验 SHA256 后编进 libseedarc；CTest `kind.vectors`。**实测**：本机 MSVC（VS 2026）Release 0 警告、1386/1386；WSL GCC 15.2 Release 0 警告、1386/1386；WSL Clang ASan+UBSan 1386/1386 无报告（WSL 用 `origin/main` 的分离 worktree `~/kind-check` 叠加未提交文件）。导入时发现 rules.json 有两条无匹配条件、只靠检查的规则（pdf-header-scan、text-utf8），解析器已允许（但无条件又无检查的规则仍拒绝）。未做：未接入打包，`tiers.cpp`、`pack_tree` 未改；未跑全量 CTest、未跑 CLion 诊断、未做 fuzz；未提交。`docs/users_idea/` 两份原稿哈希未变（`368ad5b9…`、`550dd2ba…`）。

## 当前基线

- **smallest 更小：方向收窄（2026-12-13，主 Agent / Claude）**：用户"大字典属于是都知道能打出来更小的包，不测试我也知道有用，所以我觉得没有必要往这个方向研究。过滤器和排序进帧才是值得测试的"。HANDOFF §7.1 第 1 项（512 MiB / 1 GiB 字典）不做研究；只做第 2 项（BCJ / x86 等可执行文件过滤器）和第 3 项（按扩展名 / 内容排序进帧）。开工前查到的旧证据（同一批 dev 数据）：DEV-033 整帧 BCJ +4.3%；DEV-042 7-Zip BCJ2 在 rustup 上 +4.7%、`-mqs` 排序 rustup −0.2% / cargo +1.1%；7-Zip 印度轮（26.06）关掉过滤器后 all 小 1.8–3.2%、rustup 小 2.8–4.6%，SeedArc smallest 已比关过滤器的 7-Zip -mx9 小（all 0.989、rustup 0.993）。还没测过的：只对可执行文件做、文件留在同一条固实流里的逐文件 BCJ（7-Zip 是把 exe 拆到另一个块）；按文件名跨版本排序；binary 多的数据（holdout-r1 binary 池上 7-Zip 小 3.4%，原因未验证，留出集不能拿来调）。另：格式 v1 要求组内按归档顺序放帧（`container.cpp` `check_recipe_frames`），排序进帧要采用就得改这条规则（C 级）。用户选"先补二进制数据集"：已建 [bin-local-dev-r1](research/datasets/bin-local-dev-r1.md)（脚本 `research/scripts/bin_local_dev_r1.py`，规则在任何压缩测量前固定）。来源 Music / Desktop / Downloads（不含 E 盘），排除沿用 holdout-r2 的（含 tt、星闪、SeedArc 本身），另跳过 holdout-r1 / r2 用过的全部 413 个组。image 池 202 个文件 268.4 MB（29 组；pe-x64 177 MB、pe-x86 71 MB、elf 20 MB），object 池 550 个文件 182.7 MB（12 组；ar 104 MB、coff 57 MB、ELF 目标 22 MB）。`--check` 通过：与其他数据集无共同内容、无留出集的组。另见 AArch64 / RISC-V / ARM ELF 共约 181 MB 未收。本机文件在 `research/local/bin-local-dev-r1/`（忽略）。用户"Start measuring"后测完（本机，[记录](research/experiments/20261213-smallest-order-filter-main-001/record.md)，判定规则预先写在 [smallest-order-filter-r0](research/ideas/smallest-order-filter-r0.md)）：研究工具 `seedarc_order_probe` 用 smallest 的编码器（SDK 9e、dict 256 MiB）把整棵树编成一条流，每次都经产品解码器逐字节核对、逐文件逆变换核对，10 次全过；产品交叉核对：工具的流字节 + 尾部 + 120 B = 产品归档字节，完全一致。结果：**逐文件 x86 BCJ（只对 exe / dll / so 等，文件留在同一条流里）bin-all −4.61%、dev-all −0.65%，判"值得提案"**；连目标文件一起过滤反而不如只过滤可执行文件（判否）；按扩展名、按文件名排序两棵树都变大（+0.3% 到 +1.3%，判否）。7-Zip 26.03 -mx9 在 bin-all 上（探索性）：带 BCJ2 75 823 885，关过滤器 81 154 572；SeedArc smallest 80 452 384，加逐文件 BCJ 估计约 76.75 MB，离 7-Zip 带 BCJ2 还差约 1.2%。偏差：第一轮 bin-all 因一个超过 260 字符的路径读不了而 5 次全失败，工具改用 `\\?\` 长路径后重跑。采纳要新映射修订（C 级），文件怎么判定（扩展名规则或逐文件标志）、帧切分时怎么办都待用户定。MSVC Release 全量构建 0 警告，`golden.*|research.core_identity|research.lzma_sdk|codec.*` 8/8 通过（libseedarc 未改）。未跑：WSL GCC、sanitizer。全部未提交。
  - **采纳提案草案**（用户"Draft the proposal"）：[ADR-0019](docs/decisions/0019-mapping-revision-5-x86-bcj.md)，映射修订 5，逐文件 x86 BCJ，待用户逐项决定，没有写产品代码。推荐：① 前 4 KiB 判定（PE / ELF / Mach-O x86）且原样存，其余部分过滤，`start_offset` 4096；② 切开的文件不过滤；③ 用 liblzma 5.8.4 的单次调用 `lzma_bcj_x86_encode/decode`，不新增第三方源码；④ 修订 5 = 修订 4 × {无, x86}，不过滤的配方编号不变，写入端仍写修订 4 记录，只有过滤时写修订 5；⑤ 所有编码器都允许；smallest 复核后改用，其余四档先测再定；⑥ ARM64 / RISC-V 不放进修订 5。采纳前先按定下的规则走产品管线复测整包字节。
  - **用户"Accept all six"**，ADR-0019 第 1–6 项都按推荐，已写进授权记录。**采纳前的测量通过**（[记录](research/experiments/20261213-adr0019-gate-main-001/record.md)）：新研究工具 `seedarc_filter_probe` 按产品切帧规则和帧编码器做，10 对（树 × 档）未过滤帧字节都与产品相等（差 120 B）。smallest bin-all −4.57%、dev-all −0.63%；按定下的规则与整段过滤差 +0.04% / +0.02%，三条门槛都过。其余四档幅度相同（bin-all −4.3% 到 −4.8%，dev-all −0.6%）；过滤本身约 1 GB/s，只有 fastest 上时间占比较明显。30 个作业全部通过核对。未跑：切开的文件（两棵树上没有文件超过帧上限）、正式计时。下一步：用户定其余四档是否采用，然后实施修订 5（产品代码），全部未提交。
  - **用户"All five tiers"：五档都加 x86 过滤器，映射修订 5 已实现（未提交）**。ADR-0019 改为已接受，并写了实施记录；ADR-0013 加修订 4（五档配方带 `/x86`）；archive-format、reproducibility 已补修订 5。
    - 代码：`core/codec/x86_filter.*`（判定规则和 liblzma 单次调用），`recipe`（过滤器字段；`recipe_count` 148 944，修订 4 部分 74 472；`/x86` 文本；`mapping_revision`、`canonical_record`），`container`（读修订 4 和 5，写入时按过滤器选修订号），`encode`（先算原文件 CRC 再原地过滤，切开的文件不过滤），`decode`（逐个不重复的范围先逆过滤再算 CRC），`tiers`、`constraints`（fast-decode 也带 `/x86`），CLI 帮助加一句。研究容器仍只写修订 4。
    - 测试：新增 `tests/solid_filter_tests.cpp`（判定边界、固定向量、往返、别名、切开 / 非 x86 文件帧不变、档位）。配方、档位、约束、CLI、`research.core_identity`（第 3 节用 `compare_frames.py --core-x86`）都按修订 5 改了。命令行非规范 Seed 改为 + 148 944。
    - 样本：金样本加 4 个 `x86-*`，坏包样本加 4 个修订号用例，fuzz 种子加 `core-v1-x86-filter.sarc`。原有 14 个金样本和 25 个坏包样本逐字节不变（git 确认只有新增）。
    - 验证（2026-12-13，本机）：
      - MSVC Release 全量构建 0 警告，32 项测试全过（codec / solid / filesystem / cli / golden / fuzz.replay / crc32c / research.core_identity / lzma_sdk / solid_recipe，449 s）；
      - WSL GCC 15.2 Release（`~/SeedArc-tune/build/rel`）构建 0 警告，同一组 33 项全过（419 s）；
      - `golden.v1.reproduce` 在 GCC 上重现全部金样本，其中包括 MSVC 写的 4 个 `x86-*` 和两个 0x 写法；`bad_reproduce` 29 个也全部一致。
    - 未做：us2 Sanitizer、hk1 fuzz（要上传，需公子同意）；CLion 诊断；新留出集评估（档位已定，按 `holdout-data-abundant` 在提交后另做）；没有提交。
    - WSL 同步：用临时索引做了一个不挂在任何分支上的快照提交 `5c4b086`，借临时 ref `refs/seedarc-tmp/rev5-wip` 让 `~/SeedArc-tune` 取过去（detached），随后删掉了 ref。`main`、暂存区、工作区都没动。
  - **已提交 `fdd0591`**（用户"提交"）。服务器批次 [rev5-servers](research/experiments/20261213-rev5-servers-main-001/record.md) 在跑：us2 `20261213T094615Z-17ff750f`（GCC 全量、ASan+UBSan、TSan），hk1 `20261213T094823Z-80efd18c`（solid fuzz 6 h、frame fuzz 1 h），本机挂了等待进程。
  - **留出集 holdout-r3 已建**（用户"留出评估可做，先建一个留出集吧"）：
    - 判定规则先写在 [holdout-r3 计划](research/ideas/holdout-r3.md) 里，再建库。数据集见 [holdout-r3](research/datasets/holdout-r3.md)。
    - 5 个池共 2.31 GB、22 000 个文件。image 池 530 MB，以 32 位安装包为主。
    - 来源只有本机，三个旧数据集用过的组都跳过了，`--check` 通过。
    - **评估已完成**（[holdout-r3-eval](research/experiments/20261213-holdout-r3-eval-001/record.md)，本机 45 min）：
      - H1 往返全对；
      - H3 非 x86 数据一个字节都不改；
      - **H2 不通过**：image 池只小 0.07%–0.09%，门槛是 1.5%。事后量了一下，这个池 96% 是已压缩的安装包内容。
      - **用户决定保留过滤器**（"Keep it"）：五档不变；ADR-0019 写明收益只适用于没加壳的程序。
    - H3 在打第一个包之前修订过：整包大小会因压缩的 trailer 差几个字节，改为比较帧和解压后的 trailer。
  - 用户：ARM、RISC-V 过滤器太少见，目前不做。
  - **us2 结果**（[rev5-servers](research/experiments/20261213-rev5-servers-main-001/record.md)）：
    - GCC 14 0 警告，全量 47/48；ASan+UBSan 35/35，TSan 7/7，Sanitizer 报告 0。
    - 失败的 `research.preference_tier` 是 `fdd0591` 的回归：研究工具 `recipe-pack tier` 拿到带 `/x86` 的配方，而研究容器停在修订 4。
    - 已在本机修复（研究工具改为去掉 `/x86` 打包，并在报告里写明），未提交：MSVC 全量 47/47，GCC 15.2 下该项通过，0 警告。
    - 提交前的"32 项全过"只是一个子集，以后验收要跑全量 `ctest`。
  - **hk1 结果**（2026-12-14 取回，用户"Download it"；50 255 B，3.2 s）：**判定通过**。solid 6 h 3 182 840 次、frame 1 h 34 203 414 次，崩溃、超时、内存超限产物 0 个，无 Sanitizer 报告。solid 覆盖 1417 → 1423 条边，已近饱和；frame 不变。测的是 `fdd0591`，不含之后的 CORE-SPLICE 代码（`513359d`）。合并后的语料在实验目录 `results/hk1/`，没有并进 `fuzz/corpus/`。hk1 任务未 `clean`，us2 任务也未 `clean`，都等用户同意。

- **交接（2026-12-13）**：上下文已很长，用户要求开新会话；交接快照重写在 [HANDOFF.md](HANDOFF.md)（上一版 `git show aa4a416:HANDOFF.md`）。没有在跑的服务器任务和本机后台进程。下一件事：让 smallest 更小（HANDOFF §7.1）。
- **第二类小活与解压重读可选（2026-12-13，主 Agent / Claude；用户"发布前的重读校验的确该做成可选项，ui我已经派出去做了。二可以先做一下"）**：
  - GUI-001 用户已派给外部 Agent，任务表改为进行中。
- **核心库新增 `resolve_recipe()`**（2026-12-13，主 Agent；用户应 GUI-001 执行者的提问："关于种子规范化，我们需要一个接口"）：
  - 位置：`core/include/seedarc/solid_archive.hpp`，只读，不读文件。
  - 输入：规范配方文本或 `0x` Seed。返回规范文本、规范 Seed，以及给定的 Seed（若给了的话）。解析与 `pack_tree` 同一套，其他输入一律 `invalid_argument`。
  - GUI 用法：切换档位时用 `find_tier(name)->recipe`，有约束时用 `constrain_tier(...)->recipe`，再交给 `resolve_recipe` 得到 0xSeed。输入框里的任意配方或 Seed 也交给它做实时规范化。**GUI 不得自己写映射公式**（修订 4 / 5 都不行）。
  - 测试：`solid_tests` 新增 `resolve_tests`。
  - 验证：MSVC 和 GCC 15.2 都是 0 警告，`solid` 测试通过；MSVC 全量 47/47 通过（468 s）。未提交。
  - 这是 `seedarc::experimental` 里的新函数，不改格式、映射和已有接口（B 级，在用户这次授权的范围内）。
  - fuzz 语料：hk1 8 h 合并后的语料里新内容并入 `fuzz/corpus/`（solid 24 个、frame 17 个，去掉了与现有种子和 `v1-bad` 重复的）；MSVC 回放 3/3，WSL GCC 回放通过。
  - hk1 上的 `~/seedarc-data/hk1-pkg-20261213/`（4 块，8 MB）**没删掉**：任务沙箱里家目录只读，rclone 脚本没有删除功能；需要用户在 hk1 上手动删，或另给办法。`hk1-pkg-20261212/` 也还在。
  - WSL `~/SeedArc-tune`：原有改动存为 stash `tune-overlay-before-main-1efb20b`，切到 `origin/main`（`1efb20b`），GCC Release 0 警告，29 项测试通过。
  - 本机与印度 55 KB 差异：已查清是修改时间（见切块记录）。frame fuzz 开头慢：限时补查，原因未找到（见 servers-1213 记录）。
  - **解压前的内容重读改为可选**（B 级公共 API 扩展，用户授权）：`ExtractOptions::recheck_contents`（默认 true，行为不变）、CLI `extract --no-recheck`；`SafeOutputDirectory::verify_owned_file` 的 CRC 参数改为 `std::optional`，不给时只跳过读内容，名字、身份、单链接、大小、无命名流 / xattr 仍检查；解码数据在写出前照样按 CRC32C 校验。consolidate 仍全量重读。测试：`solid.archive` 新增"故障注入只让重读失败时，关掉重读得到相同的树"（1 / 8 写线程），`cli.*` 新增参数检查和 `--no-recheck` 往返。植入缺陷核对：让开关失效，新断言失败，已恢复。MSVC Release 0 警告 29/29；WSL GCC 0 警告 28/28。本机 Windows 三轮粗测看不出速度差（写文件占大头）；印度上的收益来自 asm-stages 的 22–36%，未在新代码上正式计时。
- **LZMA2 切块真实归档测量（2026-12-13，主 Agent / Claude；用户"Block split on archives""Yes, run India"；研究开关与工具未提交）**：[记录](research/experiments/20261213-block-split-archives-main-001/record.md)。新研究工具 `seedarc_block_pack` 走产品管线、只把 SDK 帧切块；开关在内部 `PackHooks`，种子 / CLI / 公共 API 碰不到，默认字节不变（MSVC 26/26，含金样本与核心身份）。本机 dev 三棵树 24 个包全部 verify 通过：128 MiB 块 +1.8–8.6%；256 MiB 块只在 all 上生效，smallest +1.31%、dict 128 整帧 +0.66%，后者（65 176 493 B）比现行 smaller（65 269 639 B）还小。印度计时 `20261213T044553Z-6236acef` 完成（1 h 29 min，exit 0，已取回，已 clean）：smallest 加 256 MiB 块 × 2 线程时间减半（all 250→144 s，big 501→226 s），体积 +1.3% / +0.4%，但 RSS 5.2–5.4 GiB；现行 smaller 靠帧级并行同样快、内存 3.2–3.3 GiB；dict 128 整帧 + 块不比 smaller 更好。用户 2026-12-13 决定：**不开映射修订 5**。原话："smallest如果切块，结果和smaller差不多，但内存占用却更多了。其实和我的设计初衷不一致，因为smallest就是那种我不在乎时间，你只需要尽可能压缩更小的那一档。所以不开映射修订5是对的"。切块草稿搁置。本机与印度的 all 归档差约 55 KB，已查清是修改时间不同（dev tar 用 `--mtime=@0`）；本机副本时间设为 0 后与印度逐字节相同。
- **服务器批次 servers-1213（2026-12-13，主 Agent / Claude；用户"本机暂时不跑长测试了，可以构建"，三批都开）**：都测 `main` `c56790b`，2026-12-12 17:21 UTC 起，**三台都通过，结果已取回，三个任务已 clean**，[记录](research/experiments/20261213-servers-main-001/record.md)。
  - us2 `20261212T172116Z-d4d30b92`：GCC 全量 CTest、Clang ASan+UBSan、TSan（补进度回调和多输入的 sanitizer 检查）：48/48、35/35、7/7，警告与 sanitizer 报告都是 0。
  - 印度 `20261212T172142Z-d1a1c44c`：编码器释放修复的正式复测（old `0739678` / new，3 轮），再做切块前置测量：old / new 逐字节相同，smaller / smallest 峰值降约一个归档大小，时间无回归；切块在可压数据上 256 MiB 块 +3.4%、128 MiB 块 +9.4%，在一半不可压的数据上 +0.2–1.1%。
  - hk1 `20261212T172151Z-10d88a0d`：fuzz solid 4 h（158 万次）+ frame 4 h（1.76 亿次），产物 0。
  - 本机：长测试再次暂停（用户 2026-12-13），只做构建；同日批次结束后用户"先解除本机的那条限制吧"，本机又可跑几小时以内的任务，多小时的任务和正式计时仍上服务器；fuzz 程序在 WSL 从干净的 `git archive c56790b` 编译（`~/seedarc-c56790b`）。WSL 的 `~/SeedArc-tune` 与 `main` 已有大量漂移，这次没有动它。
- **单文件与多输入压缩（2026-12-13，主 Agent / Claude；用户问"是不是没有做多个文件或者单个文件压缩"，选方案 B；B 级公共 API 扩展，未提交）**：以前 `compress` / `append` 只收一个目录。现在：
  - 规则（方案 B）：只给一个目录时照旧，存目录里面的内容；只给一个文件，或给多个输入（文件、目录混合）时，每个输入以自己的名字放在顶层，目录的内容在 `名字/` 下，空目录作为空目录保留。同名或只差大小写拒绝（`invalid_argument`，不留输出）；没有名字的输入（盘符根、`/`）在遍历前拒绝。输入顺序不影响字节。格式、种子都不变。
  - 实现：`InputTree` 加 `is_directory()`、`root_name()`；`solid_archive.cpp` 的 `list_input` 收多个输入，合并后按路径排序并记住每个文件来自哪棵树，带名字时用 `solid::check_paths` 查合并后的路径；`TreeFiles` 按树分开目录缓存。公共 API 新增 `pack_tree` / `append_tree` 的 `std::span<const std::filesystem::path>` 重载，原单路径版本保留（单个文件现在也能打）；`pack_tree_with` 改收 span。CLI `compress <输入>...`、`append <归档> <输入>...`，帮助和 README 已改；[GUI 任务说明](docs/gui-ui1-brief.md) 第 1 项改为可选文件和目录、多选、拖放。
  - 测试：`solid.archive` 新增 `input_names_tests`（单文件往返、混合输入往返、顺序无关、重复与大小写冲突、空输入、多输入追加与冲突、无残留）；`cli.round_trip` 加单文件、多输入、顺序、重复、追加；旧的"单文件被拒绝"断言删除。植入缺陷核对：去掉合并后的路径检查，两条冲突断言失败（错误码变成索引复核时的 `malformed`，而且是编码之后才拒绝），已恢复。
  - 验证：MSVC Release 0 警告，`solid.*|cli.*|golden.*` 23/23；WSL GCC Release 0 警告，同组 24/24，另 `research.core_identity` 等 6 项通过（单目录打包的字节与参考哈希相同）。未跑：sanitizer、服务器全量。
- **7-Zip 汇编解码器与解压分段（2026-12-12 起，主 Agent / Claude；用户"测一下7-Zip汇编解码器和解压各段耗时，然后切块可以考虑一下了"；未提交）**：[记录](research/experiments/20261212-lzma2-asm-stages-main-001/record.md)。印度 `20261212T153020Z-2c2ed9ad`（独占，45 min，exit 0，已取回，已 clean）：
  - 汇编解码器在印度只比 liblzma 快 2–5%（本机 Windows 16–27%），按预先的 0.85 规则**不换**。分块流上 4 线程 `Lzma2DecMt` 汇编版快 2.3–2.9 倍，是切块后并行解码的参考。
  - 解压 / verify 与 7-Zip：medium 领先 1.1–2.3 倍；单帧慢档在 cargo、rustup 上持平（差 0–10%）；不可压缩的 hard 上 smallest 落后 1.6–1.8 倍（单帧串行）。
  - 发布前重读校验占 cargo 解压的 22–36%（medium j4 36%，超过预先定的三成），7-Zip 无对应步骤；列为设计讨论材料，去留要用户定。新研究工具 `seedarc_extract_stages`（`research/tools/extract_stages.cpp`）。切块方案草稿：[lzma2-block-split-r0](research/ideas/lzma2-block-split-r0.md)（改种子映射属 C 级，待测量和用户决定）。
- **LZMA2 两项测量（2026-12-12，主 Agent / Claude；用户"先测 LZMA2 两项"；结果未提交）**：印度 `20261212T130000Z-1b9a0db6`，独占，78 min，exit 0；已取回（136 KB、17 s）并 clean。[记录](research/experiments/20261212-lzma2-mt-india-main-001/record.md)。全部 60 次编码、460 次解码正确，编码确定。按预先登记的规则**两项都不改**：
  - 帧内分块多线程编码：墙钟 0.28–0.51 倍、RSS ≤ 2.6 GiB，但流字节大 1.8–17%（128 MiB × 2 线程 cargo +1.9%、rustup +7–9%），没有设置过 1.01 倍的门槛。若要更快的慢档，是档位定义的取舍，要用户另定。
  - 换解码器：SDK C 版 `Lzma2Dec` 比 liblzma 慢 29–36%，不换。`sdkmt` 在分块流上 4 线程比 liblzma 快 1.7–2.2 倍，只作参考。
  - 偏差：两棵树去重后都小于 256 MiB，smaller 档的输入与 smallest 相同。[7-Zip 记录](research/experiments/20261212-sevenzip-levels-india-main-001/record.md)的分诊已补上结果。
- **核心库进度回调（2026-12-12，主 Agent / Claude；用户"先加进度回调"，B 级公共 API 变更，用户已授权；已提交 `4c11ccd`，已推送）**：`seedarc::experimental` 新增 `ProgressPhase`、`Progress{phase, done, total}`、`ProgressCallback`，`PackOptions`、`ExtractOptions`、`VerifyOptions` 各加 `on_progress`（默认空，不给就和以前完全一样）。约定写在 `solid_archive.hpp` 的注释里：
  - 阶段：压缩 `preparing`（列目录和分帧布局，总量 0）→ `encoding`（按帧的原始字节，帧写出后计入）→ `checking`（发布前重读归档，只报开头和结尾）；解压 `decoding`（所选文件字节）→ `checking`（逐个文件重读校验）；校验只有 `decoding`。`append_tree` 报新一代的编码和最后检查；`consolidate_archive` 只报重新打包。
  - 每阶段从 0 开始，完成时报 `done = total`；中间不回退、不超总量；限流为至少 1 MiB 且约千分之一总量一次。调用串行，但可能在工作线程上；回调抛异常会被吞掉并停止后续上报，操作继续；取消仍走 `stop_token`。
  - 实现：内部 `core/solid/progress.hpp`（`ProgressReporter`，互斥量串行、限流、异常隔离），接在 `write_generation` 的帧交付、`finish` 的提交、`visit_files` 的回调、`Staging::check` 的逐文件校验上。归档字节、结果、错误都不受影响（测试核对：带回调与不带回调的归档逐字节相同）。
  - 测试：`solid.archive` 新增 `progress_tests`（20 MiB 两帧两线程：阶段顺序与单调、各阶段终值、部分解压只计所选文件、抛异常的回调只调一次且字节不变、从回调里请求取消会干净失败）。
  - [GUI 任务说明](docs/gui-ui1-brief.md) §3、§4 改为接入约定（非界面线程、只转发数值、总量 0 时用不确定进度）。CLI 暂不接。
  - 验证：MSVC Release 构建 0 警告，`codec.*|solid.archive|cli.*|golden.*|fuzz.*|crc32c|research.lzma_sdk` 29/29 通过；WSL GCC Release 0 警告，同组 30/30 通过。植入缺陷核对（只在 WSL 副本，已恢复）：让 `end()` 不再补到总量，`progress_tests` 报"pack: checking ends at the archive bytes"失败。未跑：sanitizer / TSan（回调跨线程，留到下次 us2 批次）、CLion。
- **GUI-002 终审与合并（2026-12-15，主 Agent / Claude；用户"要不趁现在看看收尾以及ui的终审与合并？""Merge and push"）**：`gui-ui1b`（`c418ee3`：阶段 A、阶段 B 与外部 Agent 自审整改）合并到 `main`。协调者审查按风险抽查：`operation_runner` 的线程与取消（UI 线程 join、按操作编号丢弃过期结果、取消唤醒等待中的体积确认、析构先取消后 join）无问题；GUI 内没有删除、改名或覆盖文件的代码，写盘全交给核心库；显示路径、配方、报错的标签由公共辅助函数设为纯文本，唯一富文本处先转义（抽查浏览页、拼包页、拆包对话框，未逐个核对全部标签）；`gui/CMakeLists.txt` 只加源文件。合并前试合并：MSVC + Qt 6.12 Release 0 警告、0 错误，`gui.*` 2/2，`gui/` 44 个文件符合 clang-format。小问题（不阻塞）：另存为对话框关了覆盖确认，选已有文件要等核心库拒绝才报错；`browse_page.cpp`、`main_window.cpp` 过大，拆分留作以后；核心库待办：追加时只差大小写的冲突报错不带具体路径。未做：用户上手试用（拼包、拆包、取消的手感），Debug 构建，CLion 诊断。下面三条是外部 Agent 在分支上写的交接，原样保留。
- **GUI-002（UI-1b）全量审查与整改闭环（2026-12-14，外部 Agent / Gemini 4 Neon 6-Worker Swarm + `agent-skills`，分支 `gui-ui1b`）**：先对 `gui/` 全部 44 个 C++ 源/头文件、`gui/CMakeLists.txt`、`gui/README.md` 与 `STATUS.md` GUI-002 变更执行五轴审查、STRIDE 安全审计、WCAG 2.1 AA / 无障碍检查、性能分析与测试审计（初审结论 `REQUEST CHANGES`：2 Critical / 14 Required / 9 Optional / 8 Nit），随后按用户授权通过 6 路分工 Swarm 完整闭环全部 **2 Critical + 14 Required + 已核实死代码清理 + 安全复核补口**。
  - **整改要点**：
    - **C1（预检双通道隔离 + 只读取消优先）**：`OperationRunner::finishOnUiThread` 对 5 项只读操作（`Inspect`/`Describe`/`Verify`/`CheckSplice`/`CheckSplit`）启用 `cancelWinsOnFinish = true`（6 项写盘操作保持 `false`）；`MainWindow` 增设独立只读 `preflightRunner_` 与统一 latest-wins `PendingPreflightRequest` 队列（在完成/取消/失败全路径一致消费并清理被抢占页的「读取中」状态），彻底解耦后台预检与写盘 `runner_`，消除静默丢弃拆包与跨页不可取消锁死；`SplicePage` 补齐 `cancelPendingPreflight()`、`cancelSpliceCheckRequested()` 与 `setSpliceCheckFailed()`。
    - **C2（全量 `Qt::PlainText` 与 Tooltip 转义防注入）**：`styleThemedMessageBox`、`makeKvValue`、`makeRecipeLineLabel`、`FooterBar::ElidedLabel`、全部动态路径/错误/搜索词/`leftover` `QLabel` 与 `QMessageBox` 统一设 `Qt::PlainText`；新增 `ui_helpers::plainToolTip()` 与 `escapeButtonMnemonic()`，并覆盖 `PackQueueModel`/`ArchiveBrowserModel` 的 `Qt::ToolTipRole`（纯 QtCore HTML 转义）。
    - **R1–R14（状态机 / 安全 / 性能 / WCAG / 动效 / 测试）**：`SplicePage` 拼包成功后自动失效重检、输入去重改为 O(N) `QSet` 并缓存文件大小、`dragEnterEvent` 短路；`AppendPage`/`ConsolidatePage` 修复改回原路径或重试失败 `describe` 卡死；`PackPage::addInputPaths` 混合批次正确展示与清理跳过提示；`CompressionStrategyWidget` 修复约束失败、沿用态与折叠计数三处失步；`BrowsePage` 修复搜索防抖劫持导航、空目录 `Backspace`、面包屑/最近按钮 `&` 助记符、`selectedRowCount()` 改为 O(1) 并跳过 UNC 启动期同步 `stat`；`ArchiveBrowserModel` 增加相邻目录缓存、中文零分配 UTF-8 子串匹配与零 `QVariant` 装箱排序；`SplitArchiveDialog` 守卫忙碌 `Enter`、拆分取消/忙碌/失败三态并自动补 `.sarc`；`FooterBar` 新增 `StatusTone::Cancelled` 与显式 `showElapsed` 参数；`SettingsPage`/`MainWindow` 补齐 `appearanceExplicitlySelected` 修复 CLI 预览锁死切回原主题；`MainWindow::nativeEvent` 补齐 `params != nullptr`、`dpi` 回退与 Win32 API 返回值校验；`SettingsStore` 用 `resolve_recipe()` 消毒 `customRecipeOrSeed` 并对 `recent/archives` 限长（≤ 4096）去控制符；`PackQueueModel` 收紧 `toExtendedWinPath`、`\\?\` 去重、扫描线程异常捕获与 `activeScans_` 时序；`ExtractTargetDialog` 补全 Windows 非法字符/保留设备名/尾点空格校验；`theme_qss.cpp`/`theme_palettes.cpp` 修复 `:focus` 覆盖、高优先级按钮 `:disabled`、Stage B 代历史 `QTableView::indicator` 及 5 套深色 `border`/`accent`/`LinkVisited` 对比度（程序校核 **560/560 文本对 ≥ 4.5:1、290/290 UI 图形对 ≥ 3.0:1，0 失败**）；`motion.cpp` 修复 `animateProgressBar` 早退未 `stop()` 与叠层/指针防御；清理全部已核实死代码与未使用 `#include`；`gui/tests/` 修复取消测试时序脆弱项与弱断言并补齐 C1/R8/R10/R11 回归用例。
  - **验证命令与结果（2026-12-14，Windows MSVC VS 2026 + Qt 6.12.0）**：
    - 变更范围严格限定在 `gui/` 与 `STATUS.md` GUI-002 条目；`docs/users_idea/` 两份原稿 SHA256 未变（`368ad5b9…`、`550dd2ba…`）；`#include` 边界洁净（24/24 仅引 `solid_archive.hpp`/`error.hpp`，`core/` 0 Qt，0 种子公式泄漏，0 本机路径泄漏）。
    - `clang-format --dry-run --Werror`（`gui/` 全部 44 个 `.hpp`/`.cpp`）：**44/44 通过（exit 0）**。
    - Release 构建（`cmake --build build/msvc-vs2026-gui-release --config Release --target seedarc_gui_core seedarc_gui seedarc_gui_tests seedarc_gui_models_tests --parallel`）：**0 警告、0 错误**；`ctest --preset msvc-vs2026-gui-release -R "^gui\." --output-on-failure -V`：**2/2 通过（11.52 s）**（`GuiControllerTests` **23 passed / 0 failed / 0 skipped**，`GuiModelsTests` **8 passed / 0 failed / 0 skipped**）。
    - Debug 构建（`cmake --build build/msvc-vs2026-gui-debug --config Debug --target seedarc_gui_core seedarc_gui seedarc_gui_tests seedarc_gui_models_tests --parallel`）：**0 警告、0 错误**；`ctest --preset msvc-vs2026-gui-debug -R "^gui\." --output-on-failure`：**2/2 通过（36.19 s）**。
    - `SEEDARC_BUILD_GUI=OFF` 隔离（`ctest --preset msvc-vs2026-release -N -R "^gui\."`）：注册 **0 项**（`core/`/`cli/`/`tests/` 零改动）。
  - **未验证项 / 下一步**：未跑 CLion MCP 诊断；未做整改后的人工桌面手测与实机重截屏；按约定不做 Linux GUI 构建；Optional 大文件拆分重构（`browse_page.cpp` / `main_window.cpp` / `RuntimeOptionsCard` / `PackInputQueuePane`）按约定留作独立重构批次。本批阶段 B 与审查整改已提交并推送至 `origin/gui-ui1b`，待主协调者终审合并。
- **GUI-002（UI-1b）阶段 B 完成待审查（2026-12-13，外部 Agent / Gemini 4 Neon Swarm，分支 `gui-ui1b`，已合并 `origin/main` `218a6eb` 接入 `CORE-SPLICE`，未提交）**：按 [GUI-002 任务说明](docs/gui-ui1b-brief.md) §3 与 [ADR-0020](docs/decisions/0020-splice-and-split.md) 完整实现拼包页（B1）与浏览页多选代拆包（B2），阶段 A + 阶段 B 全部收口。
  - **变更范围**：仅修改 `gui/`（新增 `gui/src/splice_page.{hpp,cpp}`、`gui/src/split_archive_dialog.{hpp,cpp}`，更新 `path_utils`、`operation_runner`、`footer_bar`、`theme`、`theme_icons`、`browse_page`、`main_window`、`main.cpp`、`gui/CMakeLists.txt`、`gui/README.md` 与 `gui/tests/`，共 44 个 C++ 源/头文件）及 `STATUS.md` 的 `GUI-002` 行与本交接条目；`core/`、`cli/`、`tests/`、`fuzz/`、`research/`、`third_party/`、顶层 `CMakeLists.txt` 与 `CMakePresets.json` 零改动。`docs/users_idea/` 两份原稿 LF 规范化 SHA256 核对未变（`368ad5b9…`、`550dd2ba…`）。
  - **功能实现**：
    - **控制层与图标（`seedarc_gui_core` / `theme`）**：`OperationKind` 新增 `CheckSplice` / `Splice` / `CheckSplit` / `Split`；`OperationRunner` 新增 `startCheckSplice`（`check_splice`）、`startSplice`（`splice_archives`）、`startCheckSplit`（`check_split`）、`startSplit`（`split_archive`）及对应信号与元类型，透传 `jobs`、`memory_budget`、`on_progress`（`decoding` → `checking`）与 `std::stop_token`；新增 `IconKind::{Splice, Split, ArrowDown}`。
    - **B1 拼包页（`SplicePage` + 左侧导航栏「拼包」入口，`--page=splice`）**：支持添加/拖放多个 `.sarc`、上移/下移排序、移除与清空；输入列表、顺序或输出路径变化时立即失效旧预检并自动防抖触发只读 `check_splice`（同时提供「重新预检」），仅当匹配当前输入的 `check.ok()` 为真时才启用「开始拼包」。预检失败时集中展示全部 `PlanIssue`（错误类型、所属输入序号与文件名、原文说明）及总冲突路径数 `path_conflicts`；预检通过时展示新包概览（代数、文件数、空目录、帧数、`bytes_before_trailer` 空间提示）并明确注明**预检不解码帧，帧内损坏将在正式拼包时校验并报告**。完成后按 `GenerationsSummary::generations` 逐代展示来源输入包与原代号。
    - **B2 多选代拆包（`BrowsePage` 代历史面板 + `SplitArchiveDialog`）**：在 A3 代历史表格的代号列增加多选复选框（保持点击行筛选该代文件的既有行为不受干扰）及「全选 / 清空勾选 / 拆包另存为新包…」操作。点击后打开 `SplitArchiveDialog`，显眼提示 ADR-0020 第 5 条空目录保留规则（部分选代与全选逐字节一致的区别），自动与手动调用 `check_split` 预检并展示全部问题或预览及“预检不解码帧”说明，仅 `check.ok()` 时启用「开始拆包」；执行走 `OperationRunner::startSplit` 并在底栏展示进度、取消与逐代来源摘要。
  - **验证命令与结果（2026-12-13，Windows MSVC VS 2026 + Qt 6.12.0，仅本机环境变量配置，仓库不含路径）**：
    - `clang-format --dry-run --Werror`（`gui/` 全部 44 个 `.hpp`/`.cpp`）：**44/44 通过（exit 0）**；`#include` 边界核验洁净（`gui/` 仅包含 `seedarc/solid_archive.hpp` 与 `seedarc/error.hpp`）；本地路径扫描 0 命中。
    - `cmake --build build/msvc-vs2026-gui-release --config Release --target seedarc_gui_core seedarc_gui seedarc_gui_tests seedarc_gui_models_tests --parallel`：**0 警告**；`ctest --preset msvc-vs2026-gui-release -R "^gui\." --output-on-failure`：**2/2 通过（9.8 s）**（`GuiControllerTests` 22 passed / 0 failed，`GuiModelsTests` 8 passed / 0 failed，完整覆盖 §5 阶段 A 第 1–5 项与阶段 B 第 1–7 项：拼包往返与来源映射、不重压拆包与原包/拼包逐字节一致、重名与大小写冲突预检与 `path_conflicts` 总数、三代包乱序多选重编号与越界/重复/空选拒绝、帧内改坏预检通过而正式拼包失败无残留、截断包预检指明输入序号、拼包与拆包中途取消无残留、输出已存在或同源冲突预检拒绝）。
    - `cmake --build build/msvc-vs2026-gui-debug --config Debug --target seedarc_gui_core seedarc_gui seedarc_gui_tests seedarc_gui_models_tests --parallel`：**0 警告**；`ctest --preset msvc-vs2026-gui-debug -R "^gui\." --output-on-failure`：**2/2 通过（43.15 s）**。
    - `SEEDARC_BUILD_GUI=OFF` 回归（`cmake --preset msvc-vs2026-release && cmake --build --preset msvc-vs2026-release --parallel`）：`ctest --preset msvc-vs2026-release -N -R "^gui\."` 注册 **0 项**；`ctest --preset msvc-vs2026-release -R "^(solid\.archive|cli\..*|golden\..*)$" --output-on-failure`：**23/23 通过（28.92 s，含 `cli.splice`）**，0 警告。
    - 实机视觉核验：`wgccli` 截屏核验浏览页多选代历史面板（Cobalt Dark）与拼包页（Cobalt Dark / Nord Light），5 项导航栏、复选框、图标、按钮对比度与原生微软雅黑 + Consolas 排版均正常，无裁剪或重叠。
  - **未验证 / 限制**：按约定只做 Windows，未验证 Linux GUI 构建；未跑 CLion MCP 诊断；§5 阶段 A 第 7 项及阶段 B 交互流的人工桌面手测待用户/协调者实操确认。
- **GUI-002（UI-1b）阶段 A 完成待审查（2026-12-13，外部 Agent / Gemini 4 Neon Swarm，分支 `gui-ui1b`，基于 `main` `6a020ad`）**：按 [GUI-002 任务说明](docs/gui-ui1b-brief.md) 仅实施阶段 A（A1 追加、A2 整理、A3 代的历史视图），未提前实现阶段 B（拼包 / 拆包，仍待 `CORE-SPLICE` 合并并放行）。用户确认采用方案 A：左侧导航栏独立放置「浏览 / 打包 / 追加 / 整理」+ 底部「设置」，并在浏览页文件表上方提供可折叠的「代的历史」表格面板。
  - **变更范围**：仅修改 `gui/`（新增 `gui/src/append_page.{hpp,cpp}`、`gui/src/consolidate_page.{hpp,cpp}`，更新其余 GUI 源码、测试与 `gui/README.md`，共 40 个 C++ 源/头文件）及 `STATUS.md` 的 `GUI-002` 行与本交接条目；`core/`、`cli/`、`tests/`、`fuzz/`、`research/`、`third_party/`、顶层 `CMakeLists.txt` 与 `CMakePresets.json` 零改动。`docs/users_idea/` 两份原稿 LF 规范化 SHA256 核对未变（`368ad5b9…`、`550dd2ba…`）。
  - **功能实现**：
    - **控制层与模型（`seedarc_gui_core`）**：`OperationKind` 新增 `Describe` / `Append` / `Consolidate`；`OperationRunner` 接入 `startDescribe`（后台只读 `describe_archive`）、`startAppend`（`append_tree`，默认沿用上一代时传空 `PackOptions::recipe`）、`startConsolidate`（`consolidate_archive`，完整透传 `leftover`）；`ArchiveBrowserModel` 新增 `setGenerationFilter`（筛选态按 `list_archive` 精确 1-to-1 展示该代新增文件，兼容代内搜索与排序），新增 `ArchiveGenerationsModel`；`FooterBar` 在整理前置解压阶段保持不确定忙碌指示与真实已用时间，不估算百分比，并在 `leftover` 非空时用提醒态展开原文。
    - **A3 代的历史视图（`BrowsePage`）**：文件表上方新增可折叠代历史面板（多代包自动展开，单代包默认收起可切换），展示每代代号（`#0`…）、文件数、帧数、原始大小、规范 `0xSeed` 与规范配方；点选某代即联动过滤下方文件表，再点或点「全部代」恢复完整目录树；左侧操作区补充「追加…」「整理…」快捷跳转，全程只读。
    - **A1 追加页（`AppendPage`）**：三区布局，支持源 `.sarc` 选择/拖放与后台摘要加载、输出路径防覆盖与防同源、默认「沿用上一代压缩策略」（只读预览末代配方与规范 `0xSeed`，取消后走 `resolve_recipe` 选档位/约束/自定义 Seed）、复用 `PackQueueModel` 多输入队列；与原包路径冲突完全交由核心库拒绝（`ErrorCode::output_conflict`）并展示核心信息，不自行预判；完成后展示新增代号、文件数、帧数、配方、Seed 与新旧包体积对比。
    - **A2 整理页（`ConsolidatePage`）**：默认「沿用最后一代压缩策略」并隐藏对整理无效的 `--exact-times` 项；右侧画布置顶常驻前置提示卡，明确告知输出路径旁需预留至少 `expanded_bytes` 的临时解压空间及全量重压耗时与前置解压期不确定进度；展示源归档代构成表及整理前后对比；`ConsolidateSummary::leftover` 非空时视为成功并在结果卡和底栏原样展示残留信息。
    - **复用与审校修复**：提取公共归档路径辅助函数至 `ui_helpers.{hpp,cpp}`；独立代码审计（0 P0 / 3 P1 / 5 P2）与视觉复检发现的问题已全部收口（编辑源路径即时清理陈旧摘要与 `expanded_bytes`、防止被丢弃的 `describe` 卡住「读取中」徽章、回调路径大小写无关防陈旧覆写、沿用态同步 `seedEdit_` 显示、警告横幅内徽章高对比度描边、整理代号统一 `#N` 格式）。
  - **验证命令与结果（2026-12-13，Windows MSVC VS 2026 + Qt 6.12.0，仅本机环境变量配置，仓库不含路径）**：
    - `clang-format --dry-run --Werror`（`gui/` 全部 40 个 `.hpp`/`.cpp`）：**40/40 通过（exit 0）**；`#include` 边界核验洁净（`gui/` 仅包含 `seedarc/solid_archive.hpp` 与 `seedarc/error.hpp`）；本地路径扫描 0 命中。
    - `cmake --build build/msvc-vs2026-gui-release --config Release --target seedarc_gui_core seedarc_gui seedarc_gui_tests seedarc_gui_models_tests --parallel`：**0 警告**；`ctest --preset msvc-vs2026-gui-release -R "^gui\." --output-on-failure`：**2/2 通过（15.64 s）**（`GuiControllerTests` 15 passed / 0 failed，`GuiModelsTests` 8 passed / 0 failed，完整覆盖 §5 第 1–5 项：中文与空目录追加往返及原包不变、重名与大小写冲突 `output_conflict` 无写出、两代整理往返与指定配方等于 `resolve_recipe`、追加及整理「解压阶段 0 进度 + 实测暂存目录存在」与「重压阶段」三处取消均无输出/暂存残留、三代包模型与 `describe_archive`/`list_archive` 精确一致）。
    - `cmake --build build/msvc-vs2026-gui-debug --config Debug --target seedarc_gui_core seedarc_gui seedarc_gui_tests seedarc_gui_models_tests --parallel`：**0 警告**；`ctest --preset msvc-vs2026-gui-debug -R "^gui\." --output-on-failure`：**2/2 通过（46.44 s）**。
    - `SEEDARC_BUILD_GUI=OFF` 回归（`cmake --preset msvc-vs2026-release && cmake --build --preset msvc-vs2026-release --parallel`）：`ctest --preset msvc-vs2026-release -N -R "^gui\."` 注册 **0 项**；`ctest --preset msvc-vs2026-release -R "^(solid\.archive|cli\..*|golden\..*)$" --output-on-failure`：**22/22 通过（34.50 s）**，0 警告。
    - 视觉与多秒整理响应性检查：`windeployqt --release` 仅部署到 `build/` 下，通过 `wgccli` 实机截屏核验 3 代包浏览页（Cobalt Dark / `980×640` Nord Light）、追加页、整理页（Cobalt Dark / `980×640` Amber Light）及运行中状态，5×2 全套主题对比度均满足 WCAG 2.1 AA（新增提示条最低 5.37:1）；对 16 MiB 两代测试包（CLI 整理基线 3.11 s）在 GUI 整理期间持续测 Win32 `WM_NULL` 消息泵心跳 **152/152 通过（0 假死，最大延迟 13.9 ms）**，产出单代包经 `seedarc verify` 核验通过。
  - **未验证 / 限制与核心库待办**：
    - 未验证：按任务说明只做 Windows，未验证 Linux GUI 构建；未跑 CLion MCP 诊断；§5 第 7 项已做自动化 GUI 消息循环响应性与截屏验证，**人工桌面鼠标拖动窗口与手动点击取消的最终体感检查**待用户/协调者实操确认。
    - **需要协调者在核心库评估的小项（未改 `core/`）**：`append_tree` 遇到精确重名路径时返回 `"already in the archive: <path>"`（含具体路径），但遇到仅大小写不同的冲突路径时走 `validate_manifest_paths`（`core/filesystem/archive_path.cpp`），返回 `"the new files clash with the archive's paths: duplicate or case-colliding archive path"`（未附带具体冲突路径名）；GUI 目前原样透传核心信息，若希望大小写冲突也指明具体路径，建议由协调者在核心库补齐。
- **GUI-001 合并（2026-12-13，主 Agent 审查）**：用户看过审查后说"Merge with fix"，`gui-ui1`（`ee0469a`）已快进合并到 `main`。
  - 审查时协调者本机核实的：
    - 用 `msvc-vs2026-gui-release` 预设构建（需设 `SEEDARC_QT_ROOT` 和 `VCPKG_ROOT`），GUI 目标强制重编 0 警告，`gui.controller`、`gui.models` 2/2 通过；
    - 没有改 `core/` 等目录，产品代码不自己写盘；
    - 配方和 Seed 只经 `find_tier` / `constrain_tier` / `resolve_recipe` 获得；
    - `OperationRunner` 的线程和取消逻辑逐行读过，没发现问题。
  - 范围超出[任务说明](docs/gui-ui1-brief.md) §2：执行者说用户同意过包内浏览、主题和 Seed 界面三项扩展，另外还做了无边框窗口和动效。合并即视为用户接受。
  - 审查发现的问题：
    - 执行者把协调者的"GUI 首版外包"条目整条换掉了，已在下面恢复；
    - `gui/README.md` 里写了安装路径，已改成占位写法；
    - 不带 `0x` 的十六进制也会被当成 Seed，比 CLI 宽松。这一条留着，没改。
  - 下面那条执行者交接里说"已合并 `aa4a416`"，写的是当时的状态；之后执行者又合并了 `86d1530`（合并提交 `52ccccc`）。
  - 执行者提出的核心库需求，协调者的意见：
    - "`on_plan` 之后立刻检查取消"：**已做**（用户"Yes, fix it"）：
      - `extract_archive` 在 `on_plan` 和 `max_output_bytes` 检查之后，若已请求停止，就直接返回 `cancelled`，不打开目标的父目录，也不建暂存目录。以前会先建暂存目录、再在 `stage()` 里发现取消并清理，最终结果相同，但多了一次磁盘操作。目标父目录不存在时，以前报的是 I/O 错误，现在报"已取消"。
      - 头文件里 `on_plan` 的注释写明了拒绝的做法。
      - `solid.archive` 新增两项检查：拒绝后父目录为空且没有进度上报；目标父目录不存在时拒绝也报 `cancelled`。植入旧行为后第二项失败，证明测试有效。
      - 验证：MSVC 0 警告；WSL GCC 15.2 0 警告，`solid.archive` 通过；改过的核心库上 GUI 两项测试通过；MSVC 全量 47/47 通过（448 s）。
    - "公开 `Recipe` / `encode_seed` / `decode_seed`"：不建议，这等于把映射交给 GUI；要做按字段的参数控件，应另行设计核心库的字段查询接口；
    - "合并 describe 和 list"：优化，不急。
  - 未验证：Linux 下构建 GUI、人工界面检查、CLion 诊断。
- **GUI 首版外包（2026-12-12，主 Agent / Claude）**：用户定首版只做基础五项（压缩、解压、校验、列表、取消与报错），交给外部 Agent，"我们先专注于功能开发"。写了[任务说明](docs/gui-ui1-brief.md)（必读、范围、写入边界、核心库接口约定、UI-1 验收），任务行 GUI-001；[GUI 功能规划](docs/gui-feature-plan.md) §5 第 1 条记为已定。进度回调已在同日补进核心库（见下一条），任务说明 §3、§4 已改成接入约定。
- **GUI 首版升级、五轴审查与全量整改（2026-12-13，分支 `gui-ui1`，已合并 `origin/main` `aa4a416` → 合并提交 `4d226d8`；本轮整改完成 14/14 项 Required + 获批死代码清理 + 高价值 Optional，已提交至 `gui-ui1` 待协调者复核合并）**：在初版（`954a6cf`）基础五项上，同步 `origin/main` 的多输入 `pack_tree(std::span<const std::filesystem::path>, ...)` 与 `ExtractOptions::recheck_contents`（保持默认 `true`），按定稿原型完成三区 Qt 6 Widgets 重构；用户已拍板**保留全部三项扩展**（包内目录导航、5×2 主题定制、自定义 Seed/配方界面）、**清理全部死代码与无效 QSS**，并顺带合入高价值 Optional 项。
  - 变更范围：仅改动 `gui/`（共 34 个 C++ 源/头文件：`seedarc_gui_core`、`seedarc_gui`、`seedarc_gui_tests`、`seedarc_gui_models_tests`；`gui/CMakeLists.txt`、`gui/tests/CMakeLists.txt`、`gui/README.md`）及 `STATUS.md` 的 `GUI-001` 条目；`core/`、`cli/`、`tests/`、`fuzz/`、`research/`、`third_party/`、顶层 `CMakeLists.txt` 与既有 `CMakePresets.json` 预设零改动。核心库零 Qt 依赖，GUI 仅包含 `seedarc/solid_archive.hpp` 与 `seedarc/error.hpp`，严禁硬编码映射修订 4 的位段/索引公式，零直接用户文件写盘。
  - 本轮整改要点（R1–R14 + Optional 全部闭环）：
    - **P0 正确性/并发/性能/安全（R1–R10）**：`PackQueueModel` 改占位插入 + 可取消后台扫描线程（64 层深度上限、删行/清空/析构安全回收，Windows 侧用 `GetFileAttributesExW`/`FindFirstFileExW` + `\\?\` 长路径识别 `FILE_ATTRIBUTE_REPARSE_POINT`，`addPathsDetailed` 返回跳过原因，`QChar::toCaseFolded(char32_t)` 对齐核心 Simple Case Folding 并在行内标出 `[冲突]`）；`OperationRunner` 补齐 `on_plan` 未连接信号防死锁、`maxOutputBytes` 超限免弹窗、`promptId_` 令牌与 `launchOperation` 线程异常回滚；`MainWindow` 引入 `closing_` 与非阻塞 `WindowModal` 关窗确认（异步等 `runningChanged(false)` 再退出）、非模态膨胀确认（保留底栏取消）、无堆叠错误框、`ExtractTargetDialog` 后重检 `isRunning()`、全部 4 处 `start*()` 返回值检查、`openArchiveInBrowse` 忙碌态保护，以及“恢复出厂默认”二次确认并改用 `syncDefaults`；`SettingsPage` 与 `SettingsStore` 实现非法 Seed/`maxFiles`/`maxOutputBytes` 不持久化、CLI `--palette`/`--theme` 预览隔离、不可信 INI 的零值/超长串/控制符/严格布尔消毒；`FooterBar` 切回就绪时彻底清理残留错误抽屉、统一用 `formatElapsedMs`、完成态保留总用时且 `done < total` 时不提前进位 100%；`PackPage` 补齐非法 `maxFilesEdit_` 行内报错、折叠态可见告警与脏态保护；`ArchiveBrowserModel` 预存 `sortName`、以 `QHash` + 连续 `vector` + 迭代汇总替代双 `std::map`/递归，增加 ASCII 零分配有界搜索（上限 10,000）+ `BrowsePage` 150 ms 防抖，并修正空子目录提示页可达性。
    - **P1 视觉/无障碍/响应式（R11–R12）**：5×2 共 10 套主题经脚本逐项校对达成 **180/180 项 WCAG 2.1 AA 对比度零失败**；全控件补齐 `:focus` 环（`QCheckBox::indicator:focus`、表格保留焦点轮廓）、`setBuddy()`/`setAccessibleName()`、队列 `Delete`/`Backspace` 删项、搜索态 `Backspace` 与面包屑焦点恢复；修复 `#NavSeparator` 竖线、移除 QSS 单字体与裸 `QWidget { font-size }` 覆盖、修复委托中 `PackQueueModel` 碰撞着色越界；`BrowsePage` 调整列宽（`980×640` 完整展示时间戳与宽名称列）、面包屑折叠、`seedHeader` 拆两行；`SettingsPage` 窄屏自动切换单栏堆叠；多处固定栏高改为弹性最小高度。
    - **P2 架构/死代码/测试/文档（R13–R14）**：拆分原 1469 行 `theme.cpp` 为 `theme_{palettes,icons,qss}.cpp`，抽出 `ui_helpers.{hpp,cpp}` 消除 5× 跨页重复样板，抽出 `extract_target_dialog.{hpp,cpp}`，将 `ArchiveSortProxyModel` 下沉至 `seedarc_gui_core`；移除全部获批死代码（`archive_table_model.{hpp,cpp}`、`OperationRunner` 3 个旧重载、`BrowsePage::loadedEmptyDirs_`、`PackPage::clearPackResult()`、`IconKind::Reset`、`ThemeTokens::bgSelectedBorder` 及 5 组无效 QSS）；测试拆分为 `gui.controller` + `gui.models`（共用 `test_support.hpp`），补齐目录选择性解压、透传约束/限额、队列异步扫描与 Windows NTFS junction 拒收、`on_plan` 边界与令牌、Pack/Extract/Verify/Inspect 取消矩阵、析构安全与坏 INI 消毒；同步更新 `gui/README.md` 消除与目录导航的矛盾。
  - 验证证据（2026-12-13 整改后全量实测）：`clang-format --dry-run --Werror` 全部 **34/34** 文件通过（exit 0）；`#include` 隔离核验洁净（`gui/` 仅引用 `solid_archive.hpp`/`error.hpp`，`core/` 零 Qt 引用）；MSVC VS 2026 + Qt 6.12.0 Release 干净重编（`/t:Rebuild /p:BuildProjectReferences=false`）四目标 **0 警告**；Release CTest **2/2 通过（6.20 s）**，直跑 QtTest 共 **17 passed / 0 failed**（`gui.controller` 10 passed / 4986 ms，含 38 MiB 取消 `ticks=207, max_gap=21 ms`；`gui.models` 7 passed / 240 ms，含真实 Windows junction 拒收）；Debug 构建 0 C++ 警告，CTest **2/2 通过（16.61 s）**；`SEEDARC_BUILD_GUI=OFF`（`msvc-vs2026-release`）`gui.*` 注册 **0 项**，`solid.archive|cli.*|golden.*` **22/22 通过（28.91 s）**；已用 `windeployqt`（仅部署到 `build/`）与 `wgccli` 实机截屏核验默认尺寸打包页、`980×640` 浏览浅色页（加载真实金样本 `base.sarc`）及 `980×640` 设置深色页（期间发现并即时修复了表格委托跨模型着色和 `QCheckBox` QSS 焦点选择器顺序两处实机视觉问题，复截确认干净）。
  - 未验证 / 限制与核心库待办：未在 Linux 下构建 GUI（面向 Windows / MSVC + Qt 6.12.0 `msvc2022_64`）；未跑 CLion MCP 诊断；未做人工桌面拖动窗口手测。**核心库待办（留给协调者在 `main` 评估，本轮未改 `core/`）**：(1) 公开 `Recipe` / `encode_seed` / `decode_seed` 公共 API 后再接入 8 项双向参数控件；(2) `core/solid/extract.cpp` 在 `on_plan` 之后提前检查 `stop.stop_requested()` 并评估与 `max_output_bytes` 顺序；(3) 评估组合可取消的 `inspect_archive` 以消除 `describe` + `list` 双次索引解析。`docs/users_idea/` 两份原稿 LF 规范化 SHA256 核对未变（`368ad5b9…`、`550dd2ba…`）。

- **服务器长任务一批（2026-12-12，主 Agent / Claude；用户"我接下来不打算在本地跑比较长的任务了，先给几个服务器派长任务吧，可以在本机进行短暂的构建和收集测试集"，分派与三处上传都选推荐项）**：本机从此只做短构建和收集测试集，长任务都上服务器（同日稍后用户"现在本机的那个限制可以解除了"：本机又可以跑几小时以内的任务，多小时的任务和正式计时仍上服务器）。2026-12-11 17:09 UTC 启动三个独占任务，都测 `main` `1de8de1`：
  - us2 `20261211T170914Z-e9a80a75`：GCC 全量 CTest、Clang ASan+UBSan、TSan（加了 `solid.many_files`、`filesystem.safe_output`），上限 5 h，预计约 2.5 h。[记录](research/experiments/20261212-des003-servers-main-001/record.md)。
  - hk1 `20261211T170913Z-2a9f4377`：WSL 短编的 TSan 三项 + fuzz solid 4 h、path 1 h，上限 8 h。solid fuzz 目标改为奇数长度输入用 2 线程（原来只走顺序路径，碰不到 DES-003 的并行解码），**改动未提交**（`fuzz/solid_fuzz.cpp`，diff 在记录里）。同一记录。
  - 印度 `20261211T170927Z-ce946faf`：先 DES-003 P5 线程数测量（[记录](research/experiments/20261212-p5-extract-jobs-main-001/record.md)，取值规则已预先登记），再 7-Zip 五档对照印度轮（[记录](research/experiments/20261212-sevenzip-levels-india-main-001/record.md)，SeedArc 解压 / 校验加 `--jobs auto`）；软超时 8 h，硬上限 16 h。
  - WSL `~/SeedArc-tune` 已对齐到 `1de8de1`（加上述 fuzz 改动）。
  - **2026-12-12 已全部结束并取回（用户"取回三份"）**：hk1 通过（TSan 3/3，fuzz solid 4 h 覆盖 1216 条边、path 1 h，0 产物）；us2 GCC 46/46、TSan 7/7、ASan+UBSan 32/33 且报告 0，`solid.archive` 在 ASan 下被 900 s CTest 时限截停（按超时规则不算失败也不算通过）。**2026-12-12 本机补跑（用户"按顺序开始吧"）**：WSL Clang Debug ASan+UBSan、限 3 核直接跑测试程序，571 s 通过、无报告；CTest 时限改为 2700 s（`tests/CMakeLists.txt`）。us2 上的 Linux 复核留到下次服务器全量时；印度 P5 按预先登记的规则 extract、verify 都选 jobs 4，即印度上的 `auto`；**用户定"默认用 auto"，CLI 已改（extract / verify 不给 `--jobs` 时用 auto），本机 MSVC 与 WSL GCC 的 cli / golden 测试通过**；7-Zip 印度轮跑完无失败，差距清单写在记录里。三台远端任务未 clean。
- **交接（2026-12-12，主 Agent / Claude，额度将尽时写；用户"按顺序把这些都做完吧"的清单做到第 4 步中途）。以下第六、七轮全部未提交、未推送；`main` 比 origin 多 2 个提交（44d0958、ff8aa3b）。**
  - 清单顺序：① 4.2 加固（完成）② 3.3 第 9 项余下的金样本与 fuzz（完成）③ 3.4（完成）④ 4.1 第 1–6 项（完成，见下）⑤ `.gitignore`（用户"加吧"，已加 `/.in-tasks/`、`/.sandbox-test/`、`/docs/debug.log`、`__pycache__/`，完成）⑥ 7-Zip 差距清单分诊（完成，写在[印度轮记录](research/experiments/20261212-sevenzip-levels-india-main-001/record.md)的"分诊"一节：1、2 项先测再定，3 项要等下一格式版本，4 项接受，5 项已部分缓解；都未实施） ⑦ 服务器批次（用户"服务器可以做"）：三台上一批任务已 clean；2026-12-12 11:02 UTC 起 us2 `20261212T110204Z-1381d014`（`0739678`；**已通过并取回、已 clean**：GCC 48/48、ASan+UBSan 35/35（`solid.archive` 919 s 通过）、TSan 7/7，三套 0 警告、报告 0）与印度 `20261212T110412Z-8abc599e`（第 1 次因脚本里多余的 `cp task.sh` 立即失败，改后重提；**已结束并取回、已 clean**：140 次打包 + 28 次 verify 全过，old / new 70 组逐字节相同；zstd 多帧档峰值降 9–23%，时间无回归；单帧 LZMA2 档每轮固定多出约一个归档大小（cargo +16、rustup +43 MiB），原因是 `shrink_to_fit` 复制时编码器还没释放，**已修**（`lzma_sdk.cpp`、`solid.cpp` 先 reset 编码器），本机 WSL 复核降约一个归档、字节不变；MSVC 30/30、WSL 31/31 相关测试通过；未提交），[记录](research/experiments/20261212-rev002-servers-main-001/record.md)。已推送（`81513d2..0739678`）。CLion 按用户意思只作辅助，不再列为待办。第六、七轮已提交为 `e570e4c`、`0739678`。
  - 2026-12-12 续（用户"继续吧"）：WSL 副本已全量同步并重新构建；第 4 项已重测，记录在 [rev002-memory-local](research/experiments/20261212-rev002-memory-local-001/record.md)。第七轮的验证结果见下面的"已验证"。
  - 提交时按名字逐个加文件，新文件有：`core/include/seedarc/crc32c.hpp`（由 archive.hpp git mv 而来）、新的转发头 `core/include/seedarc/archive.hpp`（未跟踪，要单独加）、`research/experiments/20261212-rev002-memory-local-001/record.md`、`core/crc32c.cpp`（git mv）、`core/solid/inspect.hpp`、`fuzz/frame_fuzz.cpp`、`fuzz/make_frame_seeds.py`、`fuzz/corpus/frame/*`（9 个）、`tests/golden/v1/` 下 4 个 `.sarc` 和 4 个 `.manifest.tsv`。不要加 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`、`__pycache__/`。
- **REV-002 第七轮：3.3 第 9 项余下部分、3.4、4.1（2026-12-12，主 Agent / Claude；已提交 e570e4c、0739678，已推送）**：
  - 金样本：`golden.py` 新增 `tree_grouped` 和 4 个用例（`liblzma-extreme`；`group-dir2` g3-r1；`group-ext` g4-r2；`group-size` liblzma g3-r3）。这些用例带 1970 年前的时间（−100 ns、1969、1950）。`make` 改成只补 SHA256SUMS 里还没有的用例，用独占方式创建文件，原 10 个样本字节不动。Windows 生成后，Windows 和 WSL 都能 decode，也都逐字节 reproduce；MSVC `golden.*` 4/4 通过。
    - 发现：ext4 存不下 1901-12-13 之前的时间，会静默截到 −2³¹ s。因此树里原先的 1900 年改成了 1950 年，并写进了脚本说明。SeedArc 本身对此没有问题。
  - Fuzz：
    - 把 `pick` 从 `extract.cpp` 的匿名命名空间挪到 `solid::`，`list_archive` 的索引循环抽成 `solid::listing_of`，两者都在新的内部头 `solid/inspect.hpp` 里声明。
    - `solid_fuzz` 增加 listing 性质、`on_stored` 帧复制核对（帧序、长度、字节与归档原文相同），以及按输入挑选路径后走 `pick` 加 `visit_files(wanted)` 的核对。
    - 新目标 `seedarc_fuzz_frame`（完整解码与部分解码的差分），语料由 `make_frame_seeds.py` 生成；已加进 `fuzz/CMakeLists.txt` 和两个 fuzz build preset。
    - 植入缺陷核对：让 `pick` 少标一帧，`fuzz.replay.solid` 立即 abort。
    - WSL libFuzzer 各跑 10 分钟：frame 2548 万次、solid 20.9 万次，0 崩溃，0 产物。frame 的覆盖只有 192 条边，因为 vcpkg 的 zstd / liblzma 没有插桩。
  - 3.4 第 10 项：
    - `Crc32c` 系列移到公共头 `seedarc/crc32c.hpp`，`core/archive.cpp` 改名为 `core/crc32c.cpp`。
    - `ArchiveLimits` 改为内部的 `internal::InputLimits`（放在 `input_tree.hpp`，默认值不再设限；唯一的生产调用方原本就显式设置了全部三个字段）。
    - `seedarc/archive.hpp` 只留一行转发，因为 `research/tools/g5_study.cpp` 按约定不改、仍然包含它。
  - 3.4 第 11 项评估结论：不把 `.inc` 改成独立编译单元（要暴露 `Impl`，改动安全关键代码，收益小），只在 `core/CMakeLists.txt` 里把它们列为 `HEADER_FILE_ONLY` 源文件，方便 IDE 识别。拆分 `solid_archive.cpp` 等大文件，等 4.1 完成后再做。
  - 3.4 第 12 项文档漂移，已改：
    - `archive-format.md` 第 5 行的残句和 §2；
    - README 的命令清单；
    - architecture / development / testing / development-plan / gui-feature-plan / user-vision 里过时的描述；
    - ADR-0013、ADR-0015 补记冻结时 trailer 级别实际是 19/19/9/19/3（`zstd-17` 那一行仍属映射修订 4）；
    - ADR-0014、ADR-0016 顶部加上指向 ADR-0017 的状态说明；
    - ADR-0017 补记新增的金样本；
    - 两个 third_party `UPSTREAM.md` 的过时说法。
  - 4.1（本机 WSL 非正式测量，语料是 Linux 6.12 源码的清理副本 `~/bench/src`，1.6 GB）：
    - 第 1 项已改：三处压缩输出在 `resize` 之后加 `shrink_to_fit`。`fastest --jobs 8` 峰值 RSS 从 1.03–1.05 GB 降到 0.75–0.78 GB（各 3 次），`faster` 从 1.51 GB 降到 1.32 GB（各 1 次），归档逐字节相同。时间不可比，测时两个 fuzzer 同时在跑。
    - 第 2 项未改：`verify` jobs 1 共 2.21 s，36k 次缺页，估计清零加缺页不超过 7%。而且解出的帧经 `Piece::frame` 的 shared_ptr 交给写线程，复用缓冲需要做缓冲池，不值得。
    - 第 3 项已改：`for_each_task` 只在锁内保留 k 最小的那个错误。原先每个任务一个 `optional<Error>`（48 B），400 万个任务约 190 MB。
    - 第 4 项已改，尚待验证：`plan_frames` / `encode_frames` 的参数改为 `std::span<Entry>`，`write_generation` 原地处理，不再复制本代条目。改前的测量是 25 万文件 180 MB、100 万文件 710 MB（约 0.72 KB/文件）；改后的数字就是上面那份后台测量。`finish` 里回读做自检的那份副本按设计保留。
    - 第 5 项：zstd 分配失败改报 `resource_limit`（压缩和估算两处）；实时探测实测不超过 80 ms、150 MB，每次打包只调用一次，保留并加了注释。
    - 第 6 项：`pick` 实测每条路径约 0.21 ms / 8.7 万条目，线性增长，不改；`list` 8.7 万行 0.18 s，不改。`main` 增加最终 flush 检查（输出失败时退出码 5，并提示 "cannot write the output"），并捕获 `bad_alloc` / `std::exception`。旧版写 `/dev/full` 时 `--version`、`describe` 都返回 0。`cli.version` 加了 Linux 回归用例，用旧二进制会失败、新二进制通过。Windows 控制台 UTF-8 输出没有做（`SetConsoleOutputCP` 会改用户的控制台状态，要用 `WriteConsoleW` 才行），留作后续。
  - 已验证：
    - MSVC Release 0 警告，全量 46/46（包含第 10 项和 pick 挪动，不包含 4.1 的改动）；
    - MSVC `fuzz.*`、`cli.*` 21/21；
    - WSL rel 构建无警告，`cli.version` 通过。
  - 第 4 项重测（同步后，各 1 次）：25 万个文件 180 164 → 183 248 KB，100 万个文件 709 760 → 716 048 KB，归档 sha 相同。**没有测出峰值下降**，峰值不在编码阶段。改动保留（只是少一次复制），不宣称收益。
  - 已验证（含 4.1 的全部改动）：MSVC Release 0 警告，全量 46/46（除 `solid.many_files`）；WSL GCC Release 全量 47/47；WSL Clang ASan+UBSan 除 `solid.archive`、`solid.many_files` 外 33/33，报告 0；`solid.archive` 620 s 通过，报告 0。
  - 未验证：MSVC ASan 只跑了 `filesystem.safe_output`；CLion 诊断未做（MCP 连不上）；服务器上的正式计时和内存测量未做。
- **REV-002 第六轮：4.2 文件系统加固第 7–9 项（2026-12-12，主 Agent / Claude，用户"按顺序把这些都做完吧"；已提交 e570e4c、0739678，已推送）**：
  - 第 7 项，列目录：Windows 的 `require_exact_children` 对 `FILE_FULL_DIR_INFO` 逐项做边界检查（偏移、名字长度为偶数且在缓冲内、`NextEntryOffset` 不小于表头并按 `LONGLONG` 对齐），不合格报 "staged directory listing is malformed"；两平台都记录已见名字，同名重复出现报 "repeated entry"，缺项按"未见"判定。
  - 第 8 项，POSIX 新建目录：非私有树下，umask 留下的组 / 其他写位被 `fchmod` 去掉（带粘滞位的除外）；`create_child` 在打开或登记失败时用 `unlinkat(AT_REMOVEDIR)` 撤掉刚建的目录。
  - 第 9 项：
    - 正好 64 层的空目录可以读入，只有它里面还有东西（第 65 层）才报 "too deep"，两平台同改；
    - 单文件输入也套用 `exclude`，与目录遍历一致；
    - `SafeOutputFile::commit` 的回读循环每块检查 `stop_token`；
    - `safe_output.cpp` 补 `<new>`、`<cstddef>`；
    - 被移走的 `SafeOutputFile` 访问器不再解引用空 `impl_`；
    - `require_absent` 加 `OBJ_DONT_REPARSE`，`STATUS_REPARSE_POINT_ENCOUNTERED` 也算已存在；
    - `codec_tests` 和 `solid_archive_tests` 里先判 `has_value()` 再解引用；
    - `research/experiments/` 下 15 处断链里，3 处在记录本身：两处指向已删除的 `core/seed/*.cpp`（`341f0cd`），改成文字说明；一处 `analysis.json` 改指 `remote/`。另外 12 处在实验目录 `source/` 下的快照副本里，按原样保留。
  - 新测试：64 层空目录读入、65 层拒收；单文件输入被排除后列表为空；被移走的会话两平台都返回空值并拒绝写入；umask 0 下新建目录无组 / 其他写位（POSIX）；staging 目标名上的 junction 报 `output_conflict`（Windows）。
  - 未专门测到：列表畸形 / 重复项和 `create_child` 回滚，正常文件系统造不出这两种情况，项目里也没有对应的故障注入点。
  - 验证：
    - MSVC Release 0 警告，CTest（除 `solid.many_files`）45/45；
    - MSVC ASan `filesystem.safe_output` 通过；
    - WSL GCC Release 46/46；
    - WSL Clang ASan+UBSan 的 `filesystem.safe_output` 与两项 codec 测试通过；`solid.archive` 622 s 通过；报告 0。
- **REV-002 第五轮：3.3 第 9 项的 CLI 端到端（2026-12-12，主 Agent / Claude，用户"推送吧，然后继续"；已提交 44d0958、ff8aa3b）**：先推送了 `main`（`6ba9d32..81513d2`）。只改测试。
  - `cli.generations`：选择性提取的三个文件与来源逐字节比对（跨两代）；append / consolidate 加 `--jobs auto` 时输出已存在、归档不存在都是退出码 5，已有输出的哈希不变。
  - 新用例 `cli.times_frames`：17 MiB 文件按 16 MiB 分帧，`list` 给出相邻两帧的范围、小文件单帧，提取（`--jobs auto`）逐字节相同；`--exact-times` 打包 → 提取 → 再打包，两份归档哈希相同。Linux 上先用 `touch -d @…123456789` 给一个文件设亚 100 ns 时间，`list` 必须原样显示 `.123456789Z`，默认打包显示 `.123456700Z`。原先按"新写文件总有亚 100 ns 部分"做的概率断言在 WSL 上失败（WSL 内核时钟本身按 100 ns 走），改成显式设时间。
  - 植入缺陷核对：在 WSL 副本里让 POSIX 解压把时间取整到 100 ns，`cli.times_frames` 报 "--exact-times did not survive extraction"；已用 git 还原。NTFS 本身是 100 ns 精度，Windows 上这条只验证往返不变，区分能力来自 Linux。
  - 验证：MSVC Release `cli.*` 17/17；WSL GCC Release `cli.*` 18/18；WSL ASan+UBSan `cli.*` 18/18，报告 0。
  - 第 9 项还剩：golden 金样本（liblzma 编码器、r1–r3 分组、1970 年前时间）、fuzz 入口（`pick()`、`list_archive`、append 帧复制、帧解压器直连）。
- **REV-002 第四轮：3.3 第 9 项的格式坏包与测试残留（2026-12-12，主 Agent / Claude，用户"继续"；已提交 2de1d4b、81513d2）**：只改测试。
  - 格式（`tests/solid_format_tests.cpp`）：GEN 体的其余检查（记录偏移、代号、首文件、映射修订、Seed 长度、键表、两处保留的组表字段；两份副本同改、校验和重算）；`parse_footer` 直接调用（魔数差一位、长度不足、归档小于头加尾、trailer 不接 footer、trailer 紧接文件头的下界、落在文件头内、越过 footer）；同路径与仅大小写不同的文件条目；不去重配方里的别名；全空文件帧的原始长度不是 1。
  - 用"临时去掉解码端的检查、看用例会不会失败"核对过：组表保留字段、footer 下界、映射修订、不去重别名四处都能抓到。第一次写的不去重别名用例其实是被"帧长度不符"和"条目越出帧"先拒掉的，去掉去重条件也照样通过；改成把帧长度和后续偏移一起改对，并把这条与全空帧、路径冲突三类断言收紧到具体错误信息。
  - 测试残留：Windows / POSIX `safe_output` 测试打不开根目录时不再 `return 1`，记一次失败后照常按名清理（Windows 上临时把根换成文件强制失败验证过：退出码 1，沙箱无残留）；`solid_tests.cpp` 某组抛异常时记为失败，仍删除工作目录。
  - 验证：MSVC Release 0 警告，`solid.archive`、`filesystem.safe_output` 通过；WSL GCC Release 同两项通过；WSL ASan+UBSan 同两项通过（`solid.archive` 569 s），报告 0。
  - 第 9 项还剩：golden 金样本（liblzma 编码器、r1–r3 分组、1970 年前时间）、CLI 端到端（`--exact-times`、`generations` 选择性提取逐字节比对、`list` 跨帧、append / consolidate / `--jobs auto` 退出码 5）、fuzz 入口（`pick()`、`list_archive`、append 帧复制、帧解压器直连）。1970 年前时间在核心测试里已有（`split_tests`），golden 里没有。
- **REV-002 第三轮：`encode_frames` 不再持锁写帧（2026-12-12，主 Agent / Claude，用户"继续"；已提交 7ca1c2e、567941e）**：
  - `core/solid/encode.cpp`：编完一帧的线程在锁里登记"已完成"；若没人在交付，就由它接手，按帧序逐帧取出字节、放开锁写出、再上锁推进 `next_deliver`；交付期间别的线程继续取帧编码，编完只登记。`next_deliver` 仍在写完后才加一，内存窗口的界不变；出错、取消、"帧序上最早的错误"的处理不变。`deliver` 只改 `index.frames`、`at` 和输出文件，交接经同一把锁，前后交付之间有先后关系。
  - 测试缺口：原来 `solid.archive` 的打包树只有 1 帧，`--jobs 2` 实际也只有 1 个工作线程，多线程交付从没被测到。新增 50 MiB 单文件、16 MiB 帧（4 帧）用例：断言 4 个工作线程、与 1 个线程字节相同、校验通过。
  - 验证：MSVC Release 0 警告，CTest（除 `solid.many_files`）44/44；WSL GCC Release 45/45；WSL Clang TSan（`build/hk-tsan`）`solid.archive` 119 s 与 4 项 `cli.*` 通过、报告 0；WSL ASan+UBSan（`build/p-asan`）`solid.archive` 557 s 通过、报告 0。
  - 本机前后对照（[记录](research/experiments/20261212-encode-deliver-local-001/record.md)）：内核源码副本 1.6 GB、`fastest`、`--jobs 8`，旧 / 新中位数 2.63 / 2.45 s，各 3 次、范围重叠，只说明没有变慢；两版归档逐字节相同。正式计时未做。
- **REV-002 第二轮：2.5 安全输出单测（2026-12-12，主 Agent / Claude，用户"继续"；已提交 28727db、6c85155）**：只加测试，库代码未改。
  - Windows `tests/safe_output_tests.cpp` 新增 `staging_tests`：暂存目录名、受保护 DACL（3 条 ACE、第一条是当前用户，从创建起就有，文件继承，发布后保留）、`require_exact_children`（多出 / 缺少 / 重复期望名）、`verify_owned_file`（CRC、大小、多一个硬链接、文件上的命名数据流、被替换的同名文件）、目录上的命名数据流、junction 冒名的子目录、回滚按身份拒删冒名对象、`commit_staged` 不覆盖已有目标且只能提交一次、按身份删除。另核实：暂存目录被持有时，里面的条目不能按路径改名（`ERROR_SHARING_VIOLATION`），所以"被替换"用删除再新建来模拟。
  - 两个平台都新增 `prefix_tests`：未预留就写、0 字节、超过 4096、重复预留、写了数据后再预留、前缀长度不符、预留后从未写前缀就提交，都被拒绝；前缀计入字节数、不计入 checksum，落盘为"前缀 + 正文"；回读损坏（故障注入）在提交时被发现；拒绝后不留文件和临时文件。
  - 路径预算：Windows 上用真实目录链到不了 32000 单位上限（深度 128 × 单名最长 255，从测试沙箱的深度起算不够），边界由已有的 `budget_and_volume_unit_tests` 直接测 `admit_output_component`；POSIX 已有真实目录链用例。
  - 验证：MSVC Release 0 警告，`filesystem.safe_output` 连跑 5 次通过；MSVC ASan Debug 通过（运行要把 VC Tools `bin\Hostx64\x64` 加进 PATH，唯一警告是 ASan 下固有的 LNK4300）；WSL GCC Release 与 Clang ASan+UBSan（`build/p-asan`）0 警告、通过、无报告。CLion 诊断未做（CLion MCP 当前连不上）。
- **REV-002 第一轮 Required 整改（2026-12-12，主 Agent / Claude，用户"继续"；已提交 71f3404..4e0ced6）**：先核对审查报告剩余项在当前代码里是否仍然存在，存在的才改。
  - 3.2 第 5 项：`--recipe ""` 原来对 append / consolidate 意味着"沿用上一代配方"，现在三个打包命令都报用法错误（退出码 2）。
  - 3.2 第 6 项：Windows 的 `SetConsoleCtrlHandler` 改为 RAII 守卫（`CancelOnConsoleEvent`），命令结束时注销，不会在静态 `stop_source` 析构后被回调。
  - 3.2 第 7 项：`--jobs` 的 1–16 范围检查前移到参数解析之后、任何读写之前，对 compress / append / consolidate 也生效（原来要枚举整棵树或解完所有代才拒绝）。`--max-files` 早已在解析时检查，无需改。
  - 3.1 第 1 项：Windows 单文件输入的 `open_file` 用 `ReOpenFile` 取得独立的文件对象，不再用 `DuplicateHandle` 共享读位置。产品的 `compress` 只收目录，这条路径目前只有内部用到；新单测 `input_file_tests`（`solid.archive`）在旧代码上 2 处失败、修复后通过（本机 MSVC 实测）。
  - 3.1 第 3 项：打开归档时解 trailer、读代记录、建索引，`visit_files` 建帧成员表，以及写包后重读索引核对，内存不足时都返回 `resource_limit`，不再抛出 `std::bad_alloc`。没有做"先校验 Zstd 帧头再分配"：要在 `container.cpp` 里碰 zstd 头，违反 codec 边界（ADR-0003）；分配有 `max_trailer_raw` 上限，fuzz 侧 FIX-002 已处理。
  - 3.3 第 8 项：`CMakePresets.json` 里所有指定 C++ 编译器的预设都补了对应的 C 编译器，ASan 预设补了 `CMAKE_C_FLAGS`；`fuzz/CMakeLists.txt` 给 `seedarc_lzma_sdk_c` 加上与 libseedarc 相同的插桩（Linux `fuzzer-no-link` + ASan/UBSan，MSVC ASan + coverage）。注意：已有构建目录的缓存不会换 C 编译器，要删掉重配，例如 WSL 旧的 `build/clang-linux-fuzz` 用的是 gcc，`-fsanitize=fuzzer-no-link` 会直接报错。
  - 3.1 第 4 项（`decompress_solid_referenced` 单帧与字典 ID 检查）：核对后代码里已有 `ZSTD_findFrameCompressedSize` 与 `ZSTD_getDictID_fromFrame` 检查，不再存在。
  - 验证：MSVC Release 0 警告，CTest（除 `solid.many_files`）44 项中失败 1 项，是 `cli.round_trip` 里一条旧断言（期望核心库对 `--jobs 0` 的旧文案），改成新文案后 `cli.*` 16/16；WSL GCC Release 0 警告，`cli.*` 17/17；新预设配置的 WSL ASan 构建与 fuzz 构建都确认 C 编译器为 clang、SDK 的 C 代码带插桩，fuzz 两个目标 0 警告。ASan 全量（新预设 `clang-linux-asan-ubsan`，Debug，C 代码也带插桩，除 `solid.many_files`，`-j 6`）：32/32 通过，ASan / UBSan 报告 0，563 s。
  - 还没做（下一轮）：~~2.5 Windows `safe_output_tests` 单测~~（第二轮已补）；3.3 第 9 项的测试缺口；3.4 文档漂移；4.x 性能与加固项；`.gitignore` 卫生（要先问用户）。
- **DES-003 结项（2026-12-12，主 Agent / Claude，用户"好，按顺序开始吧"）**：
  - [ADR-0018](docs/decisions/0018-parallel-extract-verify.md)：解压 / 校验的并发策略、"线程数只影响速度"的承诺、默认 `auto`；`architecture.md`、`memory-safety.md` 补了指向它的说明。
  - ASan `solid.archive`：本机 WSL Clang Debug ASan+UBSan、限 3 核，571 s 通过、无报告；CTest 时限 900 → 2700 s。
  - CLion 诊断（CLion MSVC Debug profile `cmake-build-debug-vcpkg`，`errorsOnly=false`，逐个打开后查询）：DES-003 改过的 12 个 C++ 文件（`cli/main.cpp`、`core/solid/{decode,extract,solid_archive}.cpp`、`decode.hpp`、`solid_archive.hpp`、`safe_output_internal.hpp`、`fuzz/solid_fuzz.cpp`、`research/tools/decode_bench.cpp`、`tests/solid_{tests,format_tests}.cpp`、`solid_test_support.hpp`），没有错误。改了：`Staging::open` 设为 `const`（多个线程同时调用，只改各自的 lane）；4 处回调的 `Piece` 改为常量引用（少一次 `shared_ptr` 复制）；`(*result).error()` 改 `result->error()`。保留并说明：`std::stop_token` 按值传（标准库的惯例）；"移到内层作用域"指的是 RAII 故障守卫和线程池，移了会提前析构；头文件里 `<cstddef>` 等"可能未使用"的包含按"用什么就包含什么"保留；其余是 INFO 级风格提示和拼写。**没查到（CLion 中途断开）**：DES-002 改的 `core/filesystem/safe_output_{directory,posix_directory,posix_file,posix_tools}.inc`、`safe_output_posix.cpp`，以及 `tests/solid_archive_tests.cpp`、`tests/safe_output_posix_tests.cpp`；其中 POSIX 文件在 CLion 的 MSVC profile 下本来也不参与分析，要用 WSL 工具链的 profile 查。下次 CLion 连上时补。
  - 验证：MSVC Release 0 警告，`solid.archive` + `cli.*` + `golden.*` 21/21；WSL GCC Release 0 警告，同组 22/22；Clang fuzz 目标编译 0 警告，空语料冒烟 60 s、0 产物。WSL 的 `build/clang-linux-fuzz` 里 `seedarc` CLI 链接失败（库带插桩、CLI 链接没加 sanitizer），是该构建目录原有的问题，与本次无关，未修。
- **服务器清理（2026-12-12，主 Agent / Claude，用户"先清理服务器"，三个问题都选推荐项）**：用各任务客户端 `clean --receipt` 清了印度 `20261210T163050Z-4ed625fc`、`20261211T061809Z-81c24418`、`20261204T161550Z-533155d9`、`20261204T171732Z-14146a47`、`20261208T051305Z-26b2ba49`，us2 `20261211T065049Z-e4ecaa44`、`20261204T161534Z-134555bf`、`20261205T022103Z-fd6f125b`、`20261205T024613Z-2e9b8eb1`，hk1 `20261211T072221Z-80c8b773`（只删 work / tmp，保留 results、logs、状态）。印度被叫停的 `20261211T061208Z-a4c3b868` 没有 result.json，客户端拒绝 fetch（"Completion unknown"），按 clean 的同样范围手工删了 work（1.1 GB）和 tmp。删除了印度 `~/seedarc-data/holdout-r2/`（19 GB，H1–H6 已判定）和 hk1 `~/seedarc-data/hk1-pkg-20261211/`（12 MB 碎块）；fuzz 最小化语料不并进仓库（用户选择）。印度磁盘 29 G → 9.4 G 已用。印度 `apt-daily-upgrade.timer` 核对为 enabled / active，已重开。保留：固定工具链 `20261123T123105Z-d5596074`、印度 `~/seedarc-data/dev040/`、us2 `~/seedarc-data/dev040/`；印度三个无回执的旧任务 `20261113T063828Z-4d057dfe`（44K）、`20261113T063828Z-9f117ba7`（52K）、`20261124T051435Z-cef36683`（664M，结果早已取回）按用户"删掉三个"整个目录删除，印度已用 8.4 G。hk1 上已无带 work 的任务目录。
- **全项目综合审查 REV-002（2026-12-11，5 路并行静态审计 + 本机 Release 短测，结论 `REQUEST CHANGES`）**：[全项目审查报告](docs/review_results/SeedArc_全项目审查报告_2026-12-11.md)。发现 **Critical 6 项、Required 12 项**，关键阻塞包括：`validate_manifest_paths` 硬编码 M3 的 10 万条 / 16 MiB 上限使 v1 400 万文件契约失效、`train_dictionary` 累加溢出、`CMakePresets.json` fuzz 预设引用已删除目标、`solid_fuzz` 无界预分配与别名哈希放大、Windows `safe_output_tests` 缺失暂存/路径预算与 `prefix` 单测、`InputTree::open_file` 单文件 `DuplicateHandle` 并发偏移共享、`--recipe ""` 静默回退、`encode_frames` 持锁写盘，以及多处文档/ADR 与当前 `main` 漂移。`docs/users_idea/` 两份原稿 SHA256 复核未变（`368ad5b9…`、`550dd2ba…`）。
- **冻结格式 ADR-0017（2026-12-08 决定，2026-12-10 已随 `FRZ-001` 合并 `60297f0` 正式冻结；[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)）**：七项决定如下：
  1. 库版本并入映射修订：修订 4 = zstd 1.5.7 + liblzma 5.8.4 + LZMA SDK 26.06。解码永久有效，逐字节重现在绑定版本的构建上保证。
  2. 仍是版本 1，标志位 0 表示已冻结，实验包明确拒绝。
  3. 保留字段照原样冻结，新功能进 v2 及以后；确认在分卷、恢复、字典、加密之前冻结 v1。过滤器、按内容放帧这类编码端改进走新的映射修订，不需要新版本。
  4. 读取端上限作为最低接受范围。
  5. 元数据照现状。
  6. 金样本、坏包样例全套，冻结后 us2 fuzz 2 h。
  7. 扩展名 `.sarc`。

  另外两项：**时机**定在 tier-fix-r1 验证并提交、holdout-r2 评估之后；**CLion 诊断**改为冻结时做，要等本机测试恢复。
  **兼容方向**（用户"自古都是新的兼容旧的……新的程序打出来的包不一定要让旧的程序能解压"）：只承诺向后兼容；旧程序对新包明确拒绝，不读错。
- **本机测试暂停（2026-12-08 起，同日用户"现在本机暂时没什么事，可以做一些几个小时内的工作"后解除，几小时内的活可在本机跑；用户"本地就先不跑测试了，写进待办里面，然后把所有需要服务器上跑的都放到服务器上跑吧"）**：Windows / WSL 都不跑测试和测量；WSL 只编译（用户"可以 wsl 先编译"）。需要的检查改到服务器（印度测时间与内存，us2 做构建、sanitizer，hk1 做小内存与长 fuzz）。**本机待办**（解除暂停后补做）：
  - ~~tier-fix-r1 改动后的 MSVC Release 0 警告与全量 CTest~~ **已完成（2026-12-08，用户"现在本机暂时没什么事，可以做一些几个小时内的工作"后在本机跑）**：`build/msvc-sdk`（VS 2026）`--clean-first` 全量重编 Release，0 警告；全量 CTest 40/40 通过，420 s（`--parallel 8`；最长的是 `research.solid_recipe` 420 s、`research.core_identity` 260 s）。源码是工作区，即 tier-fix 加测试表修复（与 `b1d9a89` 相同）。日志在 git 忽略的 `research/local/tier-fix/msvc/`；
  - CLion 诊断（用户 2026-12-08 改为冻结时做，ADR-0017）。**tier-fix 部分已提前做（2026-12-08，用户"现在闲着没事，可以先做一些clion的诊断"）**：CLion 2026.3（CL-263.8311.200），MSVC Debug profile `cmake-build-debug-vcpkg`，`errorsOnly=false`，逐个打开后查询。查了 tier-fix 改过的 7 个 C++ 文件：`cli/main.cpp`、`core/include/seedarc/solid_archive.hpp`、`core/solid/{constraints,encode,tiers}.cpp`、`core/solid/encode.hpp`、`tests/solid_tests.cpp`。**0 个 ERROR**，WARN 共 12 条，警告确实返回了，所以覆盖有效。
    - 改了 2 条，都在 `tests/solid_tests.cpp`：`canonical_seed` 是 constexpr，运行期 check 恒真，改成 `static_assert`；`levels` 改为 `constexpr`。改后 MSVC 重编 `seedarc_solid_tests` 0 警告，`solid.archive` 通过。GCC 没有重编，下次服务器运行时会编到。
    - 不改 10 条，各有理由：
      - `encode.cpp` 的 4 条"移到内层作用域"：这些变量是线程间共享的，或者块后还要读；
      - `encode.cpp:344` 的 `f = 0`：每条路径都会重新赋值，保留初值是为了避免未初始化警告；
      - `solid_archive.hpp` 的 `<cstddef>`：第 110、117 行用到 `std::size_t`，按"用什么就包含什么"保留；
      - `main.cpp:438` 的 `std::stop_token` 按值传：这是标准写法，它本身就是轻量句柄；
      - 测试里的 3 条（`none`、`preset_whole` 的作用域，`views::keys`）：纯风格。
    - INFO 级（拼写、designated initializer、形参可设为 const）一律不动。冻结时其余文件仍要查；
  - WSL 工作树 `~/SeedArc-tune`（现停在 stash 提交 `b1d9a89`，Release、hk-cli、hk-fuzz 三个构建目录）和合成数据 `~/tune-data`（2.1 GiB），服务器验证结束后删。2026-12-11 用户同意，`~/tune-data`（实占 2.7 GiB，tier-fix 用的合成文件）已删；`~/SeedArc-tune` 仍在用（WSL 构建与测试），保留，现停在 `origin/main` 加本地改动。
- **holdout-r2 计划（2026-12-08，主 Agent / Claude，用户"先写1计划，然后34"；§7 四项用户"Yes, all four"全部采用推荐，计划已定；用户"Yes, go ahead"后脚本已写、数据集已在本机建好（2026-12-09）；**印度任务 `20261209T153353Z-3b859500` 已完成（12-09 15:34 – 12-10 10:04 UTC，退出码 0），结果已取回，H1–H6 全部通过**；远端任务已清理，数据目录按用户要求保留）**：[计划](research/ideas/holdout-r2.md)。
  - 被测的是 tier-fix 提交后的 core。H1–H5 原文照抄 r1，另加 H6：默认 `--jobs auto` 下，要么成功且峰值不超过可用内存，要么以退出码 5 拒绝，不能被 OOM 杀。
  - 数据仍分五个池，共约 4 GiB；抽取盐换成 `holdout-r2:`，并排除 r1 和全部已有清单里的内容。在印度跑，约 5.5 h。
  - 已定：与 r1 同源；large 池排除内存快照和休眠文件，大小放宽到 1–3 GiB；不做外部参照（交给 7-Zip 实验）；加 H6。
  - 已写：选择脚本 `research/scripts/holdout_r2.py`，测量和判定脚本在[实验目录](research/experiments/20261208-holdout-r2-main-001/record.md)（判定脚本用伪造数据自检过）。
  - **上传与运行（2026-12-09）**：用户用 PikPak 客户端上传 12.1 GB，印度用 aria2 16 连接经 WebDAV 下载，27 min，SHA256 全部一致（aria2 经用户同意用 apt 装在印度上）。large-file 在任务之外解到只读的数据目录，任务只读它（20 GiB 任务磁盘上限）。细节见实验记录。待办：任务结束后 fetch、判定。印度上的 `~/.netrc` 按用户意思保留。
  - **数据集已建，第 2 次**（[记录](research/datasets/holdout-r2.md)，2026-12-09）：第 1 次（3.67 GB）混进了工艺厂文件以及 tt、星闪的文件，已封存不用。
    - 用户决定：large 不限于单文件；排除工艺库目录；tt 和星闪相关的一切不离开本机。
    - 按修订 2 重建：7 个池（4 个小池，加上 large-file、large-unpacked、large-folder），55 890 个文件、17.0 GB，`--check` 通过。新的排除规则核对过，没有漏网的。
    - NDA 问题已解决：EDA 是用户自己的作业，可以上传。上传前还要定：规模是 r1 的 4 倍，上传约 2 h，印度运行时间要重估（印度磁盘剩 65 GB）。
    - **上传方式（用户 2026-12-09 要求届时提醒）**：直传约 2 MB/s，太慢。用户用 256 MiB 随机文件（`research/local/gdrive-test/`）自己测了 Google Drive，结果"还是不行"（没有给出数字）。
      - **最终改用 PikPak**（用户："pikpak很快…还支持webdav"）：本机 → PikPak → 印度。两头都用 rclone 的 `pikpak` 或 `webdav` 后端，外面套 `crypt`。账号由用户自己填，我不经手；用完从服务器删除配置。
      - 百度网盘 + BaiduPCS-Go 作为后备（用户是 SVIP），下面几条是当时为它记下的。
      - 届时要定：在 `~/bin` 安装第三方程序，需要用户同意，并固定版本和校验和；登录（BDUSS）由用户自己完成；用户是 SVIP，没有限速，单文件上限也高，ISO 不用切分，但跨境到印度这一段仍要实测；上传前加密，服务器上核对 SHA256；每一段都计时。
  - 已完成：冻结点 `9a6ef4f`；`cases.json`、打包与任务脚本 `4d66c7a`；上传与启动记录 `fce2f94`。下一步：任务结束后按 [HANDOFF §4.4](HANDOFF.md) 取回（先问）、判定、写结果。
- **不出本机的数据（2026-12-09，用户决定，同日两次更正后的最终版）**：`Desktop/tt` 和星闪相关的一切是公司的材料，不上传到本机以外；`Desktop/EDA` 是用户自己的作业，可以上传。r1 曾把其中 580 个文件（约 71 MB）随数据传到印度；用户同意后已删除印度上的 `~/seedarc-data/holdout-r1/`（2.45 GB），核对已不存在。见 [r1 记录](research/experiments/20261206-holdout-r1-main-001/record.md)。另有两个疑似 VPS / VPN 配置文件曾在其中，建议用户考虑更换相关凭据。
- **重复清单与 us2 的 zstd（2026-12-08，同一请求，只读检查）**：
  - `append-large-dev` 实验下的三份 `manifest.tsv` 和数据集里的 `dev-linux-512.tsv` 内容完全相同（SHA256 `8ea19a4d…`，4 354 583 B）。
    - Git 里只存了两个对象：三份实验副本共用一个 blob（CRLF，属性 `text` 未设），数据集那份是另一个 LF blob（4 324 449 B）。所以对仓库体积的影响只是多存了一个约 4.3 MB 的对象。
    - 实验目录是证据，按瘦身指导 §1 不动，**建议不去重**。
    - `solid-mixed-version-dev-r1/v1.tsv` 和对应实验里的副本也相同，但两者本来就共用同一个 blob，零成本。
  - us2 有系统自带的 zstd 1.5.5，7-Zip 对照可以直接解数据，不用补。us2 内存 1 949 MiB，另有 2 GiB swapfile，这说明 P8 时 smallest 能打包，很可能是靠了 swap。
- **源文件拆分第二轮（2026-12-08，主 Agent / Claude，用户"就是代码源文件，先定个计划吧，之后肯定是要拆分的"；只有计划，未开始，未提交）**：计划写在 [源文件瘦身指导 §8](docs/source-slimming-guide.md#8-第二轮2026-12-08-定计划未开始)。门槛：超过 800 行要拆，600–800 行观察。
  - ~~REF-002 `tests/solid_tests.cpp`（1250 行）~~ **已完成（2026-12-09，`17b910d`，用户"提交，然后继续吧"）**：拆成同一个测试程序的 4 个文件（369 / 324 / 393 行，加上 199 行的头文件），CTest 名 `solid.archive` 不变。搬家核对：892 行，多出 0 行，丢失 0 行；`check` 调用前后都是 185 个。MSVC Release 和 WSL GCC Release 都是 0 警告并通过；Clang ASan + UBSan（`detect_odr_violation=2`）通过。CLion 诊断留到 v1 冻结时统一做。
  - REF-003 `safe_output.cpp`（1245 行）和 `safe_output_posix.cpp`（1000 行）：**已做，未提交**（2026-12-11，主 Agent / Claude，用户"123都可以"）。改用片段法：原样剪成 6 个 `.inc`，主文件 1245 → 290、1000 → 148 行；做法与原计划不同的理由见[瘦身指导 §8.4](docs/source-slimming-guide.md)。证据：把片段放回原位后与拆分前逐字节相同；搬家核对 1813 行、0 / 0；MSVC Release 0 警告、全量 CTest 44/44；MSVC ASan `filesystem.safe_output`、`solid.archive` 2/2；WSL GCC Release、Clang ASan+UBSan 0 警告，GCC 全量 CTest 45/45，ASan 下 `filesystem.safe_output`、`solid.archive`、`fuzz.replay.path`、`fuzz.replay.solid` 4/4。**未做**：TSan（WSL 没有 TSan 构建）、fuzz 短跑（WSL 的 `build/hk-fuzz` 是旧的坏目录，链接失败，与本改动无关）、CLion 诊断（连接不可用）。
  - REF-004 研究片段 `append4_container.hpp`（1090 行）：可选。
  - 不动：`g5_study.cpp`（用户规定）、`check_solid_recipe.cmake`。
- **tier-fix-r1：修 H3 较快档、H5 打包内存、hk1 OOM（2026-12-08，主 Agent / Claude，用户"先修吧，然后放到服务器上测吧"，印度、us2、hk1 三台服务器验证都已完成，已提交 `322284c`）**：[实验记录](research/experiments/20261208-tier-fix-main-001/record.md)，[ADR-0013 修订 3](docs/decisions/0013-preference-tiers.md)。不改格式，不动 Seed 映射修订 4。本机 MSVC：0 警告，全量 CTest 40/40（见本机待办）。
  - 印度第 1 次（`20261207T174741Z-63990f2b`，退出码 0，23:36 UTC 结束，已取回并清理）：H3 按预先登记的规则选 **zstd-15**（all 树 27.7 s / 89.44 MB，难压池 8.4 s，常规档 37.8 s，zstd-17 64.2 s）。H5：修订 1 在 1 GiB 整帧上偏低（估 3.93 GB，实测 4.30 GB），原因是漏了校验阶段 LZMA2 解码器的整帧字典；其他情形偏高 1.2–1.3 倍；小文件三行因父进程峰值被继承而无效。
  - 已改（未提交）：较快档 → `solid/zstd-15/g1-r0/frame-32MiB/dedup`（trailer 用映射默认 19，映射表未改）；约束规则修订 2（`solid::worker_pack_memory` = F + max(编码, 校验)，`--max-pack-memory` 另加 64 MiB）；可用内存取物理内存与 cgroup v2 `memory.max` 的小者，`--jobs auto` 下一个 worker 都放不下时以退出码 5 拒绝。测试与 CMake 检查脚本已同步。WSL 编译通过（GCC 15 Release、hk-cli、hk-fuzz，0 警告；GCC 先报了一处 `std::min` 类型不一致，已修）。
  - **服务器验证运行中**（用户 2026-12-08"Upload all three"，2026-12-08 05:13 UTC 起；输入都在 git 忽略的 `research/local/`，源码 zip 1 546 748 B，`a1c5a9d0…`，来自 stash 提交 `b45f487`）：
    1. 印度第 2 次 `20261208T051305Z-26b2ba49`：**失败**（05:15 UTC，退出码 1），短 CTest 里 `solid.archive` 的各档 trailer 级别表漏改（还写着较快档 9），H5 没跑到。测试已改、WSL 编译通过；重跑用 `b1d9a89` 的源码（`research/local/tier-fix/india3/`）：用户"Upload and rerun"后上传（4 个文件，含 prepare 11.4 s），任务 `20261208T052915Z-1427b604`，05:29 UTC 启动，预计约 1.5 h；**实际 10:44 UTC 结束，退出码 0，用时 5 h 15 min**。已取回（18 758 B，14.9 s），远端已清理（用户"Clean it"）。构建 0 警告，短 CTest 37/37。**H5 复核按预先登记的三条全部通过**：`--jobs 1` 的 9 行估计都不低于实测（最紧的 9e 整帧 1.013，余量约 58 MB）；最小档整帧 1.101 ≤ 1.25；三个 `--max-pack-memory` 情形的峰值都在约束内。只是同一份合成数据，独立评估要等 holdout-r2；us2 的全量 CTest 和 ASan 里 `solid.archive` 也会因这一处报失败，其余检查照常有效；
    2. us2 `20261208T051329Z-bafeda58`（独占，上限 5 h，磁盘 4 GiB；4 个文件，7.9 s）：P8 去掉 fuzz，GCC 全量 CTest + 拆分树哈希，ASan+UBSan，TSan。**已结束**：06:01–07:28 UTC，退出码 1，已取回（15 923 B，10.2 s），远端已清理（用户"Clean it"）。
       - GCC 40/41（2 004 s）、ASan+UBSan 27/28（报告 0）、TSan 4/5（报告 0），三处都只有已知的测试表失败，构建都是 0 警告。
       - 拆分树 fastest、medium 哈希与 MSVC 参照相同。**新发现**：smallest 在 us2（1 949 MiB）上被新的 `--jobs auto` 规则以退出码 5 拒绝（估计 2 443 MiB），而 P8 时同一棵树能打包（112 s）。这是行为变化。按印度 H5 的比值倒推，实际峰值约 1 930–2 220 MiB；**用户决定维持拒绝，不放宽（"Keep it"）**，以后 us2 拆分树核对里 smallest 加 `--jobs 1`。详见[记录](research/experiments/20261208-tier-fix-main-001/record.md)；
    3. hk1 第 2 次 `20261208T051347Z-710cd9b5`（共享：内存 600 MiB、swap 512 MiB、CPU 90%，上限 18 h；4 个文件，6.8 s）：小内存五档（预期较小、最小档以退出码 5 拒绝），然后 fuzz `solid` 12 h、`path` 1 h，预计约 14 h。 **已结束（2026-12-08 19:09 UTC，退出码 0），2026-12-09 已取回（190 894 B，14.4 s），通过**：前三档往返逐字节相同；较小、最小档以退出码 5 拒绝，按 cgroup 的 600 MiB 判断；fuzz 0 个产物。任务脚本被启动过两次，不影响判定。原因 2026-12-10 查明：06:03:55 unattended-upgrades 升级了 libexpat1，needrestart 把用到旧库的服务连同 injob 单元一起重启（同一秒还重启了 ModemManager、polkit），见记录。印度的配置与 hk1 相同，正在跑的 holdout-r2 也有同样的风险。用户 2026-12-10 定：长测试期间由用户自己在服务器上执行 `sudo systemctl stop apt-daily-upgrade.timer` 暂停自动升级，不加 needrestart 例外。**holdout-r2 跑完后（取回结果时），必须提醒用户在印度执行 `sudo systemctl start apt-daily-upgrade.timer` 重新开启。**远端已清理（2026-12-09，用户"Clean it"）。
  - holdout-r2 已评估：**H1–H6 全部通过**（2026-12-10 取回判定，[结果](research/experiments/20261208-holdout-r2-main-001/record.md)）。H3、H5 在独立数据上通过。
- **用户可感知速度 perceived-speed-r1（2026-12-10，主 Agent / Claude，用户"先写测量计划"，计划已定；冒烟查出的 Linux 100 ms 退出等待已修（`b3c22b2`，用户"先修再测"）；印度第 3 次运行 `20261211T061809Z-81c24418` 已完成并取回（H1、H2、H4 成立，H3 不成立），结果已提交（`7403706`）；印度上这三个任务目录 2026-12-12 已清理（用户"先清理服务器"），[记录](research/experiments/20261210-perceived-speed-main-001/record.md)）**：[计划](research/ideas/perceived-speed-r1.md)。用户说列清单、预览、解压"就是用户实际上能感知到的部分，实际上也是优化的重点"。只量不改：`list`、单文件 `extract`、全量解压（拆成读、解码、写出加核对）随档位和文件数的耗时，与 `7zz l / e / x` 对照；预先登记 H1–H4。用户"都按推荐"：印度（holdout-r2 跑完并清理之后），单独跑，不做 100 万文件，测冻结分支合并之后的版本。跑之前要上传 `7zz`（如印度上已没有）和源码 zip，届时逐次征得同意。
- **7-Zip 五档对照计划 sevenzip-levels-r1（2026-12-08，主 Agent / Claude，用户"先写7zip五档对照的实验计划吧"，计划已定，未运行）**：[计划](research/ideas/sevenzip-levels-r1.md)。目的（用户）："不是为了宣传，而是为了看看我们离一个正式的产品还有多远"。7-Zip 26.06 的 `-mx=1/3/5/7/9` 对 SeedArc 五档，比体积、打包速度、解压速度和内存。数据是 dev 树 `all`、`cargo`、`rustup` 和合成的难压池；默认线程测 3 次，单线程和 `-mf=off` 各测 1 次。印度和 us2 各跑一遍（用户"加上cargo，跑3次，us2也跑一遍"），印度估计约 5 h。脚本已写好，本机 WSL 冒烟通过（[记录](research/experiments/20261208-sevenzip-levels-main-001/record.md)）。**us2 运行（2026-12-11/12）**：dev 数据已放到 us2 的 `~/seedarc-data/dev040/`（只读）；任务 `20261211T065049Z-e4ecaa44` 测的是 `914bc33`，被 `run.py` 自己的 9 h 上限截停（退出码 1，不是崩溃），只做完 A 组第 1 轮；卡在 7-Zip `-mx9` 压 hard 树（us2 只有 2 GB 内存，疑似换页，未测）；smallest 因内存被拒是预期的。结果已取回并写进记录"结果（2026-12-12 取回）"，原始数据在 `results/us2-20261211/`。远端任务 2026-12-12 已 clean。**未决**：要不要、在哪里重跑（建议换内存更大的机器，或去掉 hard 树的 `-mx9` 并给每一步单独设时限；被测版本应换成 DES-003 之后的 main，否则解压一列没有意义）；印度那一轮还没跑。
- **hk1 小内存五档 + 长 fuzz（2026-12-08，主 Agent / Claude，第 1 次判定缺陷，第 2 次通过）**：[实验记录](research/experiments/20261208-hk1-lowmem-fuzz-main-001/record.md)。任务 `20261207T175212Z-5dd1a231`：fastest、faster、medium 往返成功（峰值 106 / 123 / 414 MB）；**较小档被 600 MiB cgroup 的 OOM 杀掉**，fuzz 未开始。已取回并清理。修复见上一条。
- **冻结前动态检查 P8（2026-12-07，主 Agent / Claude，已完成，退出码 0）**：us2 任务 `20261207T173433Z-0cf08855`，源码 `3420fbb` 加偶发失败修复（`c78e83a9…`）。GCC 14 Release 0 警告、全量 CTest 41/41（2 123 s），拆分树与 MSVC 修订 4 哈希一致；ASan+UBSan 28/28（2 831 s），0 报告；TSan 5/5，0 报告；fuzz `solid` 7 200 s 1 403 758 次、`path` 600 s 1 563 300 次，0 产物。结果 211 620 B 下载 10.8 s，在 `research/local/us2-task/p8/`。**不是冻结那一版的检查**：冻结会改头部字节，到时要重跑。
- **`solid.archive` 偶发失败查明（2026-12-07，主 Agent / Claude，用户"Chase the flaky test"，已修好，未提交）**：测试本身的问题，与格式和产品代码无关。
  - 复现：本机 Release 共跑 350 次，失败 2 次（顺序运行 150 次里 1 次；每次复制新二进制运行 100 次里 0 次；4 路并行 100 次里 1 次）。两次的断言都是"the extracted tree equals the input"。
  - 定位：给测试加了诊断，第 155 次捕获到失败。多出来的是**输入树**一侧的 `INNER.SARC.tmp`，打开时报 errno 2。它出现在测试用 `fs::remove` 删掉 `tree/inner.sarc` 之后。这就是 DEV-011 记过的外部条目：删除后短暂列出的"原名大写 + `.tmp`"，永远打不开。产品侧的 verify、解出的文件数和目录数都正确。
  - 修复（只改 `tests/solid_tests.cpp`）：
    - `snapshot()` 与 `file_times()` 跳过已消失的名字（`test_fixture::vanished`，与 DEV-011 的规则相同）；
    - `read_all` 打不开文件时打印一行说明，不再默默返回空内容；
    - 树不一致时，逐项列出不同的条目和两边的大小。
  - 验证：MSVC Release 0 警告；修复后连续 1 000 次（顺序与 4 路并行交替）0 失败，用时 1 557 s，按修复前的失败率预计约 6 次；CTest `solid.archive` 通过。没有跑 Linux 构建：改动只调用已在 Linux 上用过的 `vanished()`，下一次 us2 或印度构建时会一并覆盖。
- **留出集 holdout-r1（2026-12-06，主Agent/Claude，用户"Plan the holdout"，数据已建，未运行，未提交）**：[数据集](research/datasets/holdout-r1.md)，用户"Build the manifest"后由 `research/scripts/holdout_r1.py` 建成：五个池共 27 037 个文件、4 294 804 663 B，与 `research/datasets` 下全部 61 份清单按内容不相交（排除 0 个），路径检查和生产清单检查通过，`--check` 通过；本地副本在 git 忽略的 `research/local/holdout-r1/`。large 池取到一个 2 GiB 的 `.vmem`，用户看过隐私风险后"保留 .vmem"：[计划](research/ideas/holdout-r1.md)。评估对象是 `1397340` 的五档与约束规则，评估前不再改。预先登记 H1 正确性、H2 体积有序、H3 时间有序、H4 不可压不膨胀、H5 约束上限兑现（实测峰值内存），外加 7-Zip / zstd CLI 参照（只报告）。用户定：数据"本机三处 + E 盘"（五个池约 4 GiB，含 ≥ 1 GiB 大文件，与 dev 按内容哈希不相交，不用 Rust / Cargo 目录和人名照片目录）；在印度跑（用户："印度服务器完全是我个人的"），上传仍逐次征求同意；范围"H1–H5 + 7-Zip/zstd 参照"。计划、脚本和清单已提交为冻结点 `3420fbb`。印度任务已写好（[实验记录](research/experiments/20261206-holdout-r1-main-001/record.md)，未提交）：数据已打成五个 `tar.zst`（合计 2 446 029 142 B，读回核对通过），源码 zip 231 个条目，本机合成数据试跑通过；preflight 空闲 64.7 GiB、没有运行中的任务。风险：最小档在 large 池上打包估计 5.63 GiB，而印度内存只有 5.8 GiB。
  - **运行中**（用户 2026-12-06 "Upload, with 7zz"）：
    - 7-Zip 26.06 官方 Linux 版已下载（SHA 记在实验记录），只取出 `7zz`。
    - 数据用 rclone 上传到印度 `~/seedarc-data/holdout-r1/`：8 个文件 2 448 907 166 B，1 177.6 s（2.08 MB/s，走的是本机代理绕美国的路；用户已改代理，对这次不生效），哈希核对通过。
    - 任务 `20261207T030333Z-3d658f42`（印度，独占，24 h，磁盘 10 GiB；prepare 上传 7 个文件 1 565 805 B，6.1 s；回执在 `.in-tasks/`）于 2026-12-07 03:04 UTC 启动。
    - **第 1 次运行中断（2026-12-07 03:26 UTC，22 min）**，原因与 SeedArc 无关：
      - 构建 0 警告，短 CTest 通过，规则选择与 Windows 一致。
      - text 池最快、较快、常规、较小四档打包、verify、extract 都通过，逐字节一致。
      - 最小档打包完成（单元内存峰值 4.1 GiB，没有 OOM），之后任务被中断。
      - 根因（journalctl）：`in-long-task` 托管脚本 `remote_job.py` 的磁盘监视每 2 s 遍历任务目录，一个文件在列出与 `lstat` 之间被删除，抛出未捕获的 `FileNotFoundError`，托管进程以 1 退出，systemd 随即结束整组进程，没有写 `result.json`。
      - 已修补用户级 skill 的托管脚本：改用 `os.walk`，逐个 `lstat`，消失的文件跳过。
      - 经用户同意取回 4 个日志（10 054 B，每个约 8 s，记入 transfer-log），存放在忽略目录 `research/local/holdout-r1/fetch-fail1/`。
      - 这次没有得到 H1–H5 的判定，只是工具故障；四档的结果不作为评估结果，重跑时从头再跑一遍。
    - **第 2 次运行中**（用户 2026-12-07 "Rerun and clean"）：
      - 任务 `20261207T055235Z-433d66cb`（独占，24 h，磁盘 10 GiB），输入与第 1 次相同，带修补后的托管脚本；
      - prepare 上传 7 个文件 1 565 805 B，用时 5.9 s；
      - 05:53 UTC 启动；软超时 8 h，硬超时 24 h。
    - 第 1 次的任务目录已清理（用户 "Fetch and clean"）：
      - 先 `fetch` 了结果包：1 439 653 B，13.3 s，SHA256 `79521cce…`，已记入 transfer-log。事前估的是约 70 KB，漏算了 `results/inputs` 里那份 1.5 MB 源码 zip 的副本。
      - 结果包存放在忽略目录 `research/local/holdout-r1/fetch-fail1/bundle/`。
      - `clean` 删掉了 work 和 tmp，保留 results 和 logs。
    - **第 2 次完成**（7 h 42 min，退出码 0）：
      - 用户同意后取回 1 452 985 B，11.2 s，已记入 transfer-log；随后 clean。
      - 结果和判定已写进实验记录与 `results/`（未提交）。
    - **判定：H1 通过、H2 通过、H3 不通过、H4 通过、H5 不通过。**
      - H1：65 次全部逐字节往返通过。
      - H2：只有 text 池"常规 < 较小"倒挂 0.24%，在容忍范围内。
      - H3：binary 和 media 池上，较快档（zstd-17）比常规档慢 40% 和 79%，而且包更大。
      - H5：40 个情形中 1 个超限。large 池 `--max-pack-memory 4GiB` 选出 frame-whole，处理 1 GiB 帧，实测 4.01 GiB，超出 0.24%；core 的估计是 3.66 GiB，偏低约 10%。
      - 参照：最小档对 7-Zip `-mx=9`，text 小 0.8%，redundant 小 0.2%，large 大 0.09%，binary 大 3.4%（推测是 7-Zip 的 BCJ 过滤器）。
    - **待用户决定**：
      - 较快档在难压数据上是否要调整（档表不冻结）；
      - 打包内存估计是否要加余量（约束规则要开新修订）。
      - 按约定，改动后不能再用这份留出集声称通过。
      - 这两项都不影响格式，H1 通过，所以留出集这一条已不阻塞冻结。
- **约束规则与 T4（2026-12-06，主Agent/Claude，用户"继续吧"，已完成，已提交并推送：`1397340`（core）、`d86cd00`（T4 + docs）；快解压帧用户 2026-12-06 定为保留 128 MiB）**：用户选 "All four"、"Largest frame ≤ Z"、"New separate option"、T4 "India"。四条规则已在 core 实现（[ADR-0013 修订 2](docs/decisions/0013-preference-tiers.md)，规则修订 1）：`--fast-decode`（常规档换 zstd-19 / 128 MiB，最小、较小报错）、`--max-extract`（帧）、`--max-decode-memory`（帧；核对代码后改为降帧而非字典）、`--max-pack-memory`（先字典后帧，兼作 worker 预算）。
  - 验证：MSVC Release 0 警告；短 CTest 27/27（新增 `constraint_tests`、`cli.constraints` 与用法用例）。长测试与 Linux / sanitizer 后来都补跑并通过（见下面 us2 与本机全量 CTest 一条）。未跑：CLion 诊断（按约定延后到发布前）。
  - T4（用户"Approve, run it"，"Yes, upload and start"）：[记录](research/experiments/20261206-t4-constraint-rules-main-001/record.md)，8 个情形、22 个配方、三棵 dev 树，判定"规则选出的不超过最好邻居 1%"。研究工具加只读命令 `recipe-estimate`。已结束：印度任务 `20261206T125653Z-679403a6`（独占，上限 12 h；上传 5 个文件 1 570 296 B，45.3 s；回执在 git 忽略的 `research/local/t4/`）。
  - **T4 结果（2 h 6 min，退出码 0，取回 1 444 876 B / 24.2 s）**：Linux 上 8 个规则选择与 Windows 一致；66 次打包全过、规则选出的都 verify 通过。24 个"情形 × 树"20 个在 1% 内。超过的：快解压换的 zstd-19 用 128 MiB 帧比 256 MiB 大 4.5%（all）/ 6.0%（rustup），256 MiB 时 73.27 MB 与常规档相当但打包慢约 1.7 倍，且提取粒度与解压内存翻倍——**用户 2026-12-06 定为保留 128 MiB**（"保留 128 MiB"），规则修订号仍为 1，代码不变，已记入 ADR-0013 修订 2 与 T4 记录；64 MiB 帧比 32 MiB 大 2.0%（只在 all，T2 已知的帧边界现象），按"取最大帧"保留并写明原因。解压 / 压缩内存规则都是最小或持平。印度任务已清理。
  - 同时（用户"都跑吧"）：us2 任务 `20261206T134029Z-d6ce1437`（独占，上限 4 h）跑 GCC Release 全部相关测试和 split 哈希、Clang ASan+UBSan 全部产品测试、TSan（含 `cli.constraints`）；上传 4 个文件 1 555 871 B，24.5 s。**结果（46 min，退出码 0，经用户同意取回 15 003 B，9.2 s）**：GCC 14 Release 0 警告，25/25 通过（含 `research.core_identity` 615 s、`solid_recipe` 1011 s、`cli.constraints`）；三档 split 哈希与 MSVC 修订 4 参考一致；Clang 20 ASan+UBSan 0 警告，产品测试 27/27，split fastest 一致，sanitizer 报告 0；TSan 5/5，报告 0。任务临时文件已清理。本机 `msvc-sdk` 树（含研究工具）全量构建 0 警告，全量 CTest 40/40 通过（769 s，含 `research.core_identity`、`solid_recipe`、`lzma_sdk`、`codec_probe`）。
- **E2 打包时间能不能预测（2026-12-05，主Agent/Claude，用户"继续吧"，用户"Approve, run it"后运行，已完成，判定不通过）**：用户选定模型"字节数 + 文件数"、判定"45 个情形中至少 90% 在 ±30% 以内且没有超过 2 倍的"、范围"印度 + 本机"。方案见 [记录](research/experiments/20261205-e2-time-predict-main-001/record.md)：每台机器在三棵确定性生成的校准树上拟合 t = a·字节 + b·文件，再预测 dev 三棵树（两台机器）和三组本机个人文件（只在本机）的五档整包时间，每个情形 3 轮取中位数。T4 要等约束规则写成代码，排在 E2 之后。
  - **结果：不通过**。45 个情形只有 14 个（31%）在 ±30% 以内（印度 5/15，本机 9/30），最差本机视频 smallest 比值 6.46。fastest、faster 两档大致可用（18 个中 14 个在内）；medium、smaller、smallest 全部高估 59%–546%，连校准树都拟合不上（大文件树每字节慢 2.5–3 倍）。猜想：慢档耗时取决于数据可压性，两项模型看不到。按事先约定，r1 §3 的"打包时间上限"约束不提供。用户 2026-12-05 进一步决定**彻底放弃**（"这个估计是做不到的，bandizip显示的时间都是不准的"），不再试抽样试压等估计方法；打包时只显示已处理字节和已用时间，不显示剩余时间。已记入 r1 §3。
  - 运行：两边全部退出码 0、`verify` 全过；印度任务 `20261205T114757Z-142d01eb`（独占，2 h 46 min，构建 0 警告、短 CTest 36/36；只上传源码 zip 和脚本，5 个文件、1 556 651 B，用 7.1 s）；结果包 1 438 036 B 经用户同意取回，用 19.7 s，SHA256 核对通过，回执在 git 忽略的目录。本机测量约 2 h 10 min。
  - 印度任务的 work/tmp 已清理；已提交 `4523caf`、`d5a171c` 并推送。
- **P7 第二批：追加、合并、选择解压（2026-12-05，主Agent/Claude，用户"开始吧"，已实现，已提交 `8ff9621` 并推送）**：用户四个问题都选推荐项：
  - 追加写成新文件（"New file"）；
  - 路径冲突拒绝（"Refuse"）；
  - 新一代默认沿用上一代配方、可另选（"Last gen's, or choose"）；
  - 解压可选文件和目录（"Files and folders"）。

  格式扩展写成 [ADR-0016](docs/decisions/0016-appended-generations.md)（已接受，格式仍未冻结）。users_idea 两份原稿哈希与快照一致（`368ad5b9…`、`550dd2ba…`）。
  - **已实现**：
    - 格式版本 1 加多代：每代有自己的 GEN 记录、配方、分组和帧，trailer 逐代列出，每帧带代号；读取端逐代检查，去重别名不跨代，整包做路径清单检查。
    - `append_tree` / CLI `append`：旧帧先解码核对再原样复制，旧包不动、不留死字节。冲突（同路径、只差大小写、文件与目录相撞）在写出之前报 `output_conflict`。
    - `consolidate_archive` / CLI `consolidate`：先解到新包旁的私有暂存目录（子目录 `tree`，原因见 ADR "后果"），再按旧索引的 mtime 打包；发布前核对路径、大小、CRC32C、mtime 和空目录与旧包完全一致；暂存树不论成败都按身份删除。
    - `extract_archive(…, paths)` / CLI `extract 包 -o 目录 [路径...]`：只解码含选中文件的帧，未知路径和空路径在写出之前拒绝。
    - describe 的 JSON 加 `generations`。
  - **已验证**：
    - MSVC Release 0 警告（中文输出里的"警告"也查过）；本机全量 CTest 26/26。这个构建没配置研究工具，所以没有 `research.*`。
    - `solid.archive` 的"代"组：
      - 追加：线程数无关；旧部分逐字节相同；三代往返；第三代用自己的配方，trailer 级别 3。
      - 6 种拒绝；选择解压。
      - 合并：等于对解出的树做 `pack_tree`；单代包用原配方合并，字节与原包相同；另选配方；不覆盖已有输出；无残留。
      - 8 种跨代的索引改坏都被拒绝。
    - `cli.generations` 中合并与 `compress` 的 SHA256 相同。
    - P6 的 4 个版本 1 样本仍能 `verify`；fuzz 语料加三代样本 `core-v1-generations.sarc`，replay 通过。
    - 单代字节不变：`split_tree.py` 最快档和常规档的包与修订 4 的 MSVC 参考哈希相同（`e2a6d77e…`、`5d490a7a…`；常规档打包 20.0 s），包在 scratchpad，测完已删。
    - 过程中修了一处问题：合并第一次在 Windows 上报 error 32。暂存目录根的句柄带 DELETE 权限，而输入树打开根目录时有意不给 FILE_SHARE_DELETE。改为在暂存目录的子目录里解出和打包，两边的共享规则都没有放宽。
  - **未做**：
    - `research.core_identity`：这次没改帧编码，在含研究工具的构建里才跑得到，约 4–10 min。
    - Linux GCC 与 ASan/UBSan、TSan：要上传源码，需要用户同意。
    - CLion 诊断：按约定放到发布前。
  - **远端（用户 2026-12-05 "都可以"，结果已取回、全部通过）**：us2 任务 `20261205T101946Z-02df0648`（独占、3 h）。
    - 源码 zip 由 `8ff9621` 经 `git -c core.autocrlf=false archive` 打成，含 `.gitattributes`，UCD 数据为 LF：231 个条目，1 537 594 B，SHA256 `ce63192b…`。连同 task.sh 等 4 个文件共 1 549 400 B，上传用 15 s。
    - 内容：
      - GCC 14 Release 0 警告；crc32c、solid.archive、cli.*（含新的 `cli.generations`）、fuzz.*、research.core_identity / solid_recipe / lzma_sdk / append4_fuzz_replay；`split_tree.py` 三档对修订 4 的 MSVC 哈希。
      - ASan+UBSan 全部产品测试和 `split_tree.py` 最快档；core_identity 这次不在 ASan 下重跑，因为帧编码没改。
      - TSan：solid.archive、cli.round_trip、cli.tiers、cli.generations。
    - 输入与回执在 git 忽略的 `research/local/us2-task/p7/`。
    - **结果**：10:20–11:06 UTC，用时 46 min，exit 0，日志没有截断。用户 "Yes, fetch it" 后取回 14 872 B，用时 8.9 s，SHA256 `c29a1040…` 已核对，存 `research/local/us2-task/p7/fetched/`；远端 work 已 clean，结果和日志保留。工具链：GCC 14.2、Clang 20.1.2、CMake 3.28.3。
      - GCC 14 Release 0 警告，24/24 通过（含 `cli.generations`、`cli.posix_refusals`；`research.core_identity` 616 s、`research.solid_recipe` 1 056 s）。
      - `split_tree.py` 三档与修订 4 的 MSVC 哈希相同（最快 `e2a6d77e…` / 3、常规 `5d490a7a…` / 9、最小 `ba113102…` / 19），所以 Linux 上单代字节也没变。
      - ASan+UBSan 0 警告，产品测试 26/26（`solid.archive` 252 s，在 900 s 以内），`split_tree.py` 最快档对哈希，sanitizer 报告 0。
      - TSan 0 警告，4/4（`solid.archive` 79 s），报告 0。
  - **下一步**：E2、T4、留出集、冻结格式。
- **Seed 映射修订 4：每个 32 位值都能用（2026-12-04，主Agent/Claude，ADR 已接受，已实现，2026-12-05 提交 `27c4dbc`，未推送）**：用户同日定方向——"随机抽到的编号一定能用"、配方数应远小于种子数、可以多个种子对应一个配方、手动选选项时生成最小的种子。草案 [ADR-0015](docs/decisions/0015-dense-seed-mapping.md)：合法配方稠密编号为 0 到 N − 1（手算 N = 74 472，实现时穷举确认），任意 Seed 取 s mod N，规范 Seed 即编号；配方变了就开新修订；trailer 级别表不变。用户同日选"Store canonical"：归档存规范 Seed（ADR 第 8 条）。修订 3 连同固定样例一并删去（用户同日 "Yes, drop it"；已有的研究结果保留为历史数据）。**实现**（用户 "Yes, start it"，细节见 ADR-0015 "实现"一节）：
  - `core/solid/recipe.*` 稠密编号，N = 74 472 由穷举测试确认（字段空间里正好 214 个合法编解码设置，固定的 SDK 清单与 `lzma2_sdk_supports` 一致）。
  - GEN 读取端（core 与研究工具）只收规范值。
  - CLI 打包显示 `seed: 0x…`，给的不是规范值时加 `(canonical; given 0x…)`。
  - 测试、研究检查和 fuzz 样例（4 个 core-v1、6 个研究工具样本）都改为修订 4。
  - `research.core_identity` 改用新的 MSVC 参考 `research/experiments/20261204-seed-r4-reference-main-001/`（只防漂移；修订 3 的旧参考保留）。
  - 档位 Seed（CLI 实测，与手算一致）：最小 `0x11ef1`（73 457）、较小 `0x11eb7`（73 399）、常规 `0x11cad`（72 877）、较快 `0x1651`（5713）、最快 `0x349`（841）。档名和配方文本不变。
  - 验证：MSVC Release 0 警告；`solid.archive`、`cli.*`、`crc32c`、`fuzz.replay.*`、`research.solid_recipe`、`research.lzma_sdk`、`research.core_identity`、`research.append4_fuzz_replay` 本机通过；本机 WSL GCC 15.2 用项目自己的警告选项做语法检查，0 警告。本机全量 CTest 38/38 通过（730 s）。远端 Linux：用户 "Yes, run us2"，任务 `20261205T040310Z-4f8800f7`（独占、3 h），2026-12-05 跑完，用时 81 min，退出码 1。结果包 15 353 B，取回用 9.6 s，SHA256 已核对。GCC、ASan+UBSan、TSan 均 0 警告、0 报告；Release 23/23 通过，core_identity 与 MSVC 参考一致；拆分树哈希与 MSVC 相同。唯一失败的 `unicode.tables_current` 是打包问题：zip 漏了 `.gitattributes`，又开着 `core.autocrlf=true`，UCD 数据被改成了 CRLF；用工作树检查则通过。详见 ADR-0015 的"实现"一节。以后打包要带上 `.gitattributes`，并加 `-c core.autocrlf=false`。源码 zip 只含 cli / core / tests / fuzz / research/tools / third_party、顶层构建文件和新参考目录，1 528 785 B、SHA256 `898b715c…`，上传 13.9 s。内容：GCC 14 Release 0 警告，跑 crc32c、solid.archive、cli.*、fuzz.*，以及 research.core_identity（对照新的 MSVC 参考）、solid_recipe、lzma_sdk、append4_fuzz_replay；ASan+UBSan 跑全部产品测试和 research.core_identity；TSan 跑 solid.archive、cli.round_trip、cli.tiers；`split_tree.py` 对照修订 4 的 MSVC 拆分树哈希（最快 `e2a6d77e…`、常规 `5d490a7a…`、最小 `ba113102…`）。输入与回执在 git 忽略的 `research/local/us2-task/p6-r4/`。另：打 zip 时发现仓库根目录多出一个 `--help/` 夹具目录（之前误跑 `bounded_fixture.py --help` 造成，未跟踪），已删除。users_idea 两份原稿哈希与快照一致（`368ad5b9…`、`550dd2ba…`）。
- **待做：与成熟压缩软件的本机对比（用户 2026-12-04 提出，未排期）**：用户本机的 WinRAR、7-Zip、Bandizip 对 SeedArc，各取三档——默认档（未改任何设置的那一档）、最大压缩档、最快档；SeedArc 对应 `medium` / `smallest` / `fastest`。比完整归档大小、打包和解压时间、峰值内存，同机、热缓存、交替顺序、多轮。商业软件只在本机，所以这是本机对比，与"时间结论只认印度"分开记。数据要含大文件，所以建议排在 P6（大文件切段、可配置上限）之后；也可以先在 dev 树上做一轮预演。工具：WinRAR `Rar.exe` 与 Bandizip `bz.exe` 都在 `C:\Program Files` 默认位置；用户没装 7-Zip（主力是 Bandizip 和 WinRAR），7-Zip 一方用本机独立命令行版 `7za.exe`（用户 2026-12-04 同意），记录版本号。数据：用户 2026-12-04 允许用本机的 Music、Desktop、Downloads 三个文件夹测试，先只看元数据（名字、大小、扩展名、数量）、不读内容；数据只在本机，提交的记录里只写类别、大小和数量，不写具体路径。Music 里含本仓库及其构建产物，要排除或单列。已有可复用的记录：DEV-040 / 040b / 042（`research/experiments/20261128-external-*`、`20261128-7zip-version-main-001`）。
- **P6 B 段格式修订（2026-12-04，主Agent/Claude，用户"继续"，已完成，2026-12-05 与 Seed 修订 4 一起提交 `27c4dbc`，未推送）**：方案见[搬进 core 的计划](docs/core-port-plan.md) §4.1。这一步改格式（C 级），用户同日全部按推荐确认：自己的魔数 `SEEDARC1` 加实验位、大于帧上限的文件切段（条目加跨帧数）、trailer 级别由印度实测定、取消整树 1 GiB 上限、文件数上限可配；记录空目录；只记文件 mtime；按内容放帧边界不放进 P6；真实大文件数据用 Music / Desktop / Downloads（只在本机，只看元数据挑选）。users_idea 两份原稿哈希与快照一致（`368ad5b9…`、`550dd2ba…`）。
  - **已实现**：格式版本 1，见 [ADR-0014](docs/decisions/0014-format-version-1.md)。头 `SEEDARC1` + 版本 1 + 实验位 + trailer 级别（暂为 19）；切段文件的 CRC32C 用 `crc32c_combine` 按段合并；每个文件记 mtime（纳秒，解压时提交前设置）；trailer 末尾空目录表；默认文件数上限 200 万（`--max-files`，最多 400 万），取消 1 GiB 上限；读取端看到研究工具的 `SADXR004` 明确报"研究工具的包"。`research.core_identity` 改为用 `research/tools/compare_frames.py` 比较 GEN 记录与全部帧字节；fuzz 语料换成 4 个版本 1 样本（旧的 3 个 core 样本已 `git rm`）。
  - **已验证**：MSVC Release 0 warning；全量 CTest 38/38（763 s，`research.core_identity` 239 s，GEN 与帧字节与研究工具相同，研究一侧哈希仍等于 MSVC 参考）。`solid.archive` 新增切段组：7 帧 / 3 个切段条目 / 2 个空目录、线程数无关、describe / verify / 往返含 mtime、只含空目录的树、`max_files`，以及 15 种索引改坏和切段 CRC 不符，visit 与 extract 两条路都拒绝。
  - **真实大文件往返（本机，用户允许的 Downloads / Desktop；包写在 scratchpad，测完已删；只记类别和大小）**：逐文件 SHA-256、大小、mtime 与目录集合全部一致，verify 通过，9 次 0 失败。
    - 视频 2 个、102 MiB：最快 4 帧（2 个切段）0.3 s；最小 1 帧 9.8 s。
    - 字体 10 个 `.ttc`、805 MiB：最快 30 帧（10 个切段）1.4 s → 265 MiB；常规 30 帧 27.9 s → 190 MiB；最小 1 帧 252 s → 117 MiB。最快 / 常规因为切段，字体之间的重复用不上，体积明显大于最小档，这是做法 A 已接受的代价。
    - 实验课文件夹 1 267 个文件、1.11 GiB（含 .tar / .lib / .zip，18 个空目录，9 个重复副本）：最快 43 帧（8 个切段）2.3 s → 334 MiB；常规 59.4 s → 289 MiB；最小 2 帧 274 s → 277 MiB。
  - **远端（用户 2026-12-04 "Approve both uploads"，两边独占、时限 4 h；均已结束，用户同意后取回，SHA256 已核对，远端 work 未 clean）**：源码 zip 由 71bef1a 加 P6 工作树经临时索引 `git archive` 打成，路径范围同 P5（1 898 546 B，SHA256 `49e00076…`，269 个文件）。
    - us2 任务 `20261204T161534Z-134555bf`：GCC 14 Release 全量 CTest + bounded / SDK 参考哈希；`split_tree.py`（固定的 80 / 70 / 40 MiB 文件、一个别名、空目录、固定 mtime）三档包对 MSVC 哈希（最快 `346b93bb…`、常规 `3915b8bd…`、最小 `36ce2c47…`）并往返；Clang 20 ASan+UBSan 产品测试 + `research.core_identity` + `split_tree.py` 最快档；TSan `solid.archive`、`cli.round_trip`、`cli.tiers`。输入与回执在 git 忽略的 `research/local/us2-task/p6/`。
    - 印度任务 `20261204T161550Z-533155d9`：固定工具链 Release + 短 CTest；"all" 树五档 × 3 轮，core 与研究工具交替；研究工具的包对 MSVC 哈希，core 的包用 `compare_frames.py` 对研究工具（GEN 与帧字节）且三轮哈希相同，第 1 轮 `verify`；每档第 1 轮 core 包的 trailer 解出后用 zstd 3 / 9 / 19 各压 3 次，记大小和时间。输入在 `research/local/p6-india/input/`，回执 `.in-tasks/20261204T161550Z-533155d9.json`。**63 s 后失败（exit 1）**：GCC 14 在 `tests/crc32c_tests.cpp:85` 报 `-Wrange-loop-construct`（结构化绑定按值复制，MSVC 不报），脚本要求 0 warning 所以停在构建后；用户同意后取回（1 777 074 B，SHA256 `70f5ce81…`，在 git 忽略的 `research/local/p6-india/fetched-fail/`）。已改为 `const auto &[lb, lc]`，本机 `crc32c.boundaries` 通过；新源码 zip（1 898 832 B，SHA256 `3f3acc11…`）经用户同意（"Yes, rerun India"）重新提交为任务 `20261204T171732Z-14146a47`（独占、4 h，运行中，回执 `.in-tasks/20261204T171732Z-14146a47.json`），其余内容与第一次相同。us2 这次用的是旧源码，结果里会有这 1 个 warning（us2 只计数不中止）。
    - **印度结果**（重跑任务 60 min，exit 0；包 1 791 920 B，SHA256 `bd7dd862…`，在 git 忽略的 `research/local/p6-india/fetched/`）：0 warning，短 CTest 35/35；五档 × 3 轮 0 失败；研究工具 15 个包全部等于 MSVC 哈希；core 15 个包与研究工具的 GEN 和帧字节相同、每档三轮哈希相同（最快 `f5b8b10f…`、较快 `866ba750…`、常规 `c6279458…`、较小 `46bcd55c…`、最小 `a2cfcba8…`），第 1 轮 `verify` 通过。core / 研究工具平均墙钟：最快 2.86 / 5.29 s（0.541）、较快 42.29 / 45.53 s（0.929）、常规 81.28 / 86.38 s（0.941）、较小 141.36 / 146.95 s（0.962）、最小 298.33 / 301.59 s（0.989），与 P5（0.543 / 0.920 / 0.923 / 0.968 / 0.986）相当，P6 没有可测的时间代价；峰值 RSS 与研究工具持平。core 包比研究工具大 4 894–5 305 B（mtime 等，约 0.005–0.008 %）。
    - **trailer 级别**（同一任务；trailer 原文约 1.48 MB / 16 258 个文件，zstd CLI 单线程，三次取最小）：级别 3 约 278–288 KB、0.012–0.016 s；级别 9 约 255–257 KB、0.05–0.07 s；级别 19 约 237.4–237.8 KB、0.74–1.24 s。最快档整次打包只有 2.86 s，级别 19 的 trailer 约占三分之一；最小档 298 s，只占 0.3 %。级别 3 比 19 多约 50 KB（最快档包的 0.05 %），级别 9 多约 20 KB。**待用户定**：按档取级别还是一个固定级别。
    - **us2 结果**（89 min，exit 1；包 21 038 B，SHA256 `05b9aa8b…`，在 git 忽略的 `research/local/us2-task/p6/fetched/`）：GCC 14 Release 1 个 warning（即上面那一处，旧源码）、全量 CTest 39/39（1 869 s，`research.core_identity` 570 s）；bounded 13 项、SDK 11 项哈希与 MSVC 相同；`split_tree.py` 三档包与 MSVC 哈希相同并往返一致（Linux 上 mtime 精确）。TSan 3/3、0 报告。**ASan+UBSan 两项失败**：
      - `crc32c.boundaries`：ASan 报 heap-buffer-overflow。**是测试的错**：新加的三段合并用例取了 300 + 4000 + 803 = 5 103 字节，缓冲只有 4 103 字节；MSVC Release 不查 span 越界，读到了缓冲后面的字节，两边读的一样所以"通过"了。库代码没有问题。已改为 300 + 3000 + 803，正好是整个缓冲。
      - `solid.archive`：超过 120 s 的 TIMEOUT（硬超时截停，不是失败结论）。P6 的切段用例让这个测试变重了约 25 倍（us2 Release 0.40 → 9.9 s，TSan 2.25 → 108 s）：96 MiB 随机数据压缩，再加 17 次重写和重开。已把切段用例的大文件改成重复的 4 KiB 随机块（每块带序号，互不相同），包很小、重写便宜，切段逻辑不变；本机 Release 4.84 → 2.17 s。
      - 其余产品测试、`research.core_identity`（2 373 s）、`split_tree.py` 最快档（ASan 下与 MSVC 哈希相同）都通过；sanitizer 报告只有上面那 1 处。
    - 两处测试修正后本机 `crc32c.boundaries`、`solid.archive` 通过、0 warning；ASan / TSan 在 us2 重跑（用户 "Yes, rerun us2"）：任务 `20261205T022103Z-fd6f125b`（独占、3 h，已结束，结果见下），源码 zip 1 900 894 B、SHA256 `a8ad5eb9…`；内容为 GCC 只构建（要求 0 warning）并跑两项改过的测试、ASan+UBSan 全部产品测试与 `split_tree.py` 最快档、TSan 三项；`research.core_identity` 上次已在 ASan 下通过且未改，不重跑。输入与回执在 git 忽略的 `research/local/us2-task/p6-san/`。
  - **trailer 级别（用户 2026-12-04 "按档取级别，就用你推荐的"）**：最快 3、较快 9、常规 9、较小 19、最小 19，见 ADR-0014 第 6 条。用户随后问 trailer 能否按其严格种子规则进 Seed，选"Fold into seed revision"：级别表并入 Seed 映射修订 3（ADR-0006 修订 2），实现为 `solid::trailer_level(配方)`（五档配方取该档级别，其他配方 19；档名、配方文本、0x Seed 得到同一级别），删去最初实现里的 `Tier::trailer_level`、`trailer_level_for` 和可随意指定的 `PackOptions::trailer_level`。级别数值没变，所以字节和下面的参考哈希不变。测试：`solid.archive` 核对五档配方及其 Seed 的级别、其他配方取 19；`cli.tiers` 加每档 describe 的 `trailer_level`。编解码库版本和格式版本也影响字节，冻结格式前再写成明确的严格种子规则。改后 `split_tree.py` 的 MSVC 参考哈希：最快 `b9760951…`（级别 3）、常规 `37d40fb4…`（级别 9）、最小不变 `36ce2c47…`。印度那次 core 的五档哈希是改前的（全是 19）。本机产品测试通过；改完后第一次跑 `solid.archive` 失败过一次，失败信息被下一次 CTest 覆盖，之后 77 次（新、旧工作目录各有）全部通过，原因未明，记下待查。全量 CTest 结果见下（38/38）。
  - **us2 sanitizer 重跑结果**（任务 `20261205T022103Z-fd6f125b`，11 min，exit 1；用户同意后取回 13 348 B，SHA256 `9a471441…`，在 git 忽略的 `research/local/us2-task/p6-san/fetched/`）：GCC 14 0 warning，`crc32c.boundaries`、`solid.archive` 通过（4.0 s）；ASan+UBSan 0 warning，24/25 通过，`crc32c.boundaries` 干净，sanitizer 报告 0，`split_tree.py` 最快档对 MSVC 哈希；TSan 3/3（`solid.archive` 59 s，原 108 s）、0 报告。**唯一失败**：ASan 下 `solid.archive` 仍超 120 s 的 TIMEOUT（硬超时截停，不是失败结论）。处理：文件数上限检查改到小树上（少打一次 96 MiB 的包），TIMEOUT 改为 900 s 并在 `tests/CMakeLists.txt` 注明原因（Release 2–4 s，切段用例必须用 16 MiB 以上的文件）。本机 `solid.archive` 2.1 s、连续 5 次通过。ASan 下的完整通过还要再上传一次确认：用户 "Yes, run us2 again"，任务 `20261205T024613Z-2e9b8eb1`（独占、3 h；源码 zip 1 903 299 B、SHA256 `447ae626…`，含按档级别和 900 s TIMEOUT）。内容同上一次，另加 GCC 下 `cli.tiers`、`cli.round_trip` 与 `split_tree.py` 三档对按档级别的 MSVC 哈希（最快 `b9760951…` / 3、常规 `37d40fb4…` / 9、最小 `36ce2c47…` / 19）。输入与回执在 git 忽略的 `research/local/us2-task/p6-san2/`。**结果**（02:46–03:00，exit 1，结果包 15 600 B、SHA256 `c77c06b4…` 已核对，存 `research/local/us2-task/p6-san3/`）：所有测试都过了——GCC 14 Release 4/4；ASan+UBSan 产品测试 25/25（`solid.archive` 160 s，在 900 s 以内），0 份 sanitizer 报告；TSan 3/3（`solid.archive` 54.5 s），0 报告；`split_tree.py` 三档在 GCC 与 ASan 下都与 MSVC 哈希一致，按档级别 3 / 9 / 19 正确，校验、解出、文件和空目录都一致。exit 1 只因 GCC 有 16 条警告（task.sh 要求 Release 0 警告）：全部是 `tests/solid_tests.cpp` 里 `PackOptions{recipe, 1u, std::nullopt, 50}` 这种按位置的初始化触发的 `-Wmissing-field-initializers`（当时缺的是已删去的 `trailer_level`；现在会轮到 `max_files`，MSVC 不报这条）。先试过指定成员初始化（`{.recipe = …, .jobs = …}`），本机 WSL 的 GCC 15.2 照样报，于是 15 处都改用测试里的小函数 `pack_options(配方, jobs)`，逐个成员赋值。本机 GCC 15.2 `-Wall -Wextra -Wpedantic -fsyntax-only` 检查 `solid_tests.cpp`、`crc32c_tests.cpp`、`solid_archive.cpp`、`recipe.cpp`、`tiers.cpp`：0 警告（只做了语法检查，没有完整构建）；MSVC Release 0 警告，相关 4 项通过。trailer 级别并入 Seed 修订之后，本机全量 CTest 38/38 通过（711 s，在加 `pack_options` 之前）。远端 GCC 14 完整构建还没再跑。
  - **本机全量 CTest（按档级别之后）**：38/38，687 s（`research.core_identity` 205 s，`solid.archive` 2.25 s）。
  - **教训**：本机只跑 Release，测试里的越界读不会被发现。可考虑本机加一个打开 MSVC 迭代器检查或 `/fsanitize=address` 的测试配置，待议。
  - **已补齐（2026-12-05）**：us2 sanitizer 重跑已结束（见上）；按档级别的远端复核由 us2 第 4 次运行（Seed 修订 4，见第一条）完成，三档拆分树哈希与 MSVC 相同。
  - **未做**：本机 WSL 构建（远端已覆盖 Linux，暂不做）；CLion 诊断（按约定放到发布前）。`solid.archive` 那次偶发失败已于 2026-12-07 查明并修好，见文件顶部的条目。
  - **下一步**：P7 第二批（追加、合并、单文件提取，搬研究工具对应测试），见[搬进 core 的计划](docs/core-port-plan.md) §8；之后 E2、T4、留出集、冻结格式。另有未排期的本机对比（WinRAR / 7-Zip / Bandizip，见上）。
- **P5 省掉工程开销（2026-12-04，主Agent/Claude，用户"继续"，本机与远端验收都已通过，已提交 01ce8a4 / 71bef1a 并推送）**：按[搬进 core 的计划](docs/core-port-plan.md) §6.1，先在 core 上分阶段计时，再改两项，都不改字节：
  - **CRC32C 与去重**：`core/solid/layout.*` 只在排帧前读"开了去重、非空、同组里有同样大小的文件"的那些（dev 树 10 593 个、106 MB，原来全部 520 MB），并行读；逐字节比较按"同组、同大小、同 CRC32C"分类并行，结果与串行相同。其余文件的 CRC32C 由 `encode.cpp` 的 worker 在拼帧时算出、写进条目（`FileSource::append` 改为返回 CRC）。
  - **目录链缓存**：`core/filesystem/input_tree*` 新增 `DirectoryCache`，`open_file` 可复用上一个文件的目录链（最多 16 层，更深的用完即关，Windows 与 Linux 各一份）；`solid_archive.cpp` 的 `TreeFiles` 按读取线程借还缓存，个数不超过同时读的线程数。打开文件后照旧核对身份、大小、修改时间。
  - 测试：`solid.archive` 加去重组（三份副本、只同大小、同大小且同 CRC32C 但内容不同的一对、空文件、无去重配方、1 / 4 / 自动线程字节相同；故意改坏去重判断时报 2 处失败）和 21 层深目录组（超过缓存 16 层、1 / 4 线程字节相同、往返）。
  - 本机实测（只作定位，MSVC Release，dev 树 520 MB、16 258 个文件，热缓存）：最快档 16 线程 4.6 → 2.3 → 2.0 s，排帧 3.0 → 0.65 s；`--jobs 1` 时目录链缓存把 6.3 s 降到 4.75 s。其余档本机一次：较快 10.1 s、常规 19.3 s、较小 86.5 s、最小 131.7 s（研究工具同机 13.9 / 24.6 / 72.1 / 157.0 s）。较小档这次比上一轮（67.2 s，只有第 1 项）慢，较小档只有 3 帧，读文件占比很小，疑是笔记本降频的噪声，没有复测，**不作结论**；时间结论只认印度。
  - 已验证：MSVC Release 0 warning，全量 CTest 38/38（`research.core_identity` 202.7 s 通过）；五档在 dev 树上与研究工具 `recipe-pack tier` 逐字节相同（SHA256 前缀 7104AC74…、1C974F7E…、9E4E9532…、AB656291…、BB3604B9…，大小与 HANDOFF §2.3 一致）；WSL GCC 15（克隆同步到 02fc253 后打 P5 补丁，旧的 P4 补丁存为 stash `p4-overlay-before-02fc253`）全量构建 0 warning，短测试 35/35；WSL Clang TSan 跑 `solid.archive`、`cli.round_trip`、`cli.tiers` 3/3，ASan+UBSan 跑 `solid.archive` 加全部 `cli.*` 16/16，sanitizer 报告 0。
  - **远端（用户 2026-12-04 "Approve both uploads"，两边独占、时限 4 h；均已结束，exit 0，日志未截断；用户同意后取回，SHA256 已核对，远端 work 已 clean）**：源码 zip 由 02fc253 加 P5 工作树经临时索引 `git archive` 打成（1 793 590 B，SHA256 `824ce4ba…`，257 个文件，行尾同仓库）。
    - us2 任务 `20261204T140029Z-667b8e28`：GCC 14 Release 全量 CTest + bounded / SDK 参考哈希；Clang 20 ASan+UBSan 产品测试 + `research.core_identity`；TSan `solid.archive`、`cli.round_trip`、`cli.tiers`。输入与回执在 git 忽略的 `research/local/us2-task/p5/`。
    - 印度任务 `20261204T140048Z-ebbbb7c3`：固定工具链 Release + 短 CTest；"all" 树五档 × 3 轮，core 与研究工具交替先后，记墙钟 / CPU / maxrss，字节对 MSVC 哈希，第 1 轮 core 包 `verify`。输入在 `research/local/p5-india/input/`，回执 `.in-tasks/20261204T140048Z-ebbbb7c3.json`。
    - us2 结果（79 min，包 16 565 B，SHA256 `cefbc33b…`）：GCC 14 Release 0 warning，全量 CTest 39/39（1 849 s）；bounded 13 项、SDK 11 项哈希都与 MSVC 参考相同；ASan+UBSan 0 warning、26/26（`research.core_identity` 2 272 s）、报告 0；TSan 3/3、报告 0。
    - 印度结果（55 min，包 1 687 982 B，SHA256 `249fc03f…`；AMD EPYC 7K62，4 核，5.8 GiB）：短 CTest 35/35；五档 × 3 轮 core 与研究工具都 0 失败，30 个包全部与 MSVC 哈希逐字节相同，第 1 轮 `verify` 通过。core 平均墙钟 / 研究工具：最快 2.86 / 5.27 s（0.543）、较快 40.08 / 43.55 s（0.920）、常规 74.67 / 80.90 s（0.923）、较小 129.19 / 133.47 s（0.968）、最小 271.48 / 275.24 s（0.986）；峰值 RSS 与研究工具持平（最小档约 3.43 GB）。本机较小档"变慢"在印度没有出现，确属本机噪声。
    - 取回的包与解开的文件在 git 忽略的 `research/local/us2-task/p5/fetched/`、`research/local/p5-india/fetched/`。
  - **未做**：Windows 列目录时逐个打开文件（约 0.37 s，只影响 Windows，暂不动）；trailer 级别（改格式，P6）。
- **本机 MSVC 全量 CTest（2026-12-04，主Agent/Claude，用户 "Run CTest now"）**：`b98ab54`，`build/msvc-sdk` Release（增量构建，无需重编，0 warning）。**38/38 通过**，含四个长测试：`research.solid_recipe` 354.6 s、`core_identity` 209.2 s、`codec_probe` 73.0 s、`lzma_sdk` 19.2 s。CTest 共 676 s，没有触到 40 分钟的软上限。这补上了 P0.5–P4 一直缺的本机全量 CTest，Windows 专属的 `filesystem.safe_output` 也在其中。同日用户定下两条：CLion 检查延后到发布前，阶段验收不再列为缺项；本机只要不是几个小时的任务都暂时允许跑。另外，留出集不是阻塞项，五档定稿后用新数据现建（见 HANDOFF §7）。
- **P4 研究工具的配方映射与档表改用 core（2026-12-03，主Agent/Claude，用户 "Start P4"，已提交 d1042ce 并推送）**：按[搬进 core 的计划](docs/core-port-plan.md) P4，范围按用户选的 "Mapping and tiers only" 收窄（理由见计划 §9.4：`recipe-pack` 的写入路径与 append / pack / 分卷 / probe 共用，改调 core 删不掉代码，还会改掉研究测试和脚本读的测量 JSON）：
  - `solid_plan.hpp`：映射修订 3 的配方文本、种子编解码、合法性、字典 / 帧上限表改为转调 `core/solid/recipe.hpp`（研究工具的 `Plan` 与 core 的互转）；只留研究用的显式表示（两个字）和修订 2。原来那份约 200 行删掉。
  - `recipe_commands.hpp`：`recipe-pack tier` 改用 core 的 `find_tier`，档名变为 `smallest|smaller|medium|faster|fastest`；旧名 `small|middle|fast` 退出码 2 并给新名（core 的消息）。删 `research/tools/preference_tiers.hpp`。不写 `--jobs` 时五档都按各自百分比给出预算（smaller 75%，其余 50%），JSON 的 `memory_budget_bytes` 不再出现 `null`；只影响运行默认值，不改字节。
  - `research.preference_tier`（`check_preference_tier.cmake`）改为五档：配方写死、与 `recipe-pack seed` 逐字节相同、describe 只记配方、verify；预算与 `jobs_auto` 一致；显式 `--jobs` / `--memory-budget` 优先且字节不变；旧名和未知名不留输出、旧名提示新名。
  - `recipe-pack`、`describe`、`verify`、`extract` 仍是研究工具自己的实现；`research.core_identity` 继续守住两边字节相同。之后的 E2、T4、留出集在 core 的 CLI 上跑。
  - 已验证：MSVC Release 全量构建 0 warning，短测试 34/34（含 `research.preference_tier`、`solid_seed`、`solid_search`、`bounded_*`、`append4_study`）；WSL GCC 15（克隆同步到 04a645d 后打 P4 补丁）全量构建 0 warning，短测试 35/35。
  - **us2（任务 `20261203T154240Z-53f5dd73`，独占，104 分钟，exit 0；已下载核对 SHA256，远端临时目录已清理，本机归档在 git 忽略的 `research/local/us2-task/p4-artifacts/`）**：
    - GCC 14 Release：全量构建 0 warning，全量 CTest 39/39（`research.solid_recipe` 1073 s、`codec_probe` 230 s、`lzma_sdk` 53 s、`core_identity` 624 s、`preference_tier` 都通过）；研究工具自己的参考哈希不变：bounded 13 项、SDK 11 项都等于 MSVC 参考。
    - Clang 20 ASan + UBSan：构建 0 warning，`research.*`（不含 `solid_recipe`，ASan 下超时，REF-001-V）加 `solid.archive` 13/13，sanitizer 报告 0（`core_identity` 2646 s，在 5400 s 上限内）。
    - 没跑 TSan：P4 没改并发代码。
  - **未做**：本机 MSVC 全量 CTest；CLion 诊断（MCP 未连上）。
- **P3 CLI、整树解压、读取端 fuzz（2026-12-03，主Agent/Claude，用户 "Start P3"，已提交 d45468d 并推送）**：按[搬进 core 的计划](docs/core-port-plan.md) P3：
  - `extract_archive`（新 `core/solid/extract.cpp`，接口在 `solid_archive.hpp`）：整包写到新目录，全经 `safe_output`。帧按配方分组而不是按路径排，所以先从索引规划整棵树、先建好所有目录，再按帧写文件（当前目录链的句柄保持打开，换链时按记录的身份重开）；发布前再整体检查一遍暂存树（子项名单完全一致、身份、单链接、大小、CRC32C），再一次改名、不替换。任何失败或取消都按身份、先子后父删掉本次建的东西，不发布。规划时再查一次"同一路径既是文件又是目录 / 重复"（`parse_index` 已拒，这里不依赖它）。
  - `decode`：`open_archive_bytes` 从内存读同一套索引检查（给 fuzz 用），`read_at` 对范围再做一次越界检查。
  - CLI（`cli/main.cpp` 重写）：`compress DIR -o OUT [--tier 名 | --recipe 配方] [--jobs N|auto] [--memory-budget 字节]`、`describe`（JSON）、`verify`（不要源目录）、`extract -o 新目录`；不写档 / 配方用 `medium`；`--tier` 与 `--recipe` 同给报用法错；旧档名退出码 2 并给新名；Ctrl+C / SIGINT·SIGTERM·SIGHUP 取消（退出码 4）沿用 M3 的做法；`--codec` / `--level` 已删。
  - 测试：`check_cli.cmake` 重写为 `cli.usage`、`cli.missing_archive`、`cli.round_trip`（默认档、describe JSON、往返逐文件比对含非 ASCII 名 / 空文件 / 重复文件 / `a.d` 排在 `a/` 前、不覆盖、输出在输入里、非归档、空树、0 worker）、`cli.tiers`（五档各打一包，与 `--recipe` 文本和 0x 种子、不同 worker 数的包逐字节相同，并往返）、`cli.old_tiers`、Linux 上 `cli.posix_refusals`；`solid.archive` 加整树解压（与输入逐项相同、已存在目标拒绝、坏帧 / 取消 / 缺包 / 父路径是文件都不留输出也不留暂存目录）和内存读取。新 fuzz 目标 `solid`（`fuzz/solid_fuzz.cpp`，`fuzz.replay.solid`），语料 `fuzz/corpus/solid/`：研究工具 14 个 rev 5 样本（core 只收其中 1 个，其余按"不支持"拒，作拒绝路径的种子）+ 3 个 `seedarc compress` 写的小包。
  - 已验证：MSVC Release 全量构建 0 warning，短测试 34/34（不含 `research.solid_recipe`、`codec_probe`、`lzma_sdk`、`core_identity` 四个长测试）；WSL GCC 15 全量构建 0 warning，短测试 35/35（多 `cli.posix_refusals`）。
  - **us2（任务 `20261203T124604Z-9aa037ba`，独占，51 分钟，exit 0；已下载核对 SHA256，远端临时目录已清理，本机归档在 git 忽略的 `research/local/us2-task/p3-artifacts/`）**：
    - GCC 14 Release：全量构建 0 warning，全量 CTest 39/39（`research.core_identity` 625 s 通过，读取端改动后与 `recipe-pack` 和 MSVC 参考仍逐字节相同；`cli.posix_refusals` 通过）。
    - Clang 20 ASan + UBSan：构建 0 warning，产品测试 25/25（core、crc32c、path、codec、solid、filesystem、unicode、cli、fuzz 回放），sanitizer 报告 0。
    - Clang 20 TSan：`solid.archive`、`cli.round_trip`、`cli.tiers` 3/3，报告 0。
    - libFuzzer（Clang 20，ASan+UBSan）：`solid` 600 s、2183 万次执行、新增 181 个单元、峰值 RSS 253 MB；`path` 60 s、44.7 万次；崩溃 / 超时产物 0。只是冒烟，不是长跑。
  - **未做**：本机 MSVC 全量 CTest；CLion 诊断（MCP 未连上）。空目录仍不记录（格式没有目录条目，P6 再定）。
- **P2 配方路径搬进 core（2026-12-03，主Agent/Claude，用户 "Start P2"，已提交 6051a87 并推送）**：按[搬进 core 的计划](docs/core-port-plan.md) P2，把研究工具 `recipe-pack`（rev 5 + 映射修订 3，Seed 表示，zstd trailer）照搬进 libseedarc：
  - 新 `core/solid/`：`recipe.*`（配方文本 / 种子 / 分组，来自 `solid_plan.hpp`、`append_common.hpp`）、`tiers.cpp`（五档新名，ADR-0013 修订 1；旧名 `small|middle|fast` 报错并给新名，不静默映射）、`container.*`（头、GEN 记录、trailer、索引检查，来自 `append4_container.hpp` 的 rev 5 部分）、`layout.*`（切帧与 dedup）、`encode.*`（并行编码、按序写出、`--jobs auto` 预算）、`decode.*`（按帧解码、逐文件 CRC）、`solid_archive.cpp`；对外接口 `core/include/seedarc/solid_archive.hpp`：`pack_tree`、`describe_archive`、`verify_archive`、`tiers` / `find_tier`。
  - **与研究工具的差别（都不改字节）**：
    - 输入用 core 的 `input_tree`（符号链接 / 重解析点拒绝而不是跳过；路径按 ADR-0005 校验），文件顺序仍按研究工具的纯 UTF-8 字节序（不是 `archive_path_less`）；输入必须是目录，空树、超过 20 万文件或 1 GiB 明确报错；大于帧上限的文件照旧报错（A 段，P6 再改）。
    - 输出经 `SafeOutputFile`（独占临时文件、提交时按 CRC32C 重读、不覆盖）。研究工具"写完整包读回比对源目录"在这里做不到（提交前读不回临时文件），所以**边写边验提前到 P2**：每帧编码后立即用读取端同一解码器解开、与原文比较；写完再用读取端的索引检查过一遍 trailer / GEN 记录，并要求与写入的索引逐项相同；最后提交时重读校验。`--jobs auto` 的每 worker 内存因此多算一份帧大小。
    - 读取端只接受 core 写出的形状：rev 5、flags 7、单代、GEN 在偏移 32、帧首尾相接到 trailer；其他修订、raw trailer、显式表示、多代明确报"不支持"，不尽力而为。帧的存储大小有上限（raw + raw/16 + 1 MiB），读前先检查。
    - 库不打印；`--jobs auto` 的选择放在 `PackSummary.jobs` 里返回。
  - 测试：`solid.archive`（`tests/solid_tests.cpp`：配方往返与 27 种拒绝写法、五档写死、旧名提示、分组规则、worker 选择、头字节；真实目录上的打包 / describe / verify、1 / 2 / 自动 worker 与 0x 种子字节相同、已存在输出不动、坏配方 / 0 worker / 空树 / 单文件输入 / 取消都不留输出、恰好等于与超过帧上限、输出在输入里面时不收自己、帧 / trailer / 截断 / 修订号 / flags / 魔数损坏）；`research.core_identity`（`research/tools/check_core_identity.cmake` + 新探针 `seedarc_solid_core_probe`）：DEV-059 的 10 个配方包与 MSVC 参考哈希相同、另 6 个分组 / Zstd / dedup / 多帧配方、五档按名打包，都与 `recipe-pack seed` 逐字节相同，两边互读，旧档名退出码 2 且不留文件。
  - 已验证：MSVC Release 构建 0 warning，`seedarc_solid_tests` 通过；本机小样本 4 个配方与 `recipe-pack` 字节相同（其中 2 个等于 MSVC 参考）；WSL GCC 15 全量构建 0 warning（克隆同步到 7e86ace 后打 P2 补丁），`seedarc_solid_tests` 通过，小样本 2 个配方字节相同。
  - **us2 第一轮（任务 `20261203T075715Z-d7a0c3ad`，独占，98 分钟，exit 1；结果已下载并核对 SHA256，远端临时目录已清理，本机归档在 git 忽略的 `research/local/us2-task/p2-artifacts/`）**：
    - GCC 14 Release：32/33 通过，`solid.archive` 通过；研究工具自己的参考哈希不变（bounded 13 项、SDK 11 项都等于 MSVC 参考）。
    - ASan + UBSan（不含 `research.solid_recipe`）：31/32 通过，sanitizer 报告 0；TSan：`seedarc_solid_tests` 与三组多 worker 打包 + verify 都通过，报告 0。
    - 唯一失败的是 `research.core_identity`，两套构建都卡在同一行：**测试脚本的毛病，不是 core 字节不对**。`both()` 里的 `packed` 没有 `PARENT_SCOPE` 传出，第 3 段读档名时拿到空串，`string(JSON)` 报语法错。出错时第 1、2 段（10 个 DEV-059 配方等于 MSVC 参考 + 6 个额外配方）和第一档 `smallest` 的字节比较都已通过；其余四档与旧名检查没跑到。已补上 `set(packed ... PARENT_SCOPE)`。
    - GCC 14 有 1 条 `-Wfree-nonheap-object`（`container.cpp` `tail()` 往空的已 reserve vector 第一次 push_back，GCC 14 内联后的误报）；改为先按大小建好再原地填，MSVC 与 GCC 15 重建 0 warning、`seedarc_solid_tests` 通过；GCC 14 上是否消掉待复验。
    - ASan 下 `core_identity` 到出错已用 2335 s，离原 TIMEOUT 2400 太近，硬上限放宽到 5400 s。
  - **us2 复验（任务 `20261203T102921Z-6a55561c`，独占，56 分钟，exit 0；已下载核对 SHA256，远端临时目录已清理，本机归档在 `research/local/us2-task/p2b-artifacts/`）**：只重跑受影响的部分。
    - GCC 14 Release 全量构建 **0 warning**（`-Wfree-nonheap-object` 已消）；`research.core_identity` 通过（628.85 s，全部三段：16 个配方 + 五档按名打包与 `recipe-pack` 逐字节相同、10 个等于 MSVC 参考、旧档名退出码 2 不留文件），`solid.archive` 通过。
    - Clang 20 ASan + UBSan：两项都通过，构建 0 warning，sanitizer 报告 0；`core_identity` 用了 2532 s，超过原 TIMEOUT 2400，放宽到 5400 是必要的。
    - 复验没有重跑其余 31 项与 TSan；它们在第一轮已通过，这次只改了测试脚本、一处 TIMEOUT 和 `tail()` 里拼尾部的写法（MSVC / GCC 15 / GCC 14 产物经 `core_identity` 确认字节未变）。
  - **未做**：本机 MSVC 全量 CTest；CLion 诊断（MCP 未连上）；core 读取端的 fuzz 目标（计划 §7，留到 P3 与整树解压一起做）；`extract_archive`（P3）。
- **P1 codec 升格（2026-12-03，主Agent/Claude，用户 "Start P1"，已提交 7e86ace 并推送）**：按[搬进 core 的计划](docs/core-port-plan.md) P1，把固实帧从 `codec::research` 挪进 libseedarc 的正式 codec 边界：
  - 新 `core/codec/solid.hpp/.cpp`（命名空间 `codec`）：`compress_solid_codec` / `decompress_solid_codec`、Zstd 固实帧、前缀解码、`solid_encoder_memory`、`valid_solid_*`，新增 `solid_lzma2_dictionary`（原来的匿名辅助函数，解码字典规则）。函数体从 `dictionary.cpp` 按行原样搬过来，只改了命名空间和固实帧错误信息的前缀（"corrupt solid frame: "）。
  - `lzma_sdk.*` 改到 `codec` 命名空间，LZMA SDK 的 C 代码（`seedarc_lzma_sdk_c`）随 libseedarc 常驻构建；`seedarc_codec_lzma_sdk` 目标删掉。这让 SDK 成为产品库的依赖（仓库里已有、ADR-0012 已审，计划 P1 范围内，B 级，已记录）。
  - `dictionary.*` 只留研究用的部分（字典训练 / 编解码、referenced、variant），仍是单独的研究目标；研究工具与测试里 59 处 `research::` 改为 `codec::`，`g5_study.cpp` 不动。
  - 测试：Zstd 固实帧的测试从 `codec_dictionary_tests` 挪到 `codec_tests`（`codec.boundary`），并补上各 codec 往返 / 确定性 / 截断 / 尾随字节 / 未知 codec、LZMA2 前缀、内存估计、SDK（liblzma 可解、确定、与 liblzma 字节不同、预设 0 拒绝）。
  - 已验证：MSVC Release 全量构建 0 warning；WSL GCC 15 全量构建 0 warning（WSL 克隆已撤掉 P0.5 补丁、同步到 341f0cd 后再打 P1 补丁）；两边 `seedarc_codec_tests`、`seedarc_codec_dictionary_tests` 直接运行通过。
  - us2 验证（用户 2026-12-03 同意上传 / 下载；任务 `20261203T063903Z-6d2791a9`，独占，06:39–07:33 UTC，exit 0；源码为 341f0cd 加 P1 工作树，1.7 MB，上传哈希一致）：
    - GCC 14.2 Release：0 warning；**CTest 31/31**（1403 s，含 `research.g5_study`、`research.solid_recipe`）；
    - **研究工具字节不变**：`check_bounded_solid` 13 项、`sdk_cross` 11 项与 MSVC 参考相同；
    - Clang 20 ASan + UBSan：0 warning，CTest 30/30（除 `research.solid_recipe`），sanitizer 报告 0；
    - Clang 20 libFuzzer：`seedarc_fuzz_path`、`seedarc_fuzz_append4` 构建 0 warning（libseedarc 现在带 SDK 的 C 代码），各跑 60 s：path 408 369 次、append4 65 413 次，无崩溃产物。
    - 结果 SHA256 `d7df60bf…` 已核验，远端 work/tmp 已清理；本机归档 `research/local/us2-task/p1-artifacts/`（git 忽略）。
  - P1 验收（"现有测试全过；研究工具字节不变"）达到。**未做**：本机 MSVC 全量 CTest（只直接跑了两个 codec 测试）、CLion 诊断（MCP 未连上）。未提交。
- **P0.5 删除（2026-12-02，主Agent/Claude，用户逐项确认清单后 "Go ahead"，未提交）**：按[搬进 core 的计划](docs/core-port-plan.md) §9.2 删掉 M1–M3 分块容器（`store_archive`、`archive_index`、`archive_plan`）、`core/seed/` 早期种子映射、对应测试 / M3 fixture、fuzz 的 header / archive 目标与语料、研究工具 seed_plan / seed_scope_* / seed_archive / append_study / dict_study。保留 CRC32C（新增 `tests/crc32c_tests.cpp`）、路径规则（新增 `archive_path_less`，P2 排序要用）、输入枚举、安全写入、`core/codec/` 块边界（`codec.boundary` 改为全平台、纯内存）。CLI 的 compress / verify / extract 暂返回 exit 3 "not implemented"，P3 在新格式上恢复。ADR-0001–0003 标为已被取代；archive-format、development-plan、testing、architecture 加了说明。
  - 已验证：MSVC Release 全量构建 0 warning / 0 error；WSL GCC 15 全量构建 0 warning（69/69 目标，补丁临时打在 `~/SeedArc-append` 的 0cfeca9 上，下次同步前要 `git checkout -- .` 并删掉未跟踪的 crc32c_tests.cpp）。
  - us2 验证（用户 2026-12-02 选 us2；任务 `20261203T050027Z-b79278af`，独占，2026-12-03 05:01–05:48 UTC，exit 0）：源码为 0cfeca9 加未提交的 P0.5 工作树（仅构建所需文件，1.7 MB，四个上传文件 SHA256 与本机一致）。
    - GCC 14.2 Release：构建 0 warning；**CTest 31/31 通过**（1329 s，含 `research.g5_study`、`research.solid_recipe`、新的 `crc32c.boundaries`、`codec.boundary`、`cli.not_yet`）。
    - **append4 参考哈希不变**：`check_bounded_solid` 13 项、`sdk_cross` 11 项与 MSVC 参考逐字节相同。
    - Clang 20 ASan + UBSan Debug：构建 0 warning；CTest 30/30 通过（除 `research.solid_recipe`，它在 ASan 下超过 TIMEOUT，研究工具代码本次只改了注释），sanitizer 报告 0。
    - 结果取回并核验 SHA256（`3b59e956…`），远端 work/tmp 已清理；本机归档在 `research/local/us2-task/p05-artifacts/`（git 忽略）。
  - **仍未做**：本机 MSVC 的 CTest（被权限分类器拦下，未绕过；us2 已覆盖同一组测试，但 Windows 专属的 `filesystem.safe_output` 只在 Linux 实现上跑过）；CLion 阶段诊断（MCP 未连上）。未提交。
- 2026-12-02 用户定下五档英文名 `smallest|smaller|medium|faster|fastest`（最小 / 较小 / 常规 / 较快 / 最快），与旧名 `small|middle|fast` 不再重合；记在 [preference-search-r1](research/ideas/preference-search-r1.md) §7 末尾。还没实现（研究工具仍认旧的三档名），计划在搬进 core 时按新名做，ADR-0013 要写修订。同日用户同意顺序：先 T2 验证（DEV-070），再把研究工具搬进 core，E2、T4、留出集在 core 上做，测完再冻结格式。
- 2026-12-02（主Agent/Claude，DEV-070 在印度运行期间）：[ADR-0013 修订 1](docs/decisions/0013-preference-tiers.md)写下五档与新档名（已接受，未实现）；[搬进 core 的计划](docs/core-port-plan.md)的 §9 五件事用户已全部定下：M3 `.sarc` 与建在它上面的早期种子研究直接删除（Alpha、无用户，尽早删），`.sarc` 改作新格式扩展名；所有档都边写边验、不可关闭；研究工具改调 core、只留一份实现；大于帧上限的文件 v1 切成几段、每段一帧，流式做法留到 v2.0；大文件测试数据用户指向 E 盘，到时选定、默认只在本机用。未开始实现，下一步 P0.5 删除前先给用户看清单。计划里有一个重要发现：研究工具遇到大于帧上限的文件直接报错，常规 / 较快 / 最快三档（32 MiB 帧）碰到任何超过 32 MiB 的文件都会失败，整树上限 1 GiB、文件数上限 20 万也只是实验值；dev 树最大文件 14 MB，以前的实测都没碰到。大文件怎么存是格式决定，要在冻结前定，并要求 E2、T4、留出集的数据包含大文件。
- DEV-064 想法稿（2026-12-01，主Agent/Claude）：[按偏好搜索种子 preference-search-r0](research/ideas/preference-search-r0.md)，对应用户 2026-11-29 的第二种交互。要点：
  - 搜索只是编码侧的选择器，产出普通种子；运行方式是搜索的输入，不进种子；
  - 四步：按约束过滤（内存估计、提取上限、算法族）→ 抽样排序 → 可选整包确认 → 兜底为约束内最接近的偏好档；
  - 预算按试压字节数计，墙钟只作安全阀；只在实测挑出的候选表里搜，整个修订空间留给"找最优"彩蛋。
  - 未运行实验：E1 抽样排序是否代表整包、E2 打包时间能否预测、E3 搜索值不值得。§8 的 6 项用户 2026-12-01 全部按推荐定（"Go with recommendations"）。只改文档，未实现，未冻结；下一步是 E1。users_idea 两份原稿哈希与快照一致（`368ad5b9…`、`550dd2ba…`）。
- REF-001 完成（2026-11-30，Agent / Gemini 4 Hydrogen；按 [docs/source-slimming-guide.md](docs/source-slimming-guide.md)）：对 `research/tools/append4_study.cpp` 按既有 `// ----` 节分六步原样搬入匿名命名空间内片段（不改代码、不重排格式、不改 CMake / 测试）：
  - 步 A：`volumes` → `append4_volumes.hpp`（338 行，搬入 336 行代码；主文件 4537 → 4202 行），`move_check` 336/0/0，MSVC 0 warning、CTest 52/52（425.15 s）；
  - 步 B：`plan search` → `append4_plan_search.hpp`（552 行，搬入 550 行代码；主文件 4202 → 3653 行），`move_check` 886/0/0，MSVC 0 warning、CTest 52/52（487.08 s）；
  - 步 C：`encoding and layout` → `append4_encode.hpp`（811 行，搬入 809 行代码；主文件 3653 → 2845 行），`move_check` 1695/0/0，MSVC 0 warning、CTest 52/52（412.05 s）；
  - 步 D：`header/model/records/scanning/trailer/parse` → `append4_container.hpp`（1090 行，搬入 1088 行代码；主文件 2845 → 1758 行），`move_check` 2813/0/0，MSVC 0 warning、CTest 52/52（402.16 s）；
  - 步 E：`decoding/recovery` → `append4_decode.hpp`（323 行，搬入 321 行代码；主文件 1758 → 1438 行），`move_check` 3104/0/0，MSVC 0 warning、CTest 52/52（396.68 s）；
  - 步 F：`commands/selftest` → `append4_commands.hpp`（840 行，搬入 838 行代码；主文件 1438 → 601 行），`move_check` 3996/0/0，MSVC 0 warning、CTest 52/52（406.40 s）。
  - 每步均核对 `usage` 文本（3933 B）与 `sdk_cross.py` 11 包参考（1010 B，等于 `msvc-reference.json`）逐字节相同。
  - Linux 复测（WSL `~/SeedArc-append`，按 §4.4 覆盖最终 7 个文件）：GCC 15.2.0 Release 0 warning、CTest 53/53（351.05 s）；Clang 21.1.8 ASan+UBSan 0 warning、0 sanitizer 报告、CTest 53/53（1099.94 s）。
  - 未做项：§6 可选 `tests/store_archive_tests.cpp` 未拆；CLion IDE 诊断未运行；`docs/users_idea/` 两份原稿 SHA256 复核未变。六步未逐步提交，合为一个提交（`move_check` 证明总差异只是搬移）。
  - 协调者复核（主Agent/Claude，2026-11-30）：重跑 `move_check` 3996/0/0；片段 `#include` 位置与原节顺序一致；UTF-8 无 BOM；MSVC Release 0 warning、CTest 52/52（417.44 s）；usage 3933 B；`sdk_cross.py` 11 包与 `msvc-reference.json` 逐字节相同。WSL 结果未复核（执行者报告）。小瑕疵：片段第二行注释超 100 列，留待日后格式提交。

- DEV-048 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：流式 `recipe-pack`（用户"与此同时可以做流式读入"；[记录](research/experiments/20261128-stream-pack-main-001/record.md)）。新 `stream_pack.hpp`：只列路径 / 大小，CRC 首遍与去重比较按 1 MiB 块读，帧编码时才读成员并核对 CRC（变了就失败），帧按序写 `OUT.partial`，读回逐帧解码与磁盘逐字节比对后才改名；`encode_pending` 固实部分抽成模板 `encode_solid`（内存 / 磁盘共用分帧、去重、并行规则；流式在途帧 ≤ worker 数，auto 预留项取 0，ADR-0009 补记）。只改 recipe-pack，其余命令仍内存路径。顺带修复 `read_tree` 对不存在目录当空树打包的旧问题。归档字节不变（本机 4 配方 × "全部"树新旧同 SHA，CTest 新增流式 = consolidate 内存路径的 4 种情形与拒绝用例）。本机"全部"峰值：32 MiB×4 2.1–2.2 → 1.39 GB（−35%），128 MiB/dict128 2.2 → 1.44 GB，整体 dict256 4.16 → 3.64 GB；印度 50% 预算模拟下 64 MiB 帧 2 → 3 线程。时间不变（交替 3 次在噪声内）。MSVC 50/50、WSL GCC 51/51、ASan+UBSan 全量 51/51，0 警告 0 报告；fuzz 未重跑，CLion 未运行；未提交。
- DEV-047 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：印度复测 DEV-046 的 slice-by-8 CRC（[记录](research/experiments/20261128-speed-retest-main-001/record.md)）。`813679f`，`speed_matrix.py --seedarc-only`，独占任务 `20261128T123228Z-77aaa775` exit0、CTest 51/51、交叉检查一致，fetch `348895aa…` 核验后 clean。36 格字节与 DEV-045 全同；解码"全部"8.0–9.6 → 4.2–5.2 s（xz 3.5、7z 5.2），四棵树快 1.5–2.4×，仍比 xz 慢 1.15–1.5×；打包 ±10% 内，append-r1 dev 反慢 5–23%（未解释，疑 VPS 噪声）。
- DEV-054 spike 完成第一步（2026-11-29，主Agent/Claude，执行者报告、未经审计）：LZMA SDK 26.06 的 LZMA2 编码器（[记录](research/experiments/20261129-lzma-sdk-spike-main-001/record.md)）。用户同意下载，SHA256 与 GitHub 发布页一致；SDK 源码未进仓库。
  - 探针在 WSL 上对 491 MB 单帧近似的测量：与 liblzma 9e 搜索参数相同时，SDK 小 0.50%，峰值少 0.37 GiB；单线程慢约 7%；匹配查找另开一个线程后快 1.55–1.60 倍，体积不变。
  - 256 MiB 分块：块线程 1 / 2 / 3 字节相同，×3 为 82 s、+0.81%。7-Zip 自己的 -mx9 参数比 9e 大 1.27%。
  - 所有输出 liblzma 都能原样解开。mf1 与 mf2 字节不同（差 3 133 B），各自多次运行都可重复。
  - 首轮 xz 基准 380 s 是笔记本降频，交替重测为 219 s，首轮两项作废。
  - **跨机器核对**（用户"做跨机器核对"）：
    - us2（无 AVX2）7 次、hk1（1 vCPU，同一个二进制）2 次，用的是 splitmix64 合成数据，因为不上传用户数据；
    - 印度 10 次，用真实数据，包括 CPU 占满和多份并发的情形；
    - 全部与 WSL 逐字节相同。
  - **印度正式计时**：mf2 快 1.43–1.47 倍，mf1 慢 6%，体积都是 −0.50%。
  - **mf1 与 mf2 为何不同**：两种匹配查找的候选列表规则不同（短哈希候选的距离限制和延伸方式、树匹配的取舍）。第一处差别在 400 MiB 处的 x86 机器码里。"长串重复字节触发"的猜测经测试不成立。多线程的线程之间按块交接，输出只由数据决定。
  - **TSan**：只报出一处数据竞争，`LzFindMt.c:176` 的 `stopWriting` 标志，只影响停止流程、不影响输出。但它属于未定义行为，采用前必须改成原子变量。
  - **收尾**（用户 2026-11-29"开始LZMA SDK的收尾吧"）：
    - `stopWriting` 已改成原子访问（补丁脚本与 diff 在记录的 `sdk-patch/`，只动 `LzFindMt.c`）。TSan 6 次 0 报告（补丁前每次都报）；真实数据上 mf1 / mf2 / 分块三种字节与补丁前相同。
    - **UBSan 又查出 3 个位置**：`CpuArch.h` 的读写宏做不对齐的指针强转（报在 `LzFindMt.c:402`、`LzmaEnc.c:3077`），`LzFindOpt.c:338` 对负数左移。
      - 第二个补丁：读写宏改用 `memcpy`，左移改为乘 2；GCC / Clang 下加 `-fno-strict-aliasing`。
      - 修复后 UBSan 0 个位置，字节不变，x86 机器码与修复前逐条相同。`-fno-strict-aliasing` 改变了 5 个文件的机器码，对速度的影响未测。
      - CMake 要求两个补丁都打上，没打齐会拒绝配置（已实测）。
    - **验证**：
      - WSL ASan+UBSan（SDK 的 C 源码也加检查）完整 CTest 52/52 通过。
      - MSVC Release 构建 0 warning；只打补丁 1 时完整 CTest 51/51 通过，打上补丁 2 后重跑 `research.lzma_sdk` 也通过。MSVC 的原子分支和 `memcpy` 分支都编译过了。
    - 研究工具接上 SDK：`core/codec/lzma_sdk.{hpp,cpp}`，只在 CMake 给出 `SEEDARC_LZMA_SDK_DIR`（必须是打过补丁的 SDK）时构建；`append4_study --lzma2-encoder liblzma|sdk-mf1|sdk-mf2[-block<N>MiB-x<T>]` 只换配方代 LZMA2 帧的编码器，配方、Seed、解码不变。新 CTest `research.lzma_sdk` 和 `research.lzma_sdk_absent` 在 WSL GCC Release 下通过。
    - 完整归档的比较是 DEV-057（见下一条）。
- DEV-057 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：印度用速度矩阵的真实配方，同一任务内依次用 liblzma、SDK mf2、SDK 块模式写完整归档（[记录](research/experiments/20261129-lzma-sdk-matrix-main-001/record.md)）。
  - 任务 `20261129T110130Z-396a0a17`：11:02–13:23 UTC，exit 0，构建 0 warning，CTest 52/52，交叉检查一致。bundle `6f20c367…` 核验后已清理现场。
  - 体积：SDK mf2 每格都更小，append-r1-dev 小 0.18–0.25%，"全部"小 0.35–0.50%。
  - 速度：1–2 个 worker 的格子快 1.40–1.61×；3–4 个 worker 的只快 1.09–1.45×，因为 4 vCPU 上 mf2 超订，`--jobs auto` 还不知道 mf2 会多用 CPU。
  - 峰值：大多数格子低 3.6–10.4%。
  - 块模式（128 MiB ×2）与 SeedArc 自己的 128 MiB 分帧相比各有胜负，峰值更高，因此不进配方。
  - 字节：WSL 与印度 6/6 相同，liblzma 的格子与 DEV-053 14/14 相同；全部 `verify` 通过，90 次提取全部正确。
  - 这次的 SDK 只打了补丁 1，没加 `-fno-strict-aliasing`；字节不受影响。
  - [ADR-0012](docs/decisions/0012-lzma-sdk-encoder.md) **已接受**（用户 2026-11-29 "Accept B"）。
- DEV-058 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：实现 ADR-0012（用户 "Implement now"）。已提交并推送（`fc5bd45`、`0bef7e5`、`4627f6b`）。
  - **配方字段**：Seed 的 bit 20–21 是 `encoder` 码，0 表示 liblzma（已有的 Seed 全是 0），1 表示 SDK 26.06 mf2 单流，2–3 保留；保留位改为 bit 22–31。显式表示用第二个字的 bit 21–22。
    - 文本形式在级别和字典之后加 `-sdk`，例如 `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup`。
    - Zstd 配方带编码器码、预设 0（HC3）带 SDK、以及编码器码 2 / 3，都会被拒绝。
    - 已有 Seed 的含义不变，容器修订不变，解码不变。`describe` 会写明编码器是声明值；`memory-estimate` 和 `--jobs auto` 用 SDK 的估计。
  - **SDK 源码**：收进 `third_party/lzma-sdk/`，共 11 个 `.c`、14 个头文件和许可文本。只有 CpuArch.h、LzFindMt.c、LzFindOpt.c 三个文件与上游不同，两份补丁和全部 SHA 记在 [UPSTREAM.md](third_party/lzma-sdk/UPSTREAM.md)。`.gitattributes` 设了 `-text`，保留上游原样的 CRLF 字节。
  - **删掉的**：`SEEDARC_LZMA_SDK_DIR` 和研究旋钮 `--lzma2-encoder`。旋钮会写出"配方说 liblzma、帧却是 SDK"的包，与严格版的原则冲突。
    - `speed_matrix.py --lzma2-encoder sdk` 改为给配方加 `-sdk`。
    - `lzma_sdk_matrix_task.py` 作为 DEV-057 的历史记录保留原样，开头注明了这一点。
  - **测试**：
    - `research.lzma_sdk` 改为按配方字段测：字典透传；Seed、文本、显式三种形式一致；与 worker 数无关；`recipe-append` 保留编码器；`describe` 和 `memory-estimate` 写出编码器；拒绝 10 种拼写和 4 种 Seed；预设 0e 可用。
    - `research.solid_recipe` 的保留位用例移到 bit 22 / 23，另加两条 Zstd 带编码器码的拒绝用例。
  - **验证**：
    - MSVC 2026 Release 全新构建：0 warning，完整 CTest 51/51。
    - WSL GCC Release：0 warning，52/52。
    - WSL clang ASan+UBSan（SDK 的 C 源码也加检查）：0 warning，52/52。
    - fuzz 没有重跑，只跑了 replay 测试。印度和 us2 没有跑。CLion 没有检查。
  - **为了不留本机路径**：DEV-054 `sdk-patch/` 里的 3 个脚本改为从自身位置推出仓库目录；两份日志和一个哈希文件里的家目录 / 仓库路径换成 `~` / `<repo>`；两份 diff 的文件头改成 `a/C/…`、`b/C/…`。
  - **还没做**：
    - `--jobs auto` 把 mf2 多用的 CPU 算进去；
    - 在印度上测 `-fno-strict-aliasing` 对速度的影响；
    - ~~向上游报告两个 SDK 问题~~：2026-12-10 已报，SourceForge 7-Zip Bugs [#2748](https://sourceforge.net/p/sevenzip/bugs/2748/)，等作者回复；
    - 现有配方的默认编码器要不要改为 SDK（ADR-0012 未决项）。
- DEV-059 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：在 DEV-058 的代码（`4627f6b`）上补验证（用户"先补验证"，同意这次上传和下载；[记录](research/experiments/20261129-dev058-verify-main-001/record.md)）。
  - 本机 MSVC（`build/msvc-sdk`，增量构建）用新脚本 `sdk_cross.py` 生成 11 个固定包的参考哈希：SDK 配方 8 个，liblzma 对照 2 个，另有 `recipe-append` 1 个，全部 `verify` 通过。`check_bounded_solid` 的写包哈希和 DEV-051 一致。
  - us2 任务 `20261129T145945Z-12607e2d`（独占），exit 0，已经 fetch（`4bd063c5…`）并 clean。
    - GCC 14 Release：0 warning，全量 CTest 52/52，用时 1 337 s。
    - 写包哈希 13 项、SDK 跨工具链哈希 11 项，都与 MSVC 逐项相同。us2 的 CPU 没有 AVX2。
    - libFuzzer 构建 0 warning，跑了 3 600 s：457.7 万次，0 个产物，cov 2 414，峰值 365 MiB。
  - 限制：fuzz 只覆盖读取一侧，SDK 编码器不在 fuzz 路径上；CLion 仍未检查。
- DEV-060 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：SDK mf2 在 4 vCPU 上用 1–4 个 worker 的真实速度和 CPU 占用，以及去掉 `-fno-strict-aliasing` 后速度和字节是否变化（用户同意上传和下载；[记录](research/experiments/20261129-mf2-workers-main-001/record.md)，脚本 [mf2_workers_task.py](research/scripts/mf2_workers_task.py)）。
  - 印度任务 `20261129T151754Z-19cca9ef`（独占，监控补丁 `d88dc2fc…`）：exit 0，用时 82 min，已经 fetch（`6c39811f…`）并 clean。
    - 构建 A：CTest 52/52，写包哈希与 MSVC 相同。
    - 每个配方 16 个包的字节全部相同，`verify` 通过。
  - **worker 数**（"全部"树，SDK 9e dedup，32 / 64 MiB 帧）：
    - 墙钟依次为：1 个 worker 205 / 217 s，2 个 98 / 108 s，**3 个 81 / 88 s（最快）**，4 个 85 / 94 s；
    - 4 个比 3 个慢 5–7%，峰值多 26–28%；
    - 每个 worker 约占 1.5 个 CPU。
    - 1 → 2 个 worker 快了 2.0–2.1 倍，超过线性，原因不明。
  - **`-fno-strict-aliasing`**：B / A 墙钟比的几何均值是 0.986（0.913–1.018），在两轮之间 ±10% 的噪声范围内。字节相同，保留这个选项。
  - **下一步**（B 级）：SDK 配方的 `--jobs auto` 上限，候选是 max(1, 核数 − 1) 和 round(核数 ÷ 1.4)，两者在 4 vCPU 上都得 3。已由 DEV-061 定下并实现。
- DEV-061 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：SDK 配方的 `--jobs auto` 核数上限（用户"1，可以在我本机上做"，选定 round(核数÷1.4)；[记录](research/experiments/20261129-mf2-workers-wsl-main-001/record.md)，脚本 [mf2_workers_sweep.py](research/scripts/mf2_workers_sweep.py)，[ADR-0009](docs/decisions/0009-solid-encode-worker-budget.md) 补记）。
  - **笔记本 WSL 16 线程的扫描**（"全部"树，SDK 9e dedup，jobs 1–16 各两轮）：
    - 16 MiB 帧（36 帧）：10–14 个 worker 是平台区（19.2–19.9 s），16 个是 21.0 s，慢约 8%，峰值内存多约 30%；
    - 32 MiB 帧（18 帧）：噪声达 40%，16 个 worker 反而最好，这一组不支持任何一个公式；
    - 每个配方的字节全部相同，32 MiB 帧的 SHA 与印度的相同。
  - **实现**：编码器字段为 SDK 时，`--jobs auto` 的核数取 `max(1, (核数×5+3)/7)`，4 核得 3，16 核得 11；liblzma 和 Zstd 不变。`jobs_auto` 报告新增 `hardware_cores` 和 `cores` 两个字段，字节不变。`research.lzma_sdk` 加了对应的检查。
  - **验证**：
    - MSVC Release：0 warning，全量 CTest 51/51；
    - WSL GCC 15 Release：0 warning，52/52；
    - WSL clang ASan+UBSan：0 warning，52/52，sanitizer 报告为 0。
    - fuzz 和远端都没有重跑。这次改动只涉及写入一侧选多少个 worker，不碰读取路径。CLion 仍未检查。
  - 已提交并推送（`ea18810`）。
- DEV-062 完成（2026-11-30，主Agent/Claude，执行者报告、未经审计）：中间档对比，看 SDK 分帧配方加上新的 `--jobs auto`，能否胜过 7z 多线程，为偏好档提案准备数据（用户"开始吧"，同意这次上传和下载；[记录](research/experiments/20261130-middle-tier-main-001/record.md)，脚本 [middle_tier_task.py](research/scripts/middle_tier_task.py)）。
  - 印度任务 `20261130T091749Z-81e05c33`（独占，监控补丁 `d88dc2fc…`）：exit 0，用时 88 min，已经 fetch（`01778e03…`）并 clean。CTest 52/52，写包哈希与 MSVC 相同。
  - **中间档**：SDK 256 MiB 帧、dict128、2 个 worker（需要 75% 预算）比 7z `-mx9 -md=256m` 多线程**小 2.61%、快 1.74×**（135.8 s 对 236.0 s），峰值 3 257 MiB 对 2 719 MiB。
    - 在默认的 50% 预算下只能用 1 个 worker，271.8 s，比 7z 慢 15%，体积仍小 2.61%。
    - 预算是运行参数，不进种子。
  - **快档**：SDK 32 MiB 帧、3 个 worker，75.5 s，比 `xz -T0` 快 1.40×、小 1.08%，峰值低 61%。
  - 每一格 SDK 都比 liblzma 小 0.35–0.46%，也都更快。
  - 字节：每次 75% 预算重跑都与第一次相同；SDK 32 / 64 MiB 帧的包与 DEV-060 相同。
  - **偏好档已定**（用户 2026-11-30 对提案 [preference-tiers-r0](research/ideas/preference-tiers-r0.md) 回复"按推荐定"，记为 [ADR-0013](docs/decisions/0013-preference-tiers.md)，研究工具中的实现见 DEV-063）：
    - 三档都用 SDK：快档 32 MiB 帧；中档 256 MiB 帧、dict128；小档整体、dict256。
    - 中档默认用 75% 预算，配方在所有机器上相同。
    - 快档用 LZMA2，不用 Zstd；快解码档另行再定。
    - ADR-0012 的"默认编码器"未决项随之了结：已有配方的含义不改，偏好档选 `-sdk`。
  - `speed_matrix.py` 改了一处：判断"75% 预算重跑"时改用工具报告的 `cores`。已提交并推送（`47c1f11`）。
- DEV-063 完成（2026-11-30，主Agent/Claude，执行者报告、未经审计）：在研究工具里实现偏好档（ADR-0013；用户同意了 `recipe-pack tier` 这个接法，说"开始吧"）。
  - 新文件 `research/tools/preference_tiers.hpp`，是档名到配方和运行默认值的唯一映射表。
  - 新命令 `recipe-pack tier fast|middle|small DIR OUT`：先展开成配方，再走 `recipe-pack seed` 的路径，字节相同，包里只记配方。不写 `--jobs` 时用 `--jobs auto` 加该档的预算，中档是 75%；显式参数优先。
  - 新测试 `research.preference_tier`。
  - 验证：
    - MSVC Release：0 warning，全量 CTest 52/52；
    - WSL GCC 15 Release：0 warning，53/53；
    - WSL clang ASan+UBSan：0 warning，53/53，sanitizer 报告为 0。
    - fuzz 和远端都没有跑。新命令只是在写入一侧展开配方，读取路径没动。CLion 没有检查。
  - 已提交并推送（`9273cbe`）。
- CLion 阶段检查（2026-11-30，主Agent/Claude；阶段为 DEV-054 至 DEV-063，即 LZMA SDK 和偏好档）：
  - CLion 的 MCP 在会话开始时没有连上，用户打开 IDE 后在 `/mcp` 里重连。
  - IDE 配置：MSVC 14.51，`-std:c++latest`，`/W4 /permissive-`，Debug 配置，CMake 模型里已有 SDK 目标。
  - 用 `errorsOnly=false` 取到完整诊断的文件：`core/codec/lzma_sdk.{cpp,hpp}`、`research/tools/{preference_tiers.hpp, recipe_commands.hpp, solid_plan.hpp}`、`core/CMakeLists.txt`、`research/tools/CMakeLists.txt`。
    - **没有 ERROR。**
    - 3 个 WARN，都在本阶段之前就有的代码里，没有改：
      - `recipe_commands.hpp` 没有 include 保护：它是有意在匿名命名空间里只被包含一次的代码片段，旁边几个同类文件也都一样；
      - 同一文件里 `digits` 可以移进内层作用域；
      - `solid_plan.hpp` 建议把 `std::optional<std::string_view>` 改为按常量引用传递：这个类型是 24 字节的平凡可复制类型，按值传递更合适。
    - 其余都是 INFO：形参可加 const、指定初始化、拼写等。
    - 采纳了一条：`preference_tiers.hpp` 的表改用指定初始化，让 `0` / `75` 一看就知道是预算百分比。
    - 两处"冗余 static_cast"保留：`lzma_sdk.cpp:85` 写明了意图；`:131` 是 32 位平台上需要的转换。
  - **`append4_study.cpp`（约 4 500 行）通过 MCP 连续两次超时**（300 s 和 600 s），按规定不再重试。之后用户从 IDE 的问题面板截图，补上了这个文件的诊断（共 101 项）。其中 WARN 和几条 INFO 逐条核对如下：
    - 5 处"可能未使用的 #include"都是**误报**：
      - :30 `preference_tiers.hpp` 是 `recipe_commands.hpp:39` 在用；
      - :40 `<atomic>` 是 `cut_probe.hpp` 在用；
      - :43 `<cstring>` 是本文件在用，例如 `std::memcpy`；
      - :44 `<fstream>` 是 `stream_pack.hpp` 等片段在用；
      - :4211 `stream_pack.hpp` 定义了 `cmd_recipe_pack_streamed`。
      - IDE 看不到"片段在后面才被包含"这层关系。
    - :1712 `files.same(j, i)` 提示参数顺序可能反了，**不是缺陷**：逐字节比较的结果是对称的，内存版和流式版都会完整比对两个文件。
    - :1862 / :1863 / :2296 / :3213 是风格建议（移入内层作用域、移入 if、改为 constexpr），保留原样。
    - :928 注释里 "Otherwise" 后面缺逗号，已补上。
  - **格式**：用项目的 `.clang-format`（clang-format 22.1.8）检查时，发现本阶段新写的代码有超过 100 列的行，主要在 DEV-058 的 `lzma_sdk.cpp`。
    - 用 `git clang-format 8398e12` 只格式化了本阶段改过的行。
    - 核对：去掉空白和 `//` 后，与 HEAD 逐字符相同；唯一的例外是长字符串字面量被拆成两个相邻的字面量，重建后用法文本逐字节相同（3 933 B）。
    - `lzma_sdk.{cpp,hpp}` 和 `preference_tiers.hpp` 现在没有格式问题。`append4_study.cpp`、`recipe_commands.hpp`、`solid_plan.hpp` 里还有 36 / 20 / 10 处，都在本阶段之前就有，没有改动。
  - 验证（在格式化和指定初始化改完之后）：
    - MSVC Release：0 warning，全量 CTest 52/52；
    - WSL GCC 15 和 clang ASan+UBSan 重建：都是 0 warning，定向 4 项（`lzma_sdk`、`preference_tier`、`bounded_solid`、`append4_fuzz_replay`）都通过。
- 源文件瘦身指导（2026-11-30，主Agent/Claude；用户说"写一个指导md，我让廉价的agent去瘦身"）：[docs/source-slimming-guide.md](docs/source-slimming-guide.md)。
  - 只搬家不装修：把 `append4_study.cpp`（4 448 行）按已有的 `// ----` 节，原样搬进 6 个片段。
  - 写明了不许碰的文件、每一步的搬家核对脚本、构建测试、用法文本和写出字节的核对、记录与提交规则，以及什么时候该停下来问。
  - 核对脚本已在当前工作区上试跑：它正确地把格式化改动识别为"不是纯搬家"。
  - 只写了文档，还没有交给执行的 Agent。
- 用户想法记录（2026-11-29，聊天，想法阶段，未实现）：将来的界面提供两种交互，"改选项 → 生成种子"和"按偏好搜索种子"。
  - 已定：会改变种子的选项和不会改变种子的选项分开放。
  - 不改变种子的那一类具体有哪些、怎么呈现，用户"后面再思考一下"。
  - 已写进 [user-vision §6](docs/user-vision.md#6-用户可理解可编辑的控制) 和 [GUI 功能规划 §2.4 / §5](docs/gui-feature-plan.md#24-seed-相关)。只改了文档。
- DEV-055 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：Zstd 长窗口加多线程 spike（[记录](research/experiments/20261129-zstd-long-mt-main-001/record.md)），用户问"非得 LZMA 不可吗"后选的不引入新依赖的路线。用同一份 491 MB 单帧近似，在 WSL 上测。
  - Zstd 最好的一格（22 级、2^29 窗口）也比 liblzma 9e 大 10.9%，**补不了中间档**（7z 多线程 +2.04% / 85 s）。
  - 定位是快档加快解码：zstd 19 多线程 16 worker 为 +15.5% / 30 s，解码 0.27 s（LZMA 系 2.3 s，快 8–9 倍）。
  - jobSize 64 MiB 时，1 / 4 / 16 个 worker 字节相同；jobSize、窗口、多线程 API 与单线程 API 之别会改变字节。
  - 新发现：同一输入上，LZMA SDK 分块 ×3（+0.81% / 82 s）与 7z 多线程同速，体积小 1.2 个百分点。中间档的候选仍是 SDK。
  - 未在印度正式计时。
- 2026-11-29 用户决定：KindProbe 主线冻结在 `v0.2.1`（"它已经基本完成它的使命了"），另建分支专为 SeedArc"大胆地改动"。
  - 已在用户本地仓库从 `v0.2.1`（`9c2d858`）建分支 `seedarc`：未切换、未推送，主线工作树未动。
  - 用户打算让另一个 Agent 独立完成 KindProbe 的改造（"独立于我们这个项目"）。[kindprobe-requirements-r0](research/ideas/kindprobe-requirements-r0.md) 已改写成自成一体的严格任务书，内容包括：
    - 背景与 DEV-056 的数据；
    - 硬性规则：Git、安全、确定性、依赖与许可、诚实报告；
    - 裁剪范围及其不退化验收；
    - 要报告的事实：载荷压缩状态、ZIP 条目统计、PE 附加数据、CFB/MSI 的 CAB；
    - 接口契约：头 / 尾各 64 KiB 的输入模型；RFC 8785 规范化的 `rules.json`，`ruleset_id` 为其 SHA-256；封闭的结构检查集合及逐字节算法文档；最多 2 次 ×4 KiB 的额外读取；`vectors.jsonl` 测试向量及覆盖要求；独立求值器核对；
    - `seedarc-rN` 附注标签与 CHANGELOG；
    - 必须先问用户的情况。
  - 存还是压的决定仍留在 SeedArc。
- DEV-056 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：[记录](research/experiments/20261129-store-class-main-001/record.md)。
  - 数据：用户的 `Downloads`，19 198 个文件、102 GiB，0 个出错。其中 57% 的字节不值得压（LZMA-6 省不到 2%）。
  - 规则："只看 KindProbe 格式名单"以 83 MiB 的损失跳过 49 GiB，省下约 2 万 CPU 秒；"按类别"太粗（`.rlib` 被误存）。
  - 抽样：首尾抽样会被标签和目录骗；内部抽样会把混合型大文件（ISO、安装程序、APK）整个误存；zstd-1 作探针太弱。
  - 基准修正：大文件只测开头会严重误判 ISO，已改为四段取样。
  - "省多少才压"应进入偏好档。
  - 给 KindProbe 的需求已整理成 [kindprobe-requirements-r0](research/ideas/kindprobe-requirements-r0.md)：冻结规则集、C 接口、载荷压缩提示、PE 附加数据、ZIP 条目统计等。逐文件明细只留在本地。
- DEV-053 完成（2026-11-29，主Agent/Claude，执行者报告、未经审计）：印度用 `018cbbc`（默认窗口 2 × worker）复测速度矩阵（[记录](research/experiments/20261129-window-retest-main-001/record.md)）。任务 `20261129T050147Z-0909789e` exit 0，CTest 51/51，交叉检查一致，已清理。
  - 36 格字节与 DEV-049 / DEV-047 全同。
  - DEV-049 变慢的多帧格子都恢复了：全部 32 MiB×4 为 120 → 90 s（内存版 86），cargo 32 MiB 为 55 → 44.5 s（45），append 64 MiB×3 为 143 → 112 s（123）。
  - auto 的窗口：余量充足时翻倍；cargo dict128 128 MiB 帧保持 2 个 worker、窗口 2。
  - 单线程格子这次也快了 3–10%，属宿主波动。
- 2026-11-29 用户确认两点设计（聊天）：
  - 会改变字节的多线程参数（Zstd 的 jobSize、SDK 的编码器 / mf 模式 / 分块）落在各算法自己的专用段里，即"定长的种子，但是其中不同算法的分段可以不同"。已记入 codec-tree §3.4，位宽待在字段候选表里重算。
  - 一代可以按类用多种算法，但每帧只用一种。已记入 policy-layers §3.1；DEV-033 显示按类分帧在 dev 数据上没有体积收益，价值可能在速度和偏好，待混合数据验证。
- 2026-11-29 用户定下种子的严格性原则（LZMA SDK 讨论中）："线程也写进种子里面"，"作为基线的严格版就应该严格一些，后面可以衍生出各种不严格的版本"。
  - 严格版锁定所有改变字节的因素：编码器及版本、匹配查找模式、分块大小、配方参数。
  - 块线程数、`--jobs` 等不改字节的运行参数不进种子。
  - 宽松版以后再衍生，并须在种子中明示。
  - 已记入 policy-layers §0 和 user-vision §4.1。
- 2026-11-29 用户："现在解除对wsl和本机的限制"，本机和 WSL 可以照常构建和测试，正式计时仍在印度。
- 2026-11-28 用户：暂时有事，**不要在用户电脑上跑测试**，WSL 和本机 MSVC 都不行；先开需要在服务器上跑的长测试。（已于 2026-11-29 解除）之后的构建、测试、基准与 spike 改用服务器：计时用印度，原生 / sanitizer 用 us2，低内存长测用 hk1。原计划在 WSL 做的 LZMA SDK MT 和 Zstd 长窗口 spike 需要另定机器。
- 2026-11-28 用户要求记下将来 GUI 产品版想做的功能，已写成 [gui-feature-plan.md](docs/gui-feature-plan.md)，未排期，开发计划 M6 已加链接。功能包括：基础压缩、解压、追加、校验与整理；像资源管理器一样浏览包内文件；拼包与拆包；Seed 的查看、选择、编辑与比较；导出文件树；解压其他格式（zip、7z、tar、rar 等，需许可审查和安全处理）。
- 2026-11-28 用户厘清种子体系（聊天）：
  - **小种子 = 每代的策略种子**（定长，初次压缩的策略就是第 0 代的小种子，追加时带新策略）。
  - **`.seed` 取代大种子**：从包确定性地算出（全量解码后现场算强哈希，不必改格式）；`.seed` + 最终文件集合 + 同版本编码器能逐字节重放原包。
  - 用户判断"最需要设计的是策略种子，`.seed` 只需完整"。主 Agent 补充 `.seed` 另需四条：版本号、唯一序列化、读取先限额、隐私。
  - **`.seed` 暂缓**（用户："所以.seed目前没有研究价值，暂时先不动它吧"）：有包时它是冗余的；它的约束保留在想法稿里，不安排测量或实现。将来按人能读的规范化文本设计，相当于扩展版的 `describe` 报告，能直接 diff（用户同意，记在 policy-layers §0）。具体作用由用户以后再考虑，研究重点是策略种子。
  - 新想法**拼包**：两个包当作两代拼成一个包，不重压，只搬字节，并生成 `.seed`。
  - 已写[想法稿 archive-splice-r0](research/ideas/archive-splice-r0.md)，在 [policy-layers-r0 §0](research/ideas/seed-policy-layers-r0.md) 加了更新节，在 codec-tree-r0 §5 标注大种子已被取代，user-vision 新增 §4.1。
  - 只改文档，未实现、未冻结（C 级待用户定）。users_idea 两份原稿与已读快照一致（`368ad5b9…`、`550dd2ba…`）。
- DEV-052 完成（2026-11-28 至 29，主Agent/Claude，执行者报告、未经审计）：流式在途窗口（[记录](research/experiments/20261128-stream-window-main-001/record.md)）。
  - 研究旋钮 `--stream-window jobs|all|N`（`6670b8b`）。印度任务 `20261128T172557Z-803bbd0d` exit 0：新工具 CTest 51/51，交叉检查一致；第一次提交 `…d5061b6e` 因脚本漏传 C++ 编译器失败，已修正。us2 `…39f5e7bf`：ASan+UBSan 50/50，solid_recipe 直接运行通过，0 报告。三个现场均已 clean。
  - **原因确认**：窗口 = worker 数时，多帧格子比内存版慢 13–27%，窗口等待累计 25–70 s；2 × worker 时等待为 0，与内存版持平，峰值仍低 11–36%。48 次运行字节全同。噪声约 ±7%。
  - **改动**（B 级，记入 ADR-0009）：流式默认窗口改为 2 × worker（不超过帧数）。`--jobs auto` 时，多出的在途帧只从选完 worker 后剩下的预算里出，worker 数从不因此减少；实际窗口写进 `jobs_auto.stream_window`。`--stream-window jobs` 可复现旧规则。新增测试两例。
  - 验证：MSVC Release 构建 0 warning，全量 CTest 50/50。新用例第一次写了 13 位的预算值，研究工具的数字解析上限是 12 位，于是被拒绝；改成 512 GiB 后，solid_recipe 单独重跑通过（389 s）。WSL GCC Release 51/51，Clang ASan+UBSan 51/51，TSan solid_recipe 通过，均为 0 warning、0 报告。新默认窗口尚未在印度跑速度矩阵。CLion 未运行。
- DEV-049 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：印度复测流式 `recipe-pack`（[记录](research/experiments/20261128-stream-retest-main-001/record.md)）。`634c7a3`，独占任务 `20261128T144054Z-3cab422d` exit 0，CTest 51/51，交叉检查一致；fetch `b98e8eef…` 核验后已 clean。
  - 36 格字节与 DEV-047 全同。
  - 峰值内存：worker 数不变的分帧格子少 8–37%，整体帧少 8–18%。
  - `--jobs auto` 多分到 worker：全部 64 MiB 帧 2 → 3（177 → 126 s），cargo dict128 128 MiB 帧 1 → 2（167 → 100 s）。
  - **待查**：worker 数没变的多帧格子本次偏慢，全部 32 MiB×4 为 86 → 120 s，cargo +22%，append 64 MiB +16%。疑为流式"在途帧 ≤ worker"窗口的队头阻塞，未验证，也不能排除 VPS 噪声。验证需在同一台机器上交替跑新旧工具（不在 WSL）。
- DEV-050 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：WSL 大机器矩阵（[记录](research/experiments/20261128-wsl-speed-matrix-main-001/record.md)）。16 线程 / 15 GB，跑两轮。
  - 36 格字节在两轮之间、与印度 DEV-047 之间都全同（worker 1–16、读入方式、编译器都不同）。
  - 全部树：32 MiB×16 为 34.7 s / +14.6%（6.3×，比 xz -T0 小且快）；256 MiB 帧 +0.9–1.7% / 119–124 s；7z 多线程 +4.25% / 62 s，仍占中间档。
  - 并行度受帧数限制，不受内存限制。要补中间档，需要帧内并行。
  - 解码比 xz 慢 1.29×。笔记本两轮波动 −15% 到 +10%。
- DEV-051 完成（2026-11-28 至 29，主Agent/Claude，执行者报告、未经审计）（[记录](research/experiments/20261128-native-fuzz-main-001/record.md)）。
  - us2：任务 `20261128T141746Z-1dfb9a56`，已 clean。GCC 14 Release 51/51；写包哈希 = MSVC；Clang 20 ASan+UBSan 50/50，solid_recipe 直接跑通过（2 602 s，超过 CTest TIMEOUT 属性所以单独跑）；0 warning，0 sanitizer 报告；fuzz 冒烟 300 s 0 产物。
  - hk1：10 h fuzz，任务 `20261128T155559Z-af3d2d5f` exit 0，已 clean。36 861 922 次执行，0 产物，cov 2355 → 2407，峰值 RSS 477 MiB；最小化语料 1 138 个（`fd3a09c8…`）存进记录目录。
- 2026-11-28 用户安排并行分工（"按这个分工开始"）：印度 DEV-049 流式版速度矩阵（任务 `20261128T144054Z-3cab422d`，`634c7a3`，SeedArc 格子）；WSL DEV-050 大机器矩阵（16 线程 / 15 GB，两轮，数据从本机拷入 WSL 并按 DEV-040 清单 `a9dbb0a5…` 逐文件核对，7-Zip 用 WSL 已装的 26.00，xz / zstd 用 vcpkg 同源码编译）；us2 DEV-051 原生 GCC / Clang ASan+UBSan 全量（任务 `20261128T141746Z-1dfb9a56`）并编 fuzz 包，之后 hk1 长 fuzz。不上传新数据。
- DEV-046 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：解码比同库 xz 慢的原因（[记录](research/experiments/20261128-decode-profile-main-001/record.md)）。**主因是 `core/archive.cpp` 的 CRC32C 逐位实现**：本机 111–112 MB/s，slice-by-8 2.4–2.5 GB/s（22×）；解码时要对包体（约 74 MB，`scan` 校验记录）和原文（545 MB，每文件 CRC）各算一遍，约 5.5 s。同一个 "全部"32 MiB 包（73 797 342 B，与印度同大）verify 解码 8.0 s，临时换成单表查表后 4.1 s（byte_exact 仍 true），还原后回到 8.0 s；代码未改。LZMA 解码与解析 / 拷贝不是瓶颈。打包端每文件 CRC 估约 4.9 s（快档的 ~5%）；生产库 M2/M3 路径用同一函数。**已按用户决定改为 slice-by-8**（`core/archive.cpp`，编译期表、小端逐字节拼字、无 SIMD；值不变、不改格式）：新增 RFC 3720 向量与"= 逐位定义"的偏移 / 长度 / 增量对照测试；MSVC 50/50、WSL GCC 51/51、Clang ASan+UBSan 全量 51/51，0 警告 0 报告；固定包哈希 GCC = 新 MSVC = 改动前参考。本机复测同一包：解码 8.1–8.4 → 3.4–3.5 s，打包墙钟 42–43 → 32.5–33 s，输出逐字节不变。未在印度复测，CLion 未运行，fuzz 未重跑；未提交。
- DEV-045 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：速度矩阵（用户"下一步是印度的速度实验"同意；[记录](research/experiments/20261128-speed-matrix-main-001/record.md)，[表](research/experiments/20261128-speed-matrix-main-001/preview.md)）。帧 32/64/128/256 MiB/整体 × 字典 预设/128/256 MiB × `--jobs auto`（50%，受内存限时再跑 75%）；印度独占任务 `20261128T085321Z-1cc99cf0` exit0、10 355 s、日志未截断，CTest 51/51、0 警告、写包交叉检查 GCC = MSVC；fetch `45ef0741…` 核验后已 clean；复用服务器上 DEV-040 数据副本，未上传新数据。结果（"全部"树）：小档 整体 dict256 单线程 64 378 752 B / 457 s，比 xz dict256 小 0.13%、快 1.03×，比 7z -md=256m 小 3.9%（7z 单线程 331 s、默认线程 208 s / +4.0%）；快档 32 MiB 帧 4 线程 94 s（4.9×）但 +14.6%（append-r1 dev 仅 +1.5%）；中间段被 7z 默认线程占据，SeedArc 最近点 128 MiB/dict128 + 75% 预算 186 s / +7.1%。6 GB 机器上内存卡线程：50% 预算下 128 MiB 以上只开 1 线程（常驻 + 预留 ≈ 2× 输入，流式读入可腾出）。64 MiB 帧在"全部"上比 32 MiB 还大 2.0%（边界噪声）。**新发现**：SeedArc 纯解码比同库 xz 慢 2–3×（全部 8–9.6 s 对 3.5 s），与帧大小无关，疑在研究工具解码路径，待剖析。每格一次、仅 dev、单机；未定偏好档（待用户）。CLion 未运行；未提交。另记：DEV-044 实际已提交为 `0acaa4b`（HANDOFF §3 写"未提交"已过时）；DEV-044 默认 zstd trailer 改变了 `check_bounded_solid` 固定包哈希，`--trailer raw` 仍等于旧参考，属预期。
- DEV-033 完成（2026-11-26，主Agent/Claude，执行者报告通过、未经审计）：现有编解码器没用上的能力，整帧实测。唯一明确收益是 LZMA2-9e（比 LZMA2-9 再小 1.6–2.7%，编码慢 1.3–1.9×，解码不变，现有解码器即可解）；LDM 强开、Zstd-22、BCJ、按类分帧都不值得；Zstd 多线程输出与线程数无关但与单线程不同，只在能切成多任务的大帧上提速。按 32 MiB 分帧的完整归档复测后收益成立（LZMA2-9e 比 LZMA2-9 小 2.72% / 2.08%，编码慢 1.4–1.7×；LZMA2-6e 同样有效）；用户已接受 [ADR-0007](docs/decisions/0007-recipe-lzma2-extreme.md)，extreme 进入允许集（DEV-034；多线程另议），见[记录](research/experiments/20261126-codec-capabilities-main-001/record.md)。
- DEV-044 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：压缩 trailer（[ADR-0010](docs/decisions/0010-compressed-trailer.md) 用户接受并实现；[记录](research/experiments/20261128-zstd-trailer-main-001/record.md)）。修订 5 头部 bit 2，trailer 存 `原始长度 | 一个 zstd-19 帧`，原始长度 ≤ 256 MiB 先查后分配；新归档默认压缩，`--trailer raw|zstd` 前置选项，append 沿用原形式（相反显式选项拒绝），consolidate 默认沿用；`trailer-recode`（单代互转，与直接打包逐字节相同）、`trailer-fault`（9 种故障，均被三个读取路径拒绝）；describe 报告 trailer 形式与大小。实测整包节省与 DEV-041 估算差 ≤ 38 B，打开索引不变慢（41–48 ms 对 50–63 ms）；最终配方 lzma2-9e-dict256MiB/整体/去重在五棵 dev 树上均小于 7-Zip 26.03 与 tar|xz -9e（如 cargo 18 549 109 B 对 18 931 714 / 19 539 944）。MSVC 50/50、WSL GCC 51/51、ASan+UBSan 22/22（solid_recipe 因 900 s 截停，TIMEOUT 改为 2400 s 后单独 799 s 通过），0 警告；fuzz 1 201 s 2.69M 次 0 artifact。retag/realias 夹具源包与 solid_search 表示对比改用 `--trailer raw`。CLion 未运行；未提交。
- 2026-11-28 用户定下全局超时规则：墙钟超时软超时先提醒、硬超时（默认 max(3×软, 软+30 min)）才停止并如实报告；已写全局 skill `soft-timeout`（含包装脚本）与全局 CLAUDE.md 一节，安全阀（fuzz 单输入超时、内存 / 磁盘上限、远端预算）不放宽。
- DEV-043 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：配方 LZMA2 字典字段（[ADR-0011](docs/decisions/0011-recipe-lzma2-dictionary.md)，用户“加字典字段”授权的 C 级允许集合扩大；[记录](research/experiments/20261128-lzma2-dict-main-001/record.md)）。Seed bit 17–19 / 显式 bit 18–20 的 dict 码（0 预设、128/256/512/1024 MiB），文本 `lzma2-9e-dict256MiB`，仅编码端、解码不变；Zstd 带字典、保留位 bit 20 / 21、码 5 和错误拼写均拒绝。MSVC 50/50、WSL GCC 51/51、ASan+UBSan 22/22，0 警告；fuzz 语料回放 19 个通过（本轮未新跑 fuzz）；3 个固定小包 GCC = MSVC SHA；CLion 未运行。dev（本机、jobs 1）：256 MiB 字典使整体去重 append −0.09%、cargo −3.68%、rustup −9.06%、全部 −7.43%；rustup / 全部 / append 已小于 7-Zip 26.03（−4.8% / −2.4% / −1.3%），cargo 仍大 2.6%（未压缩 trailer，扣估算后 −2.0%）。代价：打包峰值内存 1.3–2.1 → 2.8–4.2 GB（1024 MiB 全部 6.2 GB），解码内存不变；默认配方未改，交偏好档决定。未提交。
- DEV-042 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：7-Zip 版本差原因（[记录](research/experiments/20261128-7zip-version-main-001/record.md)）。同机对照（用户同意下载与印度同一二进制的 7zip 23.01 .deb，SHA 核对一致，用后已删）：23.01 加 `-md=256m` 与 26.00 逐字节同大，**差距全部来自 -mx9 默认字典 64→256 MiB**，平台差可忽略；BCJ2 在 rustup 上反而 +4.7%，按类型排序无益。同一 liblzma 的 xz 换 256 MiB 字典：rustup −9.2%、cargo −4.7%，均小于 7-Zip 26。可吸收：LZMA2 字典字段（codec-tree LZMA2 槽 dict，需配合整体 / 大帧；编码内存约 10× 字典，未实测），改允许集合属 C 级待用户决定；BCJ / 排序暂不吸收。
- DEV-040 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：外部基线对比（[记录](research/experiments/20261128-external-baseline-main-001/record.md)）。印度任务 `20261128T023022Z-fa316d20` exit0、日志未截断、fetch SHA 核验；三次尝试（含失败的 `20261127T172510Z-01c7ff14`、`20261128T022718Z-493d65fb`，失败日志已留存）均已 clean；服务器上的数据副本 /home/sc/seedarc-data/dev040 保留，删除待用户决定。树为 append-r1 dev、cargo、rustup、全部（**更正**：此前写“含 native-bin”有误，未包含）。结果：32 MiB 帧去重比 7z 23.01 -ms=32m 小 1.9–4.4%；整体去重比 tar|xz -9e 大 0.47–3.2%（rustup 已最小），扣 DEV-041 trailer 估算后四树均小 0.11–1.25%，差距主要来自未压缩 trailer；--jobs auto 4 线程最快（全部 90 s，7z 106 s）；单文件提取 32 MiB 帧与 7z 小块同档；内存 1.3–2.2 GB 偏高（研究工具整批载入）。Linux 下 auto 实测峰值均在估算上界内（ADR-0009 遗留验证）。zstd --long 在 cargo 上 −16.5%，提示 Zstd 槽的窗口 / LDM 值得测。DEV-040b RAR 本机补测（[记录](research/experiments/20261128-external-rar-main-001/record.md)，用户许可证，脚本 [external_rar.py](research/scripts/external_rar.py)）：RAR 7.23 比本机 7z 26.03 大 8–19%，单线程快约一倍；**本机 7-Zip 26.03 比印度 23.01 小 4.3–7.8%，在 rustup / 全部上比 SeedArc 整体去重小约 5%（扣 trailer 后仍小）**，原因已由 DEV-042 查明（默认字典）。RAR 结果是否公开待用户看许可条款。
- 2026-11-27 用户方向：DEV-040 外部基线对比用于吸收其他工具的优点。分析时按差距来源逐项拆解（trailer、BCJ 等过滤器 / 可执行文件、按类型排序与固实块、窗口 / 字典与长距离匹配、去重、线程扩展、单文件提取延迟），每项给出可测的候选改进，不只报胜负；采纳仍按 ADR / 权限分级。
- 2026-11-27 用户新想法（聊天）：Seed 总长固定，内部分段按算法变长（前缀码标签，参数多的算法标签短、参数位多）。已写[想法稿 codec-tree-r0](research/ideas/seed-codec-tree-r0.md)：公共前缀 9 位 + 标签 `0` Zstd / `10` LZMA2 / `110` Store / `111` 保留 + 算法专用段；修订 3 合法配方仅占已用 17 位的 10.4%。同日补充大小两层种子（§5）：小种子每代写在 GEN 记录，大种子由工具从整包算出（全局参数 + 代数 + 小种子链 / 文件清单摘要），追加后随之改变（用户否定了“固定取第 0 代”的建议）；小种子存完整配方（用户决定）；定长大种子只能认出 / 检验，完整复现改用变长历史种子（全局段 + 小种子链 + 熵编码的每文件代号，§5.6，需追加只增不改，未核对），文本形式分段、代号段 Base64url + 校验、超长存 .seed 文件（§5.7）。同日再写[想法稿 policy-layers-r0](research/ideas/seed-policy-layers-r0.md)：定长策略种子记录压缩思想（128 位，分类器 + 每类配方槽），计划写进包，不定长 .seed 存每文件强哈希 / 帧布局，用于无旧包的增量重压（帧边界连锁移动待解，属 C 级）；用户定验收口径为“较优解即可”，线为“不输强默认”（完整归档字节不大于强默认，暂定 DEV-038 的 lzma2-9e/frame-32MiB/dedup；时间如实记录、不设线）；用户补充“较优”由使用者偏好决定（快档 / 小档各有强默认，按档不输或不被支配），策略种子全局段留偏好档字段，另设彩蛋种子：用户定为有自然语言字面含义的字符串、完全脱离策略种子系统、各做独特算法，定位为官方建议或趣味压法、须向用户说清（可列出名字 / 含义 / 取舍 / 版本）；建议类彩蛋复用策略种子（展开为官方策略种子，用户决定），趣味类才有独立算法（§7；主 Agent 建议注册表 + `egg/` 前缀、不哈希任意串、解码不依赖彩蛋、确定且有界；六条约束用户已接受）。未实现、未运行；改 Seed 表示属 C 级，待用户定 W 与首批专用参数。users_idea 两份原稿哈希核对未变（0cd267f5…、0c909c91…）。
- DEV-041 完成（2026-11-28，主Agent/Claude，执行者报告、未经审计）：trailer 大小测量（[记录](research/experiments/20261128-trailer-probe-main-001/record.md)）。trailer 每文件 71–109 B、未压缩，LZMA-9e / zstd-19 可压 4.4–5.4×；以 DEV-038 LZMA2-9e 去重归档计，压缩后整包 cargo −4.0%、npm −3.5%、全部 −1.4%、append-r1 dev −0.6%。[ADR-0010](docs/decisions/0010-compressed-trailer.md)（zstd-19 压缩 trailer、头部标志 bit 2）提议中，C 级，待用户决定。
- DEV-039 完成（2026-11-27，主Agent/Claude，执行者报告通过、未经审计）：并行编码内存预算测量。新增 `solid_encoder_memory`（core/codec，LZMA2 用 `lzma_raw_encoder_memusage`；Zstd 按实际参数初始化编码上下文读 `ZSTD_sizeof_CCtx`，因 zstd 1.5.7 的估算函数遇 LDM 整数除零）与研究命令 `memory-estimate`。545 MB 树 × 8 配方 × jobs 1–8：每 worker 斜率 Zstd-19 111 MiB、LZMA2-9 273 MiB（32 MiB 帧）、799 MiB（128 MiB 帧）；估算全部 ≥ 实测（1.16–1.59×），归档 SHA 与 jobs 无关；慢配方 8 线程 4.2–5.2×，快速 Zstd 仅 1.2–1.5×。规则 `jobs = clamp(floor((预算 − 常驻 − 本代原始字节) / 估算), 1, min(16, 核数, 帧数))`；用户选定正式 CLI 默认 auto、预算 50% 物理内存、快速 Zstd 同规则（[ADR-0009](docs/decisions/0009-solid-encode-worker-budget.md)），研究工具实现 `--jobs auto [--memory-budget BYTES]`，默认仍为 1。MSVC 50/50、WSL GCC 51/51、ASan+UBSan 22/22（0 警告）；只测 Windows 峰值工作集；CLion 未运行。见[记录](research/experiments/20261127-parallel-memory-main-001/record.md)。
- DEV-038 完成（2026-11-27，主Agent/Claude，执行者报告通过、未经审计）：[ADR-0008](docs/decisions/0008-recipe-whole-file-dedup.md) 已接受（用户"Accept, implement"，全部按推荐，整帧配方也允许）并在研究工具实现：`/dedup`（Seed bit 16、显式第二字 bit 17），同代同组逐字节相同的非空文件写成别名条目，帧边界不变。4 棵 dev 树 × Zstd-19 / LZMA2-9e × 32 MiB：帧字节与 DEV-036 `dedup_same_cut` 逐字节相同，trailer 不变；完整归档 cargo −5.6–5.7%、append-r1 dev −3.7–3.9%、合计 −1.7–1.8%、rustup −0.1%。MSVC 50/50、WSL GCC 51/51、ASan+UBSan 22/22（均 0 警告），固定小包 GCC = MSVC SHA，fuzz 1200 s 2 876 991 次 0 artifact；CLion 未运行（MCP 连接失败）。见[记录](research/experiments/20261127-dedup-recipe-main-001/record.md)。
- DEV-037 完成（2026-11-27，主Agent/Claude，执行者报告通过、未经审计）：有界固实切点规则测量（研究命令 `cut-probe`，不改格式，规则事先固定于 [frame-cut-r0](research/ideas/frame-cut-r0.md)）。4 棵本机 dev 树 × Zstd-19 / LZMA2-9e × 32 MiB：只平移边界的噪声范围达 −3.5%…+5.5%（因树而异）；sim-w50 在 cargo −5.7%、合计 −1.3–1.4% 超过噪声但 rustup +0.4%，sim-w25 在合计 +2.8–3.1%，path / balanced 更差——按预定标准没有规则通过，不采用、不进配方。后续（按实际压缩选切点的上限 / 全局划分 / 先做去重）待用户决定，见[记录](research/experiments/20261127-frame-cut-main-001/record.md)。MSVC 0 警告、WSL GCC 51/51、ASan+UBSan 22/22；CLion 未运行（MCP 连接失败）。
- DEV-036 完成（2026-11-27，主Agent/Claude，执行者报告通过、未经审计）：整文件重复测量（研究命令 `dup-probe`，不改格式）。新建本机 dev 数据集 [dup-local-dev-r1](research/datasets/dup-local-dev-r1.md)（Cargo / rustup / npm，545 MB，保留自然重复）：候选中重复字节 cargo 11%、npm 10%、rustup 3%。32 MiB 分帧、保持原帧去重：cargo −5.8–6.0%，append-r1 dev −3.8–4.0%，三池合计 −1.7–1.8%，整帧几乎无收益；印度两棵 DEV-023 树按构造无重复，收益 0。意外发现：只移动帧边界就能让合计结果差约 3%，按内容选切点值得单独研究。去重格式 ADR / 切点研究待用户决定，见[记录](research/experiments/20261127-dup-probe-main-001/record.md)。未提交。
- DEV-035 完成（2026-11-26，主Agent/Claude，执行者报告通过、未经审计）：有界固实写入端按帧并行编码（`--jobs N`，1–16，默认 1），归档字节与线程数无关，不改格式和配方。本机 230 MB / 8 帧：LZMA2-9e 119.9→27.8 s（8 线程 4.3×），Zstd-19 71.2→27.2 s；峰值内存随线程数增长（9e：820→2624 MiB）。印度复测（4 核，两轮）：源码 9 帧上 LZMA2-9e 211.3→62.5 s、LZMA2-6e 3.30×、Zstd-19 3.37×，所有包与线程数无关、与 DEV-033 完整归档大小相同；文本只有 3 帧，封顶约 2×。见[记录](research/experiments/20261126-parallel-frames-main-001/record.md)。未提交。
- DEV-034 完成（2026-11-26，主Agent/Claude，执行者报告通过、未经审计）：按 ADR-0007 把 LZMA2 extreme 加入配方允许集（`solid/lzma2-<n>e/...`，Seed bit 15，显式第二字 bit 16，映射修订仍为 3，解码器未改）。MSVC 50/50、WSL GCC 51/51、Clang ASan+UBSan 22/22，均 0 警告；两个固定 extreme 包的 SHA 在 MSVC 与 GCC 上一致。CLion 诊断未运行（MCP 连接失败）。未提交。
- DEV-030 / 031 完成（2026-11-26，主Agent/Claude，执行者报告通过、未经审计）：(1) 整理代价：源码类第4代整理可省 Zstd-3 10.7% / Zstd-9 13.0% / LZMA2-9 15.0%，文本类≤1%；`consolidate-check` 成本≈一次全新打包+全量解码，并不便宜，门槛仍待用户定，见[记录](research/experiments/20261126-consolidate-main-001/record.md)；(2) 跨CPU / 跨构建：同一份数据上46个包+2个探针结果，在印度(Zen 2)、us2(Sandy Bridge，无AVX2)、hk1(Zen 3)、Windows MSVC 上，用印度构建、us2 本机构建和 MSVC 构建，全部逐字节相同；us2 本机 GCC 14 Release 49/49、Clang 20 ASan+UBSan 49/49，0警告、0报告，见[记录](research/experiments/20261126-cross-cpu-main-001/record.md)。新增服务器：vps-us2 / vps-hk1（用户授权可随意使用，经 Tailscale；任务工具派生副本在不进 Git 的 `research/local/`）。**时间与内存的正式测量仍统一在印度**，另两台用于体积 / 正确性 / 跨环境核对和长测。
- DEV-026 / 027 完成（2026-11-26，主Agent/Claude，执行者报告通过、未经审计）：(1) 提取索引开销源码类78.9→30.7ms（清单检查提速，规则不变，新增全码位CaseFolding与ASCII快路线等价测试），32MiB单文件提取121→69ms；(2) 固实帧新增LZMA2与Zstd 1–19（ADR-0006允许集扩大），单CPU曲线：LZMA2-9比Zstd-19小3.4%（文本2.8%）且更快，Zstd-15几乎无价值，低档LZMA2被Zstd压过，LZMA2提取约慢2倍，32MiB分帧对各算法都约+1–2.5%体积换6.5–6.9×提取；(3) 多代追加漂移累积：Zstd-9每批15%，4次后比重建大约15%（Zstd-3约12%），下一步优先研究用旧数据训练字典降低漂移。MSVC 47/47、WSL GCC 48/48、ASan+UBSan 19/19、印度48/48，0警告。见[记录](research/experiments/20261125-codec-curve-main-001/record.md)。未提交推送。

- 2026-11-25 用户明确Seed定位：Seed是表示工具，让人知道自己在用什么压缩并固定该方式，是重要特征而非全部（已记入[user-vision §4](docs/user-vision.md#4-seed-应承担什么作用)）。据此发现现行修订2 Seed只编码分组规则 / 组数，帧上限与Zstd-9不在Seed内。已起草[ADR-0006 Seed配方r1](docs/decisions/0006-seed-solid-recipe.md)（候选，未实现）：配方含分组、帧上限档位、算法 / 级别，新映射修订3，读包时核对帧边界与配方一致，新增describe。新修订属C级；用户同日确认三项均按推荐（固定帧档、现在加入算法 / 级别字段且只允许Zstd-9、严格核对帧边界），授权在研究工具实现映射修订3。**已实现（DEV-025）**：新增recipe-pack / recipe-append / describe；读取时按配方重算帧划分、不符即拒绝（全量解析、索引提取、describe均经过）；bounded-pack / bounded-append仍写修订2且字节不变。新CTest `research.solid_recipe`含互换标签伪造包的拒绝测试。MSVC 47/47、WSL GCC 48/48、Clang ASan+UBSan相关6/6，0警告。未经独立审计；未提交推送。

- DEV-024 真实提取首轮测量（2026-11-25，主Agent/Claude，执行者报告通过、未经主模型审计）：DEV-023两棵最终树，四档四轮平衡，access-profile与extract-profile同样本对照；归档SHA与DEV-023完全一致。源码类真实提取32/64/128MiB比整段快3.9–4.4× / 3.0–3.2× / 约2.7×（大于内存诊断的约3.0/2.2/1.6×），每次只读包的23–61%；但约79ms固定花在读取解析752KB索引，占32MiB档121ms的约65%，是下一优化点。文本32MiB约2×；**更正DEV-023**：文本64MiB真实提取0.93–1.10×（噪声内），因整段档也只解到目标文件。热缓存、无fsync、单机，不设默认。见[记录](research/experiments/20261125-bounded-extract-main-001/record.md)。未提交推送。

- DEV-024 索引式真实单文件提取已实现（2026-11-25，主Agent/Claude）：append4_study新增`extract` / `extract-profile`，只做定位读取（头部、footer、trailer、GEN记录、目标帧），帧只解到目标文件末尾，校验文件CRC32C，经SafeOutputDirectory落盘（独占临时、commit复核、不替换）；不做全包记录扫描交叉核对，只支持修订5固实。`parse()`拆出`parse_index()`，全量解析的检查不变；Windows改为宽字符命令行取UTF-8参数（修复非ASCII参数）。新增CTest `research.bounded_extract`（逐文件逐字节、读取量小于包、与access-profile同样本、各类失败不留输出）。MSVC Release 46/46、WSL GCC Release 47/47、Clang ASan+UBSan相关5/5，均0警告 / 0 sanitizer报告。尚未在dev数据上测量真实提取耗时与I/O；无fsync、热缓存的限制见[说明](research/ideas/bounded-solid-r0.md)。未提交推送。

- DEV-023 有界固实扩展dev执行完成（2026-11-25，主Agent/Claude，执行者报告通过、尚未经主模型独立审计）：阶段A复算DEV-022 0数值差异；新登记[bounded-expand-dev-r1](research/datasets/bounded-expand-dev-r1.md)（源码268.4MB / 11,285文件；文本81.6MB / 49文件，低于128MiB目标，按规则排除2个enwik8切段及含NUL的4个Silesia文件）与[预登记配置](research/configs/bounded-expand-dev-r1.json)。印度独占任务`20261125T154526Z-8e750889` exit0，496命令 / 128主编码全部verify、四单元独立审计及本机复算一致，ELF与DEV-022同SHA，CTest46/46，smoke归档Windows/Linux一致；bundle核验后已clean。源码类32/64/128MiB比整段+0.96/+0.57/+0.49%（比mixed dev大），读取 / 解码诊断约3.0×/2.2×/1.6×；文本64MiB重建−0.019%且约1.3×，128MiB与整段同SHA（给出0.87–1.61×噪声带）。追加 / 重建墙钟0.26–0.69，追加包比同档重建大源码3.7–6.7%、文本0.1–0.5%，旧原文重压0但复制整个旧包。32次故障诊断接受错误字节0，3个翻转点不足以给帧档排序。dev / 热缓存 / 单机，不设默认、不改选项表、不归因Seed；未提交推送。见[记录](research/experiments/20261125-bounded-expand-main-001/record.md) / [表](research/experiments/20261125-bounded-expand-main-001/preview.md)。

- DEV-023 测试执行任务书已准备（2026-11-24）：见[廉价模型测试计划](docs/test-execution-plan.md)。先复算DEV-022，再登记源码/文本dev分层、10%/40%新批次和四帧档平衡矩阵；只授权本任务运行器、清单与分析，不改协议或压缩实现。尚未委派、未启动远端测试。代码检查点 `d03cdaa` 已提交并推送 `origin/main`，下方各历史条目中的“未提交”描述其当时状态。用户原稿两份SHA与已读快照一致；采用最新联合取舍方向，真实落盘提取/多codec与恢复设计留待后续实现。

- DEV-022 四轮平衡复测完成（2026-11-24，主Agent）：同C++ / mixed dev四档各占一次第1/2/3/4位置，重建 / 固定第3代父包末批追加顺序交替，120命令 / 44包verify / 32提取profile通过，所有归档SHA与DEV-021一致。64MiB体积+0.050%，四轮同轮读取诊断快2.07–2.33×；32MiB+0.470%、快2.90–3.33×，改善均复现；压缩调用约11–12s，无吞吐大突破结论。32MiB追加中位3.410s vs同档重建11.906s，第4代包大4.699%，仍复制40.05MB旧包。已建立无通用默认的[研究选项表](research/configs/bounded-solid-options-r0.json)，未接正式CLI / GUI。Linux46/46、13固定包一致，ELF与DEV-021同SHA；ASan沿用同源4/4未重跑。任务`20261124T102611Z-2912f5b3` exit0、输入 / bundle及独立审计通过、已clean，无运行任务。四轮仍是同数据 / 热缓存，下一步扩数据、真实提取落盘与I/O边界，再同时间多codec比较；未提交推送。见[记录](research/experiments/20261124-bounded-repeat-main-001/record.md) / [复测表](research/experiments/20261124-bounded-repeat-main-001/preview.md)。


- DEV-021 有界固实首轮dev完成（2026-11-24，主Agent）：固定Zstd9在文件之间新增32/64/128MiB硬帧上限，已有帧表 / v4/v5语义不变；旧读者兼容、默认包字节不变。237MB mixed dev的128命令 / 40包往返 / 20对载荷、20提取 / 8损坏剖析通过；64MiB体积+0.050%，提取中位587.8→252.3ms（2.33×），32MiB+0.470%、200.0ms（2.94×）；编码11.46–12.27s，无压缩速度大突破结论。32MiB末批18.39MB追加3.35s vs重建11.73s，但第4代包比同档重建大4.70%，仍复制40.05MB旧包。损坏仅索引完好条件，非通用恢复；Seed / 显式相同收益。Windows45/45、Linux46/46、相关ASan4/4，夹具CRLF差异修复后13包跨平台SHA一致，原始证据保留。任务`20261124T092901Z-14334bcf` exit0，主 / 补查bundle及输入哈希独立核验，已clean，无运行任务；未提交推送。单遍dev不冻结预设，下一步轮换复测 / 扩数据，再处理全包I/O与多codec可比曲线。见[完整记录](research/experiments/20261124-bounded-solid-main-001/record.md)与[观测表](research/experiments/20261124-bounded-solid-main-001/preview.md)。


- 2026-11-24 用户进一步明确取舍由用户选择：优先速度、体积、损坏恢复、单文件提取或补加新文件，以少量 / 无牺牲换取明显优势。追加与单文件提取并列核心；分别计旧数据读写 / 重压量、提取额外解码量、多轮追加后的完整包大小和生命周期成本，不能隐藏定期全量重压。偏好 / 可接受代价范围及预设待实测设计，当前未实现用户选择接口，有界帧读取诊断已有dev观察（见上方），未宣称压缩吞吐或通用恢复优势。两份users_idea原稿哈希复核未变，最新聊天决定已纳入[联合计划](research/ideas/speed-resilience-r1.md)。

- 2026-11-24 用户最新主目标：接近固实压缩率时提高速度与损坏隔离 / 恢复性，或相同实际压缩时间下取得更小完整包；不能只与各算法的单项极值比较。DEV-019/020分组体积搜索收尾为机制基线，后续先成熟codec / 整段固实 / 有界分段的可比速度—大小曲线及故障恢复，再让Seed描述 / 选择 / 复用计划。规划 / 搜索和冗余成本全部计入。详见[联合计划](research/ideas/speed-resilience-r1.md)；多codec / 真实I/O主实验尚未运行，有界帧dev进度见上方。

- 2026-11-24 用户明确：当前阶段暂不考虑CLion建议性优化，集中IDE检查暂缓且不阻塞本阶段；安全错误、真实构建与往返验收仍保留。历史IDE覆盖事实不改写。

- DEV-020 异构 / 真实版本机制基线完成（主Agent，2026-11-24）：237MB / 7,993文件，正式6.12.5补丁127修改 / 7,866不变，路径投影严格核验。v0全29最佳dir2/k3，只比默认少6,209B、规划321s；v1旧计划重压反而比默认多11,552B，冷热8次同为41,507,556B / 约87–89s，默认41,512,683B / 11.56s。达到相同质量热5次 / 冷6次仅为轨迹观察，不是已实现提前停止；按用户最新速度优先标准不主推该体积搜索。25命令 / 10包往返 / 5载荷比较、Linux45/45与Windows功能夹具通过；C++ / ELF与DEV-019相同，ASan未重复（沿用同快照2/2）。任务`20261124T082849Z-65827d9a` exit0、fetch / 上传哈希及独立审计通过，已clean，无运行任务；未测恢复，无安全性优势声明，未提交推送。下一阶段见上方联合目标，CLion按用户明确授权暂缓。详见[记录](research/experiments/20261124-solid-version-main-001/record.md)。

- DEV-019 固实预算搜索 / 首轮dev完成，IDE待补（2026-11-24，主Agent）：共享Zstd-9强固实管线新增29具体计划的near-r1 / enumerate预算搜索和显式rule:k入口，旧v4/v5格式 / 语义不变。Windows44/44，印度Release45/45与相关ASan+UBSan2/2，旧包兼容、32个既有样例字节一致。相对根路径512MiB dev的25命令 / 10包往返 / 5对载荷通过；固定默认56,739,671B / 23.86s，旧计划直接追加60,711,163B / 11.13s（大7.00%），冷热搜均56,739,671B / 约85s，4次完整编码无新增收益。初始计划0使冷热起点 / 候选相同，仅测4/29，不宣称全域最优、热启价值或Seed独立优势。任务`20261124T075308Z-0ab63a9b` exit0，fetch / 源码哈希和独立原始指标审计通过，已clean，本轮无运行任务。下一步登记预算梯度、异构 / 真实版本变化dev和非默认旧计划复用；CLion按用户选择待补，尚未提交推送。详见[本轮记录](research/experiments/20261123-solid-search-main-001/record.md)。

- DEV-018 固实策略Seed最小闭环已实现，IDE待补（2026-11-23，主Agent）：新实验头部修订5 / solid-plan-r1映射2，seed-solid与explicit-solid共享既有Zstd-9固实帧编码；旧v4三模式字节 / 双向读写兼容。Windows Release43/43，印度Release与ASan+UBSan各44/44，0构建警告 / sanitizer报告；32份新修订小夹具跨Windows/Linux归档SHA完全一致。512MiB dev零搜索40命令 / 15包逐字节校验 / 10次载荷比较通过；初始和三批追加载荷与旧固实完全相同，最终新两表示均65,818,274 B，仅比旧固实多56 B元数据，regroup后多8 B。任务 `20261124T065628Z-509e5ae7` exit0，fetch SHA已独立核验，已clean临时工作区，本轮无运行任务。未实现固实搜索 / B-mix / 新修订恢复分卷，仍非全流式，不声称压缩增益；下一步在同固实管线上加有限预算搜索 / 旧计划复用 / 显式同算子对照。用户本轮暂不便前台，CLion集中诊断待补，不宣称阶段全部验收完成。详见 [执行记录](research/experiments/20261123-solid-seed-main-001/record.md) / [策略说明](research/ideas/solid-seed-r1.md)。

- 2026-11-23 用户最新研究优先级（在本轮结果之后）：利用现有成熟策略，先在固实 / 固实分段等强策略上最小接入 Seed，再重点做大规模优化与测试；小 / 简单输入不专门追求 Seed 搜索收益，可保留强默认策略和零搜索路径。已核对 v4 的 seed / solid 当前互斥，旧比较混入分块与固实布局差，不能作为“同一成熟策略上附加 Seed”的结论。下一步改为同编码路径的 Seed / 显式计划接入与零搜索验收，再进入已验收 512 MiB dev 范围；不以先制造复杂空间或开发索引优化器为前置任务。最小接入与零搜索验证现已完成，见上方DEV-018；不更改旧v4格式 / 种子语义；小文件近似等价是用户工作判断而非新增实测结论。详见 [最新定位与顺序](research/ideas/seed-append-main-r2.md#9-用户最新定位在成熟策略上使用-seed重点测大规模)。users_idea 原稿两份哈希核对未变。

- DEV-017-r2 大目录 dev 单遍成本观测完成（2026-11-23，主 Agent）：512 MiB 真实 Linux 源码、4× 预算 / seed3，9 分支 / 83 命令 / 34 逐字节校验产物的数据已独立核验。A 沿用 85.82 MB / 23.75 s；B-new 86.05 MB / 61.56 s；C 热搜重建 80.52 MB / 250.41 s；固实分段 65.82 MB / 27.42 s，固实重压 60.71 MB / 76.76 s（时间为三批搜索 + 写包调用，外部校验另列）。C 的体积减少来自清除 5.57 MB 旧尾部，实际压缩数据反而增加 0.27 MB；Seed 暖冷最终哈希及实际搜索预算均相同。本轮没有发现 Seed 独立优势，也没有覆盖真正难搜索空间（dir1 因 linux/ 前缀仅一个键）；不能推广为长期 Seed 方案的否定结论。首任务 `20261124T051435Z-cef36683` 因监控删除竞态中断，49 命令 / 20 产物已取回；续测 `20261124T054749Z-aef206e4` 在任务专用监控副本修复后 exit0，fetch SHA 核验后已 clean。全局 skill 未改，原 unknown 任务 work/tmp 保留；本轮无运行任务。结果来自跨两任务单遍 dev，非显著性 / 留出评估；下一步先补结构与固定策略对照、改进清单根路径和实际候选，再做预算梯度 / 漂移。详见 [本轮记录](research/experiments/20261123-append-large-dev-main-001/record.md) 与 [完整表](research/experiments/20261123-append-large-dev-main-001/preview.md)。

- DEV-017-r2 资源优化本轮验证完成（2026-11-23）：研究 v4 减少显式布局复制、全量解码缓存与 regroup 原文复制；不改格式、Seed 语义或输入上限。印度前后同输入 / 同归档，128 / 256 MiB 峰值 RSS 下降 14.6–14.7%。容量任务 `20261123T140842Z-51eacc6a` exit0、6 case / 48 命令逐条核验通过；512 MiB 两布局峰值 RSS 约 2.02 GiB、逻辑磁盘 1.85 GiB。此前集成任务 `20261123T134340Z-d28b6277` 触发磁盘限额 exit125，证据保留；拆出构建和历史产物后完成，未放宽资源限额。Windows Release 42/42，印度 Release / ASan+UBSan 各 43/43；旧 / 新 MSVC 的 34 个历史产物哈希一致。CLion CMake 文件无诊断，C++ 两次超时；用户人工提示核对整理后 MSVC 重建、定向 1/1 通过，最后小差异未重跑 Linux sanitizer。完整流式 I/O 仍未完成；多历史磁盘调度和真实 dev 成本测量现正接续，见上方新阶段。证据见 [资源记录](research/experiments/20261123-append-resource-main-001/record.md)。

- 2026-11-23 用户授权后续测试使用印度服务器全部资源：需要时使用 `in-long-task` 独占模式，无 CPU / 内存 / Swap / 进程数上限；同主机同时仅一个技能任务。当前固定资源前后对照不在中途变更条件。技能独占仍保留 2 GiB 磁盘预算，后续大规模须先处理磁盘工作集，不能把授权写成已执行的独占测试。

- DEV-017-r2 第一阶段已落地（2026-11-23，主 Agent）：[r2 方案](research/ideas/seed-append-main-r2.md)、代码差距与独立历史运行器已完成；MSVC / 印度 Linux 各两遍功能验收通过，每遍 34 产物 / 15 搜索，34 个跨平台产物哈希一致，含中文路径。印度任务 `20261123T130743Z-47520bcb` exit0、日志未截断，fetch 校验后已 clean，无运行任务。GNU Windows 既有工具在中文 canonical 路径处异常，两次复现，未解决；不声称全平台通过。当前目标按组可分，形式约 2690 万计划可归约到最多 987 组配置 / 203 次整份编码（仅源码成本推导，不代表实际耗时）。下一步先处理有界 I/O / 旧包复制 / 磁盘预算并测实际参考成本，不强制先扩字段，不抬高 1 GiB 上限；主性能实验尚未启动。证据及限制见 [验收记录](research/experiments/20261123-append-r2-readiness-main-001/record.md)。

- 2026-11-23 用户明确阅读优先级：判断当前研究目标时，优先查阅测试之后形成的最新 Markdown 与其中记录的用户补充，再回看初始构想；不能只检查 users_idea 两份原稿是否变化。时间顺序结合 Git 提交、正文日期与明确决定核对，不将检出时间或 Agent 本轮改写时间当成用户新想法。当前主要设计输入是 seed-append-r1 的后续追加 / 分代 / 热启动 / 部分恢复 / 分卷讨论（2026-11-15–16）；G5 记录提供此前负面结果的适用边界。新方向仍是待验证假设，不自动变成已证实收益。

- 2026-11-23 用户方向复核：Seed 的核心评估是大体积 / 难穷举的策略空间，以及接近固实压缩率下的追加、旧 Seed 复用 / 热启动与解码可复现性，不再用中小样本的小空间搜索反复判定长期价值。两份 users_idea 原稿哈希复核未变；最新定位已在 seed-append-r1 §1 / §7.5.1 有记录。本轮印度两个约 50 MB 的公开 dev 池仅作固定主机和追加流程预演，其小型计划空间不足以验证上述主张；限制已补入本轮记录，不改用户原稿，不自动重启任务。后续主实验需同时覆盖数据规模与策略空间复杂度，并先解决研究工具整批内存 / 1 GiB 上限的适用边界。

- DEV-017 印度流程预演 `20261123T123105Z-d5596074` 已于 2026-11-23 12:48:28 UTC 主动停止，不再完成剩余重复：用户最新方向需要大规模 / 难穷举主实验，本轮两个约 50 MB 的 dev 池只够预演。停止前 Release 0 警告、CTest 43/43、全部输入哈希通过；241 条完整命令记录中 0 非零退出，不能当成整轮完成。已核对 systemd 停止日志、无相关进程，586 个结果 / 日志文件已逐个 SHA256 核验取回。技能 fetch 因没有正常 result.json 拒绝打包；诊断后仅只读取回文件，未伪造完成记录。前两次失败任务均已清理；本次中止任务 work/tmp 因技能仍判 unknown 而保留，待处理该状态后再清理。详情与下一步见 [本轮记录](research/experiments/20261123-append-india-dev-main-001/record.md)。

- 2026-11-23 实验环境决定：后续正式性能实验统一放到印度 `vps-in1`，使用 `in-long-task`；固定源码、工具链、依赖、数据哈希与运行资源，环境变化后重新建立基线，详见 [追加实验计划](research/ideas/seed-append-r1.md)。本轮只用公开 linux-src / wiki-text dev，不上传本机专有二进制或读取 holdout；源码为 `479eab9`，运行器 / 配置与进度在本轮记录。本机回执在 `research/local/india-append/receipts/`。preflight 发现的两条旧任务完成状态未知，未清理或重启。

- 2026-11-12 提交整理：补充 DEV-013 已出现的工作区产物，尚未完成该研究阶段。r1 实验记录已更正 dev / test 内容重叠（614 个 test 文件）；新增 [r2 语料说明](research/datasets/b2r5-corpus-r2.md)、JSON / TSV 与生成脚本。此次实际检查：`b2_corpus_r2.py --check` 内容交集为 0，六份清单哈希与 JSON 一致，Python 语法和 JSON 解析通过。`core/codec/dictionary.*` 仅保存为未验证研究草稿，尚未纳入 CMake、编译或往返测试，不属于已完成能力。未重新运行构建、CTest、ASan 或 CLion；调试日志 `docs/debug.log` 不纳入提交。最新基线提交已为 `631cb39`（此前“未提交推送”属于历史记录）；本条对应的后续提交以 Git 记录为准。

- 最新阶段 D 第一步已完成（DEV-013，共享 zstd 字典可行性）：复核 DEV-012 中 Oracle 比 LZMA2-6 小 10,927 B（0.025 %），数字无误；r1 的 test 有 614 个文件的内容也出现在 dev，已登记为已知缺陷，原结果保留。新建 [b2r5-corpus-r2](research/datasets/b2r5-corpus-r2.md)：按项目分组划分，内容哈希不相交并有自动检查；修订 2 增加了生产路径过滤。新增研究用字典适配器 `core/codec/dictionary.*`，属 B 级、独立目标 `seedarc_codec_dictionary`，生产库与归档格式没有改动；新增研究工具 `seedarc_dict_study` 与研究容器（字典和分组表都计入字节）。dev 选参得到 D=64 KiB、训练用全部输入；test **只评估一次**：Zstd-9 加字典 2,997,893 B，比 Fixed LZMA2-6（3,563,980 B）小 15.9 %，耗时约为它的 0.57 倍，按生产索引大小折算后仍小 12.1 %，满足 H2(a)；H1（耗时不超过无字典的 1.5 倍）不成立，训练使耗时变成 1.45–3.3 倍。G5 的设计已补充（分组与字典分配），没有实现。见 [test 记录](research/experiments/20261113-dict-test-main-001/record.md)、[设计](research/ideas/shared-dictionary-r1.md)。

- 最新 B2-r5 P1 独立评估已完成（DEV-012）：adaptive-file-r1 已冻结（[配置](research/configs/adaptive-file-r1.frozen.json)，默认参数有回归测试）；新建本机独立语料 [b2r5-corpus-r1](research/datasets/b2r5-corpus-r1.md)（10 类，dev / test 各约 89 MB，按路径哈希预先划分，没有下载外部数据）。在 test 上 350/350 往返通过：Adaptive-r1 各档逐文件都不比 Zstd-3 大，但无界档（−7.45 %，14.5 s）被 Fixed LZMA2-6（−7.95 %，13.6 s）在大小和速度上同时压过；256 KiB / 1 MiB 档几乎全部耗尽预算（−0.09 % / −0.66 %）；Oracle 只比 LZMA2-6 再小 0.025 %；B-r1 seed0（有 Seed、无搜索）+26.1 %。消融 G5（有 Seed + 预算搜索）缺项，本轮不对 Seed 的独立价值下结论。见 [run 记录](research/experiments/20261112-b2-independent-main-001/record.md)、[消融设计](research/ideas/seed-ablation-r1.md)。另：其余测试夹具清理的 `remove_all` 已统一换成有界的 `tests/test_fixture.hpp`（原 seed_test_fixture.hpp 提升为通用）。

- 最新 B2-r5 P0 已完成（DEV-010）：P0-A 复现 r4 的 8 个原方案与 Oracle 共 45 组归档 SHA256 一致；P0-B 新增研究层 Adaptive-file 选择器 `adaptive-file-r1`（默认 Zstd-3、首中尾抽样、显式试编码预算、确定性回退，只输出既有 BlockPlan，归档 / 编解码 / 索引不变，metadata_bytes=0）；P0-C 统一预算对照：五组合计 Zstd-3 1,192,886 B / 60 ms，Adaptive ≥256 KiB 1,191,683 B（−1,203 B）/ 72–132 ms，Oracle 1,191,681 B / 198 ms，LZMA2-6 −320 B / 191 ms。收益全部来自 source 的一个文件；各档都不比 Zstd-3 大。195/195 往返通过，Release 36/36。仅开发样本，未调参，下一步 P1 独立语料。见 [run 记录](research/experiments/20261112-b2-adaptive-main-001/record.md)与[预登记规则](research/ideas/seed-adaptive-file-r5.md)。

- 最新 B2-r4 P0 逐块诊断与简单基线已完成（DEV-009）：text / mixed 上 B0（b-global）比固定 Zstd-3 多出的 65,594 / 66,903 B，99.78% 来自 B-r1 与内容无关地把块计划为 Store（不尝试压缩），其余为 LZMA2-6 每块多 72 B；等级、头部、索引贡献为 0，块边界一致。B1-fixed-zstd3 与 B2-file-codec 在两组均回收全部损失；source 上 B2-file-codec 8,298 B（单样本 3 配置 oracle，仅比 lzma6 小 6 B）。150/150 往返通过，8 个原方案 40 组归档与 B2-r3 逐字节同哈希；Release 全量 35/35。见 [run 记录](research/experiments/20261112-b2-diagnose-main-001/record.md)与[假设](research/ideas/seed-codec-allocation-r4.md)。未改算法、未扩大搜索、未冻结格式；Seed / 覆盖元数据仍未序列化（缺项）。

- 最新B2-r3具体计划压缩接入已验证：生产core消费具体计划，研究层解释B与覆盖；归档格式不变。Release/ASan全量各35/35、Clang定向5/5，120/120磁盘往返与双向旧包兼容通过。集中CLion9文件无ERROR，保留2条公开stop_token值传递建议。见 [验证](docs/b2-compression-validation.md)与[基线](research/experiments/20261112-b2-compression-main-001/preview.md)。仅源码样本文件覆盖减667字节，其余4类不变；未冻结Seed或宣称普遍收益。

- 最新 B2-r2 计划层契约已验证：精确路径匹配、目标删除 / 重命名后旧覆盖失效、叠加等级3→4→6→4、空文件 / 无目标 Codec 无变化、10000块单文件测试；Release34/34、ASan定向4/4、Clang定向3/3，7文件IDE无WARN/ERROR。见 [记录](docs/file-contract-validation.md)与[对照](research/experiments/20261112-file-contract-main-001/preview.md)。Seed 编码仍未冻结。

- 最新研究原型 overlay-r1 已验证：固定3文件12块，全局Zstd修改影响5块、文件1覆盖影响块5/6、清除恢复当前默认；保留A/B-r1与归档格式。Release全量33/33，定向ASan/Clang及IDE运行通过；待用户评估文件粒度。见 [本轮记录](docs/file-scope-validation.md)。

- M0 工程骨架已完成：C++23 核心库、CLI、CMake presets 与 CTest。
- M2 **P1 / P2 修复后独立复验通过，阶段完成**（代码 `4c547b2`）：主线程重建并执行 MSVC Release 25/25、ASan Release 25/25、CLion Debug 定向验收 exitCode=0；四个修复相关文件 IDE 诊断完整返回无 ERROR。原实现者七套配置证据保留。发布树保留已确认的私有 DACL，受信同 SID / SYSTEM / 管理员在最终复核后修改不在保证内；格式仍实验性、未冻结。见 [验收记录](docs/m2-acceptance.md)“第二轮独立复验”。
- M3 **独立验收通过，阶段完成**（DEV-004 / ACC-003，2026-11-12）：按块 Zstandard / LZMA2 编码与 Store 回退，依赖由 vcpkg manifest 钉住版本与 baseline；本轮独立 Release / ASan 各 30/30、CLion 13/14 文件完整返回无 ERROR（另 1 文件由用户人工补查仅拼写提示）；随后修复默认 Debug profile，IDE CLI 与 codec 测试均成功；原实现者七套配置（含 ASan）30/30，Fuzz 短跑无崩溃；CLion 诊断（clang-ucrt64-debug，errorsOnly=false）覆盖 13 个改动文件，无 ERROR，修复 2 条有效 WARN 后三套配置复测 30/30。见 [M3 记录](docs/m3-validation.md)。
- M1 已完成并由用户验收：实验头部 / 块范围 / 路径校验和安全 I/O 原语，含卷身份、累计深度 / 路径预算、共享模式调整与故障注入测试；头部 / 路径 libFuzzer 短跑无崩溃。六套配置与 MSVC ASan 均 18/18、无警告；CLion 诊断已完成（修复 1 个 ERROR）。未接 CLI，见 [接续记录](docs/m1-validation.md)与[候选 ADR](docs/decisions/0001-experimental-container-and-output.md)。
- 已有项目规范、开发路线、GPL-3.0-or-later 声明及正文，Git 远端 origin 为 https://github.com/vusiif/SeedArc（main 已推送首次提交 `fbd3fb8`）。
- 已完成 M4-A 第一轮独立研究原型：A/B-r1 输出计划与字段差异，尚未接入归档、尚未由用户评估语义。小型 M3 合成基线 27/27 内容哈希往返通过；Release / ASan 各 32/32，Clang 定向 2/2，6 文件 CLion 完整诊断无 WARN / ERROR。见 [M4-A 记录](docs/m4a-validation.md)；没有 Seed 搜索收益或独创性结论。
- third_party 已保存有来源许可与适配记录的 SplitMix64 单步片段，仅用于种子研究；轻量 Qt GUI 改为按用户人工交互测试需要启动；Actions 按用户最新要求延后。

## 里程碑

| ID | 目标 | 状态 | 完成门槛 / 证据 |
| --- | --- | --- | --- |
| M0 | C++23 / CMake / CLI / CTest 骨架 | 完成 | 三套工具链 Debug / Release 各 13/13，另有 MSVC ASan 13/13；见验证记录 |
| M1 | 实验格式与安全 I/O | 完成（用户 2026-11-11 验收） | 六套配置 + ASan 18/18，故障注入与 Fuzz 短跑通过，CLion 诊断无剩余 ERROR；已知限制：真实 SUBST 未测、Fuzz 仅短跑；见 M1 记录 |
| M2 | Store 归档往返 | 完成（2026-11-11 独立复验通过）；**2026-12-02 已删除（P0.5）** | 代码 4c547b2；独立 Release / ASan 各 25/25，IDE Debug 定向回归通过；保留已确认 DACL 与信任边界，见 [验收记录](docs/m2-acceptance.md) |
| M3 | Zstd / LZMA2 | 完成（2026-11-12 独立验收）；**2026-12-02 容器代码已删除（P0.5），codec 边界保留** | 本轮 Release / ASan 各 30/30、IDE 13/14 完整诊断无 ERROR，限制见 M3 记录；原实现者 七套配置 + ASan 30/30，archive Fuzz 180 s 无崩溃；CLion 诊断无 ERROR、2 条 WARN 已修；见 [M3 记录](docs/m3-validation.md)、[ADR-0003](docs/decisions/0003-m3-zstd-lzma2-codecs.md) |
| M4 | 种子设计探索、确定性与 MVP | 实质完成，用户未做正式的 M4 验收（2026-12-13 核对）：映射与归档已接入，见验收依据栏；"用户完成种子语义评估"这一条没有单独记录 | 种子映射：稠密映射 [ADR-0015](docs/decisions/0015-dense-seed-mapping.md)，修订 4 随格式 v1 冻结（[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)），修订 5 加 x86 过滤（[ADR-0019](docs/decisions/0019-mapping-revision-5-x86-bcj.md)）；五档与约束见 [ADR-0013](docs/decisions/0013-preference-tiers.md)。确定性：金样本跨 MSVC / GCC 逐字节重现，坏包样本齐全。动态检查：us2 上 ASan、UBSan、TSan 0 报告，hk1 多轮长时间 fuzz。独立评估：留出集 holdout-r2、holdout-r3 各评估一次 |
| UI-1 | 轻量 Qt GUI（GUI-001） | 已合并到 `main`（2026-12-13，`ee0469a`，用户"Merge with fix"）；人工使用检查和 Linux 构建尚未做 | 由外部 Agent 实现，协调者审查（见上方"GUI-001 合并"条目）：0 警告，`gui.controller`、`gui.models` 通过，往返、冲突、坏包、取消都有测试；范围超出基础五项（包内浏览、主题、Seed 界面等），用户合并即接受 |
| M5 | 公平基准与预算搜索 | 待开始：档位加约束已能给出确定的配方，但按预算搜索 Seed 还没做；与 7-Zip 的差距对比和各档测量已经做过，可作基线参考 | 可复现实验、取消与最优结果保留 |
| UI-2 | M5 后的搜索界面 | 待开始 | 预算、真实搜索曲线与结果对比 |
| M6 | 结构化研究与产品化 | 部分研究已做（固实压缩、去重、字典、过滤器、帧排序，以研究记录为准）；发布门槛（威胁模型、依赖与许可审查、安装包与部署测试）都还没做 | 按实验收益及发布门槛逐项推进 |

## 任务表

状态：待开始 / 进行中 / 待验收 / 完成 / 阻塞。领取时填写真实负责人和写入范围；完成后保留精简证据。

| 任务 ID | 任务 | 负责人 | 写入范围 | 状态 | 验收 / 证据 |
| --- | --- | --- | --- | --- | --- |
| GUI-001 | GUI 首版（UI-1）基础五项 + 获批保留的三项扩展（包内目录导航、5×2 主题定制、自定义 Seed/配方界面） | 外部 Agent（Gemini 4 Neon）；协调者：主 Agent（Claude） | `gui/`、顶层 `CMakeLists.txt` 的 `SEEDARC_BUILD_GUI` 开关、追加的 `msvc-vs2026-gui-{debug,release}` 预设；不改 `core/` 等 | 已合并到 `main`（2026-12-13，`ee0469a`，用户"Merge with fix"；审查见上方"GUI-001 合并"条目） | 全量复验通过：`clang-format` 34/34 通过；`#include` 边界洁净（`gui/` 仅含 `solid_archive.hpp`/`error.hpp`，`core/` 零 Qt）；MSVC VS 2026 + Qt 6.12.0 Release/Debug 全 GUI 目标 0 警告；CTest `gui.controller` + `gui.models` 2/2 通过（Release 7.41 s / Debug 24.43 s）；`check_contrast.py` 跨 10 套主题 **430/430 文本对 ≥ 4.5:1、70/70 UI 图形对 ≥ 3.0:1（0 失败）**；10 组 `wgccli` 实机截屏复测（含默认窗宽、`980×640` 窄窗、Cobalt/Amber/Ink 深浅主题及展开/收起 0 px 漂移验证）通过；`dist/seedarc_gui.exe` 独立启动烟测通过（`ExitCode=0`）。前期基线已验 `SEEDARC_BUILD_GUI=OFF` 22/22 通过。未跑：Linux GUI 构建、CLion 诊断。执行者的交接文件 `.agents/HANDOFF.md` 和打包产物 `dist/` 只在执行者本机，不在仓库里。 |
| GUI-002 | GUI 第二批（UI-1b）：SeedArc 特有的包操作。阶段 A：追加、整理、代的历史视图；阶段 B：拼包、拆包（等核心前置） | 外部 Agent（Gemini 4 Neon Swarm）；协调者：主 Agent（Claude） | `gui/`；分支 `gui-ui1b`；STATUS 只改本行和自己的交接条目；不改 `core/` | **已合并到 `main`**（2026-12-15，协调者终审，见"GUI-002 终审与合并"条目；用户上手试用未做）。阶段 A + B 及全量审查整改（2026-12-14，2 Critical + 14 Required + 死代码清理全量闭环；分支 `gui-ui1b` 已提交推送，已合并 `origin/main` `218a6eb` 接入 `CORE-SPLICE`；详见顶部条目）。只做 Windows（用户 2026-12-13："linux暂时只做cli"） | 2026-12-14 整改后实测：`clang-format` 44/44 通过、`#include`/种子/本机路径边界全洁净；Release/Debug 四目标均 0 警告；Release `gui.*` 2/2（11.52 s，`GuiControllerTests` 23/23、`GuiModelsTests` 8/8）；Debug `gui.*` 2/2（36.19 s）；`SEEDARC_BUILD_GUI=OFF` 注册 0 项；WCAG 2.1 AA 跨 10 套主题 **560/560 文本对 ≥ 4.5:1、290/290 UI 图形对 ≥ 3.0:1（0 失败）**；未做：人工手测、CLion 诊断、Linux 构建 |
| CORE-SPLICE | 拼包与拆包的核心接口、CLI（`splice` / `split`）、ADR-0020；GUI-002 阶段 B 的前置 | 主 Agent（Claude，2026-12-13 新会话）；协调者：主 Agent（Claude） | `core/`、`cli/`、`tests/`、`fuzz/`、`docs/decisions/`、本行与 GUI-002 行的"可接入"标注 | 实现完成，已提交 `513359d`（2026-12-13）。用户确认交接 §2 五项，全选推荐项（"一律拒绝"、"任意几代"、"(a)，全选时全保留"、"都允许"），写成 [ADR-0020](docs/decisions/0020-splice-and-split.md)。本机 MSVC Release：0 警告，全量 CTest 48/48 通过；MSVC libFuzzer 短跑 300 s（17 889 个输入）无崩溃；拆回的包与输入逐字节相同。WSL GCC 15.2 Release：0 警告，全量 CTest 36/36，金样本跨编译器逐字节复现。us2：GCC 14 全量 49/49、ASan+UBSan 36/36、TSan 8/8，Sanitizer 报告 0（任务 `20261213T150133Z-ad4f5838`）。已推送 `218a6eb`。**服务器长跑批次在跑**（2026-12-14，[splice-servers](research/experiments/20261214-splice-servers-main-001/record.md)）：hk1 solid fuzz 10 h（`20261213T165844Z-3c4d6c09`）、us2 Clang 20 Release 全量 + solid / path fuzz 各 8 h（`20261213T165925Z-55fe9788`）、印度大包拼拆与 1024 代上限（`20261213T170212Z-21f7f15d`）。**结果**：us2 全部通过（Clang 20 全量 49/49，金样本在 Clang 上也逐字节复现；fuzz 0 产物）；印度 72 项过 71 项，失败的是 1024 个输入拼接（计划阶段所有输入文件一直开着，撞上 Linux 1024 个描述符；Windows 的 C 运行库流上限 512 也会撞）。**已修复，提交 `fab3b07`**：读完索引即关闭，写出时逐个重新打开并核对大小和索引（不同则 `io_error`），新增 1024 个输入和"预检后换掉输入"两项测试；MSVC 与 WSL GCC 0 警告、相关测试通过，植入缺陷核对有效；修正未上服务器重跑。hk1 solid fuzz 10 h 在跑。待查：内存预算 256 MiB 时拼包峰值 RSS 仍到 269–549 MB。本机长测试曾暂停（"本地暂时不跑长测试了，但可以构建"），2026-12-14 用户解除："本机可以跑几个小时内的测试"。`docs/users_idea/` 两份原稿 SHA256 未变（`368ad5b9…`、`550dd2ba…`） | 交接文档 §4–§5；ADR-0020 |
| REVIEW-1214 | 外部非 UI 代码审查（基线 `c49fc69`；5 Critical、30 Required）的逐条核实与整改。用户 2026-12-14："先写个计划，然后按顺序来吧" | 主 Agent（Claude） | `core/`、`tests/`、本行、[整改计划](docs/review-2026-12-14-plan.md) | **第一批已提交 `eb9bf57`**：C1（清单检查先限深度再查隐含父目录，不再物化）、C2 + R13（文件只在起始帧登记）、C3（并行解压报真实错误）、R11（拼包预检第 0 代无文件的输入）、R14（先查 `max_output_bytes` 再调 `on_plan`）。**第二批已实现，未提交**：C4（工作线程的异常转为错误）、C5（检查分批随文件数缩小）、R1（zstd 帧头：窗口不超过 2^27，拒绝非当前格式）、R10、R12（总大小与 trailer 预检）、R15（LZMA2 解码预算计入字典）、R16（多输入同名拒绝）、R17、R18；R19 的编码部分核实后不是缺陷，只在去重比较里加了停止检查。格式、公共接口不变（R18 在头文件注明范围）。第二批已提交 `4b67c1e`。**第三批已提交 `0c6b78c`**（前三批均已推送）：文件系统 R3–R9（R7 只修 (b)）、CLI R20–R24、README 补 `splice` / `split`；R26–R30 补测试，solid_fuzz 加单线程与双线程的差分检查。R25 的加固选项延后（会改计时基线，需先量测），R29 的新 fuzzer、R30 的批量断言整理也延后。验证：MSVC 35/35、WSL GCC 36/36、ASan+UBSan 36/36，0 警告；TSan 与 libFuzzer 实跑未做。**第四批已提交并推送**（`bcee80f` 统一 clang-format，`efdf2fb` 拆分文件）：拆分拆分 `extract.cpp`（拆出 `staging.hpp`）、`solid_archive.cpp`（拆出 `input_source`、`inspect.cpp`）和 `cli/main.cpp`（拆出 `args`、`output`、`console`），并合并重复的 `utf8`。**遗留项（2026-12-14 起，[记录](research/experiments/20261214-review-followup-main-001/record.md)）**：TSan 全量 36/36，没有报告（新 preset `clang-linux-tsan`，未提交）；R29（x86、recipe 两个新 fuzzer 和多块 frame 种子）、R30（拒绝时断言具体 ErrorCode）已合并（`2b1ce2a`、`338cb97`）；合并后 MSVC 37/37、WSL GCC 38/38、TSan 38/38、ASan+UBSan 38/38，均 0 警告（`fuzz.replay.solid` 在 ASan 下超过 30 s 的 CTest 时限，单独重跑 22.7 s 通过，时限改为 120 s）；WSL fuzz x86、recipe、frame 各 2.5 h 无发现；印度复查 1024 代拼包在描述符上限 64 下通过（`20261214T134759Z-b46f0f39`）；印度整改前后五档正式计时（`20261214T170038Z-b204158d`）新旧逐字节相同，打包 ±2% 内，解压和 verify 持平或略快；us2 Clang 20 全量 49/49，solid、frame 各 fuzz 8 h 无发现；本机 `/guard:cf` 打包慢约 1–2%，写进 README，未默认开启；hk1 x86、recipe fuzz（`20261214T170053Z-3a778c54`）运行中；印度 `20261214T130105Z-d2018048` 通过：R15 证实已修好（medium 加 256 MiB 预算时，拼包 387→85 MB、解压 269→121 MB，旧代码不守预算），R25 显式加固选项编出的程序与原来逐字节相同（Ubuntu GCC 14 默认都已开启），in1 基线不变；用户决定不在 CMake 里显式写这些选项 | 每项都有新测试，且做过植入缺陷核对。MSVC Release：0 警告，全量 CTest 35/35。WSL GCC 15.2 Release（临时快照 `refs/seedarc-tmp/review1`）：0 警告，27/27；同一快照的 Clang ASan+UBSan 27/27，Sanitizer 报告 0（765 s）。快照引用已删。详见计划的"结论"一节 |
| DEV-071 | 离线参数搜索 / 学习式选种（[想法稿](research/ideas/offline-param-search-r0.md)，[开发计划 M6](docs/development-plan.md)）。第一轮 ops-headroom 在印度运行中（`20261215T044331Z-0978ab38`） | 接手的搜索 Agent（用户 2026-12-15 分出）；协调者：主 Agent（Claude） | `research/ideas/offline-param-search-*`、本线的 `research/experiments/` 目录、`research/configs/`、`research/scripts/` 新增脚本、`research/local/ops-headroom*/`、本行；分支 `param-search`（推送 / 合并须用户同意，协调者审核）；印度当前任务归它；us2 / hk1 开任务前在此登记 | 进行中：第一轮运行中，待取回（下载先征得用户同意）并按 record §3 判定余量 | 见 [交接](HANDOFF-param-search.md)；第一轮 [记录](research/experiments/20261215-ops-headroom-main-001/record.md) |
| DEV-072 | KindProbe seedarc-r2 规则包导入与只读匹配器（用户 2026-12-16：只做匹配器与 1386 条向量，不改打包） | 主Agent（Claude） | `third_party/kindprobe/`、`core/kind/`、`core/include/seedarc/kind_probe.hpp`、`core/CMakeLists.txt`、`tests/kind_probe_tests.cpp`、`tests/CMakeLists.txt`、`.gitattributes` | **完成**，已提交并推送 `0016c81` | MSVC / GCC 15.2 / Clang ASan+UBSan 均 1386/1386、0 警告；未接入打包；未跑全量 CTest、fuzz、CLion 诊断。接入见 DEV-073 |
| DEV-073 | 已压缩文件不再重压：按格式测量"压"对"存"（[想法稿 kindprobe-store-r0](research/ideas/kindprobe-store-r0.md) §5），之后起草接入 ADR（C 级） | 待领取（主 Agent 2026-12-16 交接） | `research/tools/kind_scan*`（新）、`research/experiments/<日期>-kindprobe-store-*/`、`research/local/kindprobe-store/`、本行 | 未开始 | 用户已定：smallest 全试压；其余四档只跳过 compressed 且非 limited；unknown / mixed / limited 照压。只用本机数据，不上传 |
| DES-001 | 展开放大（别名让小归档要求大量校验和写出）的设计稿；参照 7-Zip 的实测与源码 | 主Agent（Claude） | `research/ideas/expansion-limits.md` | 已实现，未提交（用户"开始实现"，2026-12-11）：D1 相同内容只校验一次，D2 `describe` 的 `expanded_bytes`，D3 `extract --max-output` 加警告（写出至少 1 GiB 且超过归档大小 1 000 倍；holdout-r2 的真实数据最高只有 10.4 倍）。`list` 不加合计行，理由见设计稿第 7 节；磁盘空间检查没做。实测 7 006 B 的包声明 1.15 GB：先警告，再按 `--max-output` 拒绝，什么都不创建；verify 0.00 s。MSVC 25/25，WSL GCC 46/46，ASan 26/26，0 警告 | 7z 26.00 实测：名字一致的重叠 zip（10 486 B）`t` / `x` 退出码 0，解出 200 个文件共 209 715 200 B，没有警告；源码里没有找到重叠检查，也没有输出总量上限。方案只改读取端：D1 相同内容只校验一次，D2 describe / list 显示展开总量，D3 extract `--max-output`（默认开不开、查不查磁盘空间，待用户定）。见[设计稿](research/ideas/expansion-limits.md) |
| DES-002 | 解压的落盘代价：逐个文件 fsync 让 1.5 万个文件的解压慢约 11 倍 | 主Agent（Claude） | `research/ideas/extract-durability.md`；`core/filesystem/safe_output_posix*`；ADR-0004 §11；测量见 perceived-speed、windows-flush 两份记录 | **方案 A 已实现，未提交**（用户"方案a"，2026-12-11）：Linux 暂存树里的文件不再逐个 fsync，`commit_staged()` 改名前统一 `syncfs` 一次，失败不发布；内核低于 5.8 照旧逐个刷盘；故障注入新增 `fail_tree_sync` 及两项测试。验证：WSL GCC rel 0 警告、46/46，Clang ASan 3/3，TSan 2/2；MSVC Release 0 警告、45/45；WSL 上 cargo 树真实解压 38.2 s → 3.22 s（中位数，5 次），只调用 fsync 1 次、syncfs 1 次，结果逐字节一致。未在印度复测。Windows 不变：本机实测刷盘只占约三成，8 线程并行写出比 7-Zip 快近一倍，记为候选 D（并行写出），用户同意先测再写设计稿。C（`--no-sync`）暂不做 |
| DES-003 | 解压的并行写出（DES-002 的候选 D）：一套并发机制，按平台给默认线程数 | 主Agent（Claude） | `research/ideas/parallel-extract.md`；测量见 `research/experiments/20261211-windows-flush-main-001/` | **已完成**（2026-12-13 核对时更正：ADR-0018 已接受并已实施，P1–P5 都已提交；默认线程数按用户 2026-12-12 的决定"默认用 auto"，即处理器线程数与 8 取小，CLI 和 GUI 相同）。以下是当时的过程记录：草案，待用户决定（2026-12-11）。Windows 本机模拟：8 线程逐个刷盘 5.5 s，单线程 14.7 s，7-Zip 10.8 s；WSL 上有了方案 A 之后，多线程反而慢约 40%，所以 Linux 默认 1 线程。实施前必须审安全输出在并发下是否安全。追加多线程解码（§8）：各档 verify 实测（`research/experiments/20261211-verify-tiers-main-001/`），smaller/smallest 只有 1 帧，无法并行解码；解码在大文件 medium 档占解压 75%，许多小文件时 9–26%。用户 2026-12-11 要求"开始计划多线程"：§9 写了实施计划（P1 `visit_files` 内部并行解码，按帧顺序交出 → P2 并行写出 → P3 发布前核对并行 → P4 CLI → P5 默认值、ADR、印度复测）；前置审查没有发现阻碍并发的地方，要改的只有故障注入的线程传递，以及读取、跨帧 CRC 的顺序。用户 2026-12-11 "开始 P1"：P1 已实现，未提交——`visit_files` 加 `DecodeOptions{jobs, memory_budget}`，一个线程按序读帧，至多 jobs 个线程解码并算整文件 CRC，调用线程严格按帧序交出（跨帧 CRC、`each`、`on_stored` 不变），默认 1 线程，尚无调用方传入多线程（P2/P4 再接）。验证：WSL GCC Release 0 警告、CTest 46/46，ASan `solid.*` 2/2，Clang TSan `solid.archive` 0 报告；MSVC Release 45/45，MSVC ASan `solid.archive` 1/1。纯解码实测（`research/experiments/20261211-parallel-decode-main-001/`，WSL，3 轮中位数）：rustup medium 1.77→0.31 s（8 线程 5.8×），cargo medium 0.75→0.19 s（3.9×），fastest 2.7–3.8×；单帧档不变。P1 已提交（`676d469`）。用户 2026-12-11 "提交，然后继续"：P2 已实现，未提交——`ExtractOptions` 加 decode_jobs / write_jobs / memory_budget（默认 1/1），写出线程按文件编号取模分道，每道有自己的目录链和会话，帧缓冲共享所有、最多两帧在途，出错按交出顺序取最早的那个；测出并修了 Windows 共享冲突（建目录的句柄带 DELETE 权限一直开着，别的线程打不开同一目录），测试树改为嵌套目录。验证：WSL Release 46/46、ASan 2/2、TSan 0 报告；MSVC Release 45/45、ASan 1/1；CLion 未连上，未查。实测（`research/experiments/20261211-parallel-extract-main-001/`）：Windows cargo 解压 20.4→6.8–7.6 s；WSL rustup medium 2.35→0.68 s、cargo medium 3.19→1.95 s。P2 已提交（`1c0d0c3`）。用户 2026-12-11 "Commit, then P3"：P3 已实现，未提交——发布前核对先由主线程按先序查目录，再由 write_jobs 个线程分段（每段 64 个）重读文件，报最早的错误；去掉了解压时重复的一遍核对（`stage()` 末尾与 `publish()` 各查一遍，现只留发布前那遍，consolidate 自己调用 `check()`）；新测试故障 `corrupt_verify`。验证：WSL Release 46/46、ASan 2/2、TSan 0 报告；MSVC 0 警告、45/45、ASan 1/1；CLion 未查。实测（`research/experiments/20261211-parallel-check-main-001/`）：Windows cargo 多线程 4.3–5.1 s（P2 6.8–7.6 s，原 20.4 s）；WSL 再快 15–25%。P3 已提交（`30f6606`）。用户 2026-12-12 "Commit, then P4"：P4 已实现，未提交——`extract`、`verify` 接受 `--jobs N|auto` 和 `--memory-budget`（默认 1 线程；auto = 处理器线程数，至多 8；0 或大于 16 报用法错）；新增 `VerifyOptions` 与 `verify_archive` 重载；有多线程又没给预算时，默认用本进程可用内存的一半（`solid::decode_options`）；帮助文本和 `check_cli` 用例已更新。验证：WSL Release 46/46、ASan（solid、cli）19/19、TSan 1/1，均 0 警告；MSVC 0 警告、45/45；CLion 未查。端到端：Windows 上 `seedarc extract --jobs 8` 解压 cargo 用 5.1–5.3 s，默认 22.9 s（用 Python 计时；Git Bash 的 `date` 计时会多出约 4 s，是 Git Bash 自身的开销）。P4 已提交（`6d09d01`）。**下一步 P5**（未开始，交接见 HANDOFF §7）：按测量定各平台默认线程数（不给 `--jobs` 时现为 1）、写 ADR 记录并发策略与默认值、在印度用真实程序复测（上传前问用户）、阶段结束做 CLion 诊断（本阶段 DES-002/003 都还没查） |
| FIX-002 | REV-002 P0 第 2–4 项（用户"你先继续修吧"，2026-12-11） | 主Agent（Claude） | `core/codec/dictionary.cpp`、`tests/codec_dictionary_tests.cpp`、`CMakePresets.json`、`fuzz/solid_fuzz.cpp` | 完成（已提交 8b1cec3） | **核实结果**：(2) `train_dictionary` 求和不防回绕属实（只在研究库 `seedarc_codec_dictionary`，不进 `libseedarc`），改成逐项检查的累加，补"回绕后正好等于样本总长"的用例。(3) fuzz 两个 build preset 仍指向已删的 `header` / `archive` 目标属实，改成 `seedarc_fuzz_path`、`seedarc_fuzz_solid`；WSL 新建目录用 `clang-linux-fuzz` preset 配置和构建通过，0 警告。preset 里 `CMAKE_C_COMPILER` 仍是 `cc`，LZMA SDK 的 C 代码没有插桩，这是 Required 第 8 项，没改。(4a) "`decode_trailer` 先按未校验的长度分配最多 256 MiB，极小输入就会 OOM"：分配先于帧头校验属实，但 256 MiB 低于 fuzz 的 `-malloc_limit_mb=600` / `-rss_limit_mb=800`，hk1 合计十几小时 fuzz 峰值 RSS 约 380 MB、0 产物，**"会 OOM"不成立**，没改；读取端 256 MiB 是冻结的最低接受范围。(4b) 别名放大属实：很多条目可以指向同一个大帧，每条都算 CRC32C，小输入能要求远多于帧内容的哈希量；在 fuzz 程序里按已有的 `raw_total` 做法给所有条目的字节总和设上限（4 × 64 MiB）。**产品层面的同类问题（小归档让 verify / extract 做大量重复工作或写出大量数据）没有处理，需要设计决定**。验证：MSVC Release 0 警告，`codec.*`、`fuzz.replay.*` 4/4；WSL GCC Release 与 Clang ASan+UBSan 0 警告，同 4 项通过；fuzz preset 构建后 solid、path 各 60 s 短跑，0 产物 |
| FIX-001 | REV-002 P0 第 1 项：路径清单检查写死了 M3 的 10 万条 / 16 MiB 上限，v1 承诺的规模（读 400 万文件和 400 万空目录，写默认 200 万）实际超过约 10 万条就被拒绝，打包和读取两端都是。用户"先修 P0"（2026-12-11） | 主Agent（Claude） | `core/filesystem/archive_path.cpp`、`input_tree.{hpp,cpp}`、`input_tree_posix.cpp`、`tests/path_tests.cpp`、`tests/solid_{tests,format_tests}.cpp`、`tests/solid_test_support.hpp`、`tests/CMakeLists.txt` | 完成（已提交 2e8c316、06d4d8f） | 修法：`validate_manifest_paths` 只用调用方的上限；`InputTree::enumerate` 把遍历器自己的条目和元数据上限（同样按 32 + 路径字节计）转成 `PathLimits` 传进去；读取端 `check_manifest` 原本就传了上限，去掉写死值后生效。不改格式和写出的字节（只是原先被拒绝的规模现在可以打包和读取）。新测试：`path.boundaries` 150 001 条约 20 MiB；`solid.archive` 里把真实归档的索引改成 15 万个空目录后能打开；新 CTest `solid.many_files` 用真实目录 101 000 个空文件打包、describe、verify（Windows 72–86 s，Linux 8 s）。**先在旧代码上跑过，三项都按预期失败**（`manifest entry limit`），恢复修复后通过。MSVC Release 0 警告、全量 CTest 45/45；WSL GCC Release、Clang ASan+UBSan 0 警告，GCC 全量 46/46，ASan 下 path / filesystem / solid / fuzz.replay 6/6。MSVC ASan（Debug）：`path.boundaries`、`filesystem.safe_output`、`solid.archive`、`solid.many_files` 4/4（many_files 175 s）。`path.boundaries` 在 MSVC Debug ASan 下要 12.7 s，超过该 suite 原来的 10 s 硬超时，单独放宽到 120 s（Release 0.8 s）。未做：CLion 诊断（连接不可用）；400 万量级的实际打包没有测（只证明越过了 10 万） |
| REV-002 | 全项目综合审查（`agent-skills` 五轴/安全/简化/性能/文档/测试，含 `REF-003`） | 主Agent（Gemini 4 Hydrogen）+ 5 路并行子 Agent | `docs/review_results/SeedArc_全项目审查报告_2026-12-11.md`、`STATUS.md`、`HANDOFF.md` | 完成（审查结论 `REQUEST CHANGES`；P0–P2 已在 FIX-001/002 与 REV-002 第一至七轮修完，2026-12-12 us2 / 印度服务器复核通过） | 5 路并行静态审计覆盖 `core/`、`cli/`、`tests/`、`fuzz/`、`CMakePresets.json`、`third_party/` 与全部文档/ADR，并由主会话源码交叉核对；本机 `build/msvc-sdk` Release 编译通过、产品级 CTest 31/31 通过（7.55 s，跳过 `research.*`）；`build/msvc-asan` 编译通过但终端缺 ASan DLL PATH 测试报 `0xc0000135`（按用户说明未重测）；未跑长测试、Linux 构建与 CLion 诊断。`docs/users_idea/` 两份原稿哈希不变（`368ad5b9…`、`550dd2ba…`）。见 [全项目审查报告](docs/review_results/SeedArc_全项目审查报告_2026-12-11.md) |
| FRZ-001 | v1 冻结的准备工作（ADR-0017 实施第 1–4 步），在分支 `v1-freeze-prep` 上，holdout-r2 判定前不合并 | 主Agent（Claude） | `core/solid/container.{hpp,cpp}`、`core/solid/solid_archive.cpp`、`core/include/seedarc/solid_archive.hpp`、`cli/main.cpp`、`tests/`（含新 `tests/golden/`）、`fuzz/`（CMakeLists 与语料）、`.gitattributes`、archive-format / reproducibility / ADR-0006 / ADR-0017 | 完成（2026-12-10 开始；同日 holdout-r2 通过后用户"合并冻结"，已合并进 `main`） | 已做：标志位 0 与实验包拒绝、fuzz 语料重打包（GEN 与帧逐字节不变）、10 个金样本与 `golden.v1.decode` / `reproduce`、注释与文档。本机 MSVC Release（`build/msvc-sdk`）0 警告，全量 CTest 42/42（422 s，`--parallel 8`，含 `research.core_identity`、`golden.v1.decode`、`golden.v1.reproduce`）。已提交到分支（`4888a0a`，未推送）。WSL（`~/SeedArc-tune` detached 在 `4888a0a`）：GCC 15.2 Release 0 警告，短 CTest 39/39，**`golden.v1.reproduce` 在 GCC 上写出与 MSVC 相同的字节**；Clang ASan+UBSan 0 警告，golden / fuzz.replay / solid.archive / cli 共 22 项通过。**服务器验收已通过**（12-10）：us2 全量 GCC 14 / ASan+UBSan / TSan 全过，0 警告，0 个 sanitizer 报告；在没有 AVX2 的 CPU 上金样本逐字节相同；`core_identity` 第 1 次因为源码包漏了文件没跑成，补包重跑 `20261210T021502Z-6457c0cc` 后通过。hk1 fuzz `20261209T165622Z-2f988164`，2 h 10 min，产物为 0。见 [v1-freeze-check](research/experiments/20261210-v1-freeze-check-main-001/record.md)。远端任务目录 2026-12-12 核对时已没有 work/tmp。坏包样例已做（12-10）：`tests/golden/v1-bad/` 25 个，CTest `golden.v1.bad` 和 `golden.v1.bad_reproduce`，在 MSVC、WSL GCC 和 ASan 下都通过，也作为 fuzz 种子。CLion 诊断已做（12-10）：9 个文件，0 个 error；修了几处 WARN（`constexpr`、按常量引用传参、测试辅助函数移进匿名命名空间），其余的有意不改，理由见 ADR。**只剩**合并，要等 holdout-r2 的结论。**修改时间精度**（用户 2026-12-10 定："默认该用B……A就做一个非默认的选项"）：写入端默认截到 100 ns，`--exact-times` 保留纳秒；已实现，MSVC、WSL GCC、WSL ASan 的 solid / cli / golden 测试通过，金样本字节未变（[记录](research/ideas/mtime-precision.md)）。us2 复跑（任务 `20261210T052258Z-f6ab372a`）通过：GCC 14 全量 45/45、Clang 20 ASan+UBSan 31/31、TSan 5/5，0 警告、0 报告，金样本字节不变（[记录](research/experiments/20261210-v1-freeze-check-main-001/record.md)）。这一阶段的 CLion 诊断已做：0 个 error，WARN 只有先前决定不改的两类，未改代码。**`list` 命令**（2026-12-10，用户"先补 list"）：`list_archive` / CLI `list` 只读索引，逐文件列出大小、修改时间、代、帧、单独取出要解压的字节、是否别名，以及空目录；修正了帮助文字里"describe 列出路径"的错话。MSVC、WSL GCC、WSL ASan 的 solid / cli / golden 测试通过；已提交（`905a2c4`）；us2 那次复跑不含它。hk1 的新语料已并进 `fuzz/corpus/`（solid +42、path +779）。详见 ADR-0017"实施记录"。holdout-r2 已通过（2026-12-10），用户"合并冻结"，已用非快进合并并入 `main`：**v1 已冻结** |
| REF-001-V | REF-001 的远端复核：us2 原生 GCC 14 Release 全量 CTest + 写包哈希对 MSVC + Clang 20 ASan+UBSan 全量 CTest；hk1 跑 10 h fuzz（fuzz 程序按用户建议在 WSL 编：`29bea3d` 的独立 worktree `~/SeedArc-ref001`，clang 21.1.8，`-static-libstdc++ -static-libgcc`，最高需要 GLIBC_2.38，0 warning，WSL 冒烟 61 s 0 产物；包 `46fa7792…`，程序 `e774484a…`） | 主Agent（Claude） | `research/local/us2-task/ref001/`、`research/local/hk1-task/ref001-fuzz/`、`STATUS.md`（记录写进 REF-001 条目或新实验目录） | us2 任务 `20261201T112414Z-842df7e4` 已结束（exit 8，11:24–13:01 UTC），结果已取回（7 165 562 B，SHA 校验通过，在 `research/local/us2-task/ref001-artifacts/`），现场已 clean。结果：GCC 14 Release 0 warning，CTest 53/53（1 256 s）；有界与 SDK 写包哈希（13 + 11 条）与 MSVC 参考一致；fuzz 构建 0 warning，300 s 冒烟 473 175 次 0 产物；Clang 20 ASan+UBSan 0 warning，CTest 52/53，0 sanitizer 报告。唯一没过的 `research.solid_recipe` 是在它自己的 CTest TIMEOUT 属性（2 400 s）处被截停，不是测试失败：以前 us2 上它要约 2 600 s，所以一直用 `cmake -P` 单独跑，这次任务脚本漏了这一步（`ctest --timeout 7200` 覆盖不了属性）。**ASan 下的 solid_recipe 这次未验证**。补跑：用户同意（"Rerun on us2"），只上传同一份 `source.zip`（`57f711ea…`），只编 `seedarc_append4_study`，用 `cmake -P` 直接跑 `check_solid_recipe.cmake`；us2 独占任务 `20261201T131110Z-8024038a` exit 0（13:11–13:53 UTC）。取回 8 753 B 并核对 SHA（用户同意下载），现场已 clean。ASan 构建 0 warning；`solid_recipe` 通过，用时 2 421 s，0 个 sanitizer 报告。**us2 部分验收完成**；hk1 独占任务 `20261201T112908Z-46691d5c`（11:29 UTC 起）**没有跑满 10 h**：fuzz 在约 15:38 UTC 被外部信号打断（日志末尾 "run interrupted"，原因未查明，疑似香港机器或服务重启），已执行 16 670 490 次（平均 1 114 次/s，约 4.2 h），**0 个 crash / ERROR / sanitizer 报告**，覆盖 2 227 → 2 246，峰值 RSS 382 MB；随后任务单元在 15:39 被重新拉起，脚本的 `mkdir` 撞上已有目录，3 s 后 exit 1。取回 17 963 B（用户同意下载，SHA 校验通过，在 `research/local/hk1-task/ref001-fuzz-artifacts/`），现场已 clean（扩充后的语料随之删除，未取回）。**10 h fuzz 验收未完成**，只有 4.2 h 无产物的证据；用户同意补跑剩下的约 6 h（"Rerun 6 h"）：同一个包（`46fa7792…`）、同一程序和安全限额，新 `task.sh` 可重入（`mkdir -p`；从第一次启动起算 6 h 预算，被重拉时在已扩充的语料上接着跑剩余时间，每次尝试单独记日志），WSL 上用假 fuzz 程序连跑两遍验证过（第一版因 `pipefail` 下 `ls` 无匹配会在首次启动就退出，已修正）。hk1 独占任务 `20261201T155527Z-3e991021` exit 0（15:56–21:57 UTC），没有被重拉（只有 1 次尝试）。用户同意下载，取回 173 706 B 并核对 SHA（在 `research/local/hk1-task/ref001-fuzz-r2/artifacts/`），收到的包与程序哈希与计划一致（`46fa7792…` / `e774484a…`），现场已 clean。结果：6 h 执行 12 937 366 次（平均 598 次/s，比第一次的 1 114 次/s 慢，原因未查），**0 个 crash / ERROR / sanitizer 报告，art 为空**，覆盖 2 240，峰值 RSS 357 MB；merge 后最小语料 1 112 个（`corpus-min.tar.gz`，156 824 B，只在本地）。补跑是从仓库种子重新开始的，不是接着第一次的语料。**两次合计约 10.2 h、29.6 M 次执行、0 产物：REF-001-V 验收完成**（us2 部分见上）。WSL 已清理：临时 worktree `~/SeedArc-ref001` 已删；`~/SeedArc-append` 里执行者拷入的 6 个改动文件和 8 个未跟踪文件与 `29bea3d` 逐字节相同，已还原并快进到 `29bea3d`，工作区干净（旧 stash 和构建目录保留） | 用户同意（"Run both"）；上传源码 zip（与 DEV-065 相同，`57f711ea…`）、`sdk_cross.py`、两份 MSVC 参考和 DEV-051 最小语料 |
| DEV-065 | E1：抽样排序能否代表整包（preference-search-r0 §7） | 主Agent（Claude） | `research/scripts/e1_sample_rank.py`、`research/experiments/20261201-e1-sample-rank-main-001/`、`research/local/e1-sample-rank-001/`、`STATUS.md` | 本机运行已按用户要求中止（未压任何包）；改为印度独占任务，输入已备好（`research/local/dev065-input/`，`e1_task.py`），用户同意上传 / 下载后，印度独占任务 `20261201T102850Z-767b7afc` exit 0（10:29–13:17 UTC），结果已取回（1 755 876 B，SHA 已核对）并 clean。构建 0 warning，CTest 53/53，写包哈希 = MSVC。**E1 未通过**：六个抽样组合都不满足事先的判定，最好的 file-256 在 all 上遗憾 0.97%，64 MiB 抽样最高 17%。排反的对全都牵涉帧、字典或 dedup 这类长距离结构。按约定，preference-search-r0 退化为"按约束在偏好档里挑"，E3 暂不做，E2 仍有用。记录与 §7 已更新；已提交并推送（2026-12-02） | 规则事先写死在脚本开头；dev 集 dup-local-dev-r1 三棵树，13 个配方，两种抽样规则；不碰留出集；只上传源码和脚本 |
| DEV-066 | 外部编解码器扫描：LZ4 / Brotli / bzip3 / PPMd / zpaq 能否占到 Zstd、LZMA2 曲线的空位，Zstd 12–17 能否填"常规"与"较快"之间的洞（项目外测量，不改代码、不引依赖） | 主Agent（Claude） | `research/scripts/codec_scan.py`、`research/scripts/codec_scan_task.py`、`research/experiments/20261201-codec-scan-main-001/`、`research/local/dev066-input/`、`STATUS.md` | 规则和任务脚本已写好，WSL 上用 xz 测过测量框架；用户同意上传 / 下载（"Approve upload+download"）。第 1 次 `20261201T141935Z-7b80e768` 因漏传 C++ 编译器、zstd configure 失败，已取回日志并 clean；第 2 次 `20261201T142053Z-12dd2988` exit 0（14:21–18:10 UTC），取回 34 319 B 并核对 SHA，现场已 clean，证据（去掉服务器路径）在实验目录 `india/`。**已测 21 个单元，全部解压核对通过；bzip3（镜像连接失败）和 PPMd（7zip 包里没有 `7zz`，是我脚本找错名字）没测到**。观察：zpaq -m5 只比 xz 256 MiB 小 1.1%，解压却要 2 510 s；brotli q11 lw28 比 xz 大 2.5%，压缩 1 464 s；zstd -12/-15/-17 long（86.7/84.3/78.8 MB，25/82/162 s）已经填上"常规"与"较快"之间的洞；lz4 -1 压缩 1.29 s（zstd -3 的 1/3），体积大 83%，lz4 -9/-12 被 zstd -3 压住。限制：解压时间约 1 s、RSS 约 21 MB 是测量地板；单流单线程，不能直接换算成 SeedArc 档位。未测：zstd `--fast`、bzip3、PPMd。已提交并推送（2026-12-02） | 用户方向：偏好分级按已知算法能力定向确定，不盲目搜索；"也许是算法少了，得尝试引进新算法"；同意先在项目外量。去重后的 dev 流 491 439 783 B，SHA `1d6acc90…` 事先算好；接哪个算法之后按 B 级单独评估 |
| DEV-066b | 外部编解码器扫描补测：bzip3、PPMd（7za）、zstd `--fast=4/1` 与 `-1`，同一条去重流、同一规则，锚点（zstd -3/-9/-15/-19 long、xz -6/-9e、lz4 -1）同次重测 | 主Agent（Claude） | `research/scripts/codec_scan.py`（加 `FOLLOWUP` 集合）、`codec_scan_task.py`（`followup` 参数、apt 强制 IPv4 与重试、按 ELF 找程序）、`research/experiments/20261201-codec-scan-main-002/` | 印度独占任务 `20261202T010923Z-8ab50bb9` exit 0（01:10–01:59 UTC），用户同意下载，取回 33 913 B 并核对 SHA，现场已 clean，证据（去掉服务器路径）在实验目录 `india/`。14 个单元全部测完、解压核对通过；7 个重测锚点的压缩字节与主扫描逐字节相同，压缩时间漂移 0–21%。观察：bzip3 -b256 87.3 MB / 62 s，解压 64 s，被主扫描的 zstd -12 long（86.7 MB / 25 s，解压 1.3 s）压住；PPMd o8/o32 被 zstd -9 压住；zstd 最快档（-1、--fast=1/4，开 long）压缩 3.1–3.3 s，lz4 -1 为 1.34 s。两次合起来，只有 LZ4 在最快一端占到 Zstd 没占的位置。限制：zstd 快档都开了 long，不开 long 的没测；WSL 上用 4 MB 小流验证过 followup 集合（xz 与 7za PPMd 正常，缺的工具跳过，错误集合名被拒）。已提交并推送（2026-12-02） | 用户同意补测（"Run follow-up scan"），上传的只有脚本；结果下载另行请示 |
| DEV-067 | 偏好分级 r1 想法稿：五档（最小 / 较小 / 常规 / 较快 / 最快）加约束规则，默认不试压，取代 r0 §5 的搜索流程 | 主Agent（Claude） | `research/ideas/preference-search-r1.md`、`research/ideas/preference-search-r0.md`（加指向 r1 的一行） | 草稿已写（2026-12-02）：前三档沿用 ADR-0013 三档的配方，只改名；较快档待 T1（SeedArc 内实测 zstd-12/15/17 × 帧）；最快档暂用 zstd-3，LZ4 等 T3 后另做 B 级评估；约束（提取上限、解压内存、压缩内存、要快解压）按规则改帧 / 字典 / worker / 算法族，同输入同种子。§7 五项用户 2026-12-02 全部按推荐定（"Go with recommendations"）：前三档改名并停用旧名、"要快解压"作约束、约束写进设置不临时探测、最快档先用 zstd-3、实验先做 T1+T2。T1–T4、E2 未运行；工具改名尚未实现。只改文档，未实现，未冻结。users_idea 两份原稿与快照一致（`368ad5b9…`、`550dd2ba…`）。已提交并推送（2026-12-02） | 用户方向（2026-12-01）："最小，较小，常规，较快，最快 … 按照已知算法的能力上，定向搜索"；用户要求起草（"Draft r1"） |
| DEV-068 | r1 的 T1 + T2（一次印度任务）：较快档配方（zstd-12/15/17 × 帧 32 MiB/128 MiB/整帧，加 4 个锚点，各打包两次并 verify）；帧越大是否越小（lzma2-9e-sdk 帧 16–256 MiB，有无 dedup，保存 describe） | 主Agent（Claude） | `research/scripts/tier_t1t2.py`、`tier_t1t2_task.py`、`research/experiments/20261202-tier-t1t2-main-001/`、`research/local/dev068-input/` | 计划已写好（2026-12-02），规则与通过条件事先写死；WSL 上用 1.5 MB 小树完整跑通 run + analyse。用户同意上传和下载（"Approve upload+download"）；印度独占任务 `20261202T132946Z-67dd3347`（只上传源码 zip `57f711ea…` 和脚本）13:30–14:26 UTC，exit 0；Release 0 warning，CTest 53/53，写包哈希与 MSVC 参考一致。**完成**：T1 通过，推荐较快档 `solid/zstd-17/g1-r0/frame-32MiB/dedup`（84.5 MB，43.2 s，verify 3.2 s），但离 45 s 上限只有 4%；用户定"Keep, retest later"：暂定此配方，界限不改，定稿前复测；T2 两组都只在 32 → 64 MiB 变大（dedup +2.0%，无 dedup +0.7%），提取上限规则改为查实测表，原因未查清（describe 无每帧字节）。证据在实验目录 `india/`，结果包已取回核验，远端任务已清理。已提交并推送（2026-12-02） | 用户定"实验先做 T1 和 T2"并要求做计划（"Plan T1+T2"） |
| DEV-069 | r1 的 T3（最快档要不要 LZ4）加两件 DEV-068 留下的事：较快档复测、T2 在 32 → 64 MiB 变大的原因（一次印度任务） | 主Agent（Claude） | `research/tools/`（只加打包输出：每帧压缩字节、首文件序号、分段时间）、`research/scripts/codec_scan.py`（加 `t3` 集合）、新的 T3 脚本与任务封装、`research/experiments/20261202-t3-fastest-main-001/` | 用户同意计划（"Go ahead"）并要求测试都放服务器上跑（"都跑起来吧，在服务器上跑"）。研究工具已加输出（只加输出，MSVC 0 warning、CTest 52/52、SDK 11 包与 MSVC 参考逐字节相同；WSL GCC 15 构建 0 warning、冒烟跑通；WSL 完整 CTest 被会话结束打断，作废）。**印度完成**：独占任务 `20261202T173019Z-4c4fcb6a` 17:30–18:00 UTC exit 0，Release 0 warning、CTest 53/53、写包哈希与 MSVC 参考一致；结果包已取回核验并 clean。**T3：不引进 LZ4，最快档保持 zstd-3**（不开 long 时 zstd `--fast=4` 2.01 s，是 lz4 -1 的 1.45 倍，未到 1.5；SeedArc 最快档 4.96 s 里压缩只占 14.5%，大头是 verify 31%、列目录 19%、串行 CRC/dedup 17%、写索引 11%）。**复测：较快档 zstd-17 32 MiB 平均 42.4 s，保留**。**T2**：变大全在 rustup 的 Windows 工具链二进制，cargo 源码正常变小；原因猜想为帧边界拆开了两套相近工具链，未验证。**us2 完成**：独占任务 `20261202T173152Z-31397c0e`，99 min，exit 0：GCC 14 0 warning、CTest 53/53，有界 13 项与 SDK 11 包哈希与 MSVC 参考一致；Clang 20 ASan+UBSan CTest 52/52 加 solid_recipe（cmake -P，2 463 s）通过，sanitizer 报告 0；TSan `--jobs 3` 打包加 verify（zstd-3、lzma2-3-sdk）报告 0；已取回核验并 clean。上传的是 `git stash create` 快照打的源码 zip `8c5bba7c…` 和脚本，不传数据；已提交为 `0b3dbe6` 并推送（2026-12-02，用户要求）。判定事先写死：外部不开 long 的 zstd 仍比 lz4 -1 慢 1.5 倍以上、且 SeedArc 最快档里压缩占整次调用一半以上，LZ4 才进 B 级评估；较快档 zstd-17 32 MiB 复测 3 轮平均 ≤ 45 s 才保留。两边结果的下载经用户同意（"Approve downloads"） | 用户定"先把该测的测完"，同意从 T3 的计划写起（"可以"） |
| DEV-070 | T2 验证：用工具自己精确分解 `lzma2-9e-sdk` 32 → 64 MiB 帧变大的 1.5 MB，分清"合并变差"和"拆散了相近内容"，并检验 DEV-069 的"两套工具链"猜想（一次印度任务） | 主Agent（Claude） | 新脚本 `research/scripts/t2_split.py`、`t2_task.py`、`research/experiments/20261202-t2-split-main-001/` | 完成（印度独占任务 `20261203T030457Z-f391be72`，647 s，exit 0；用户同意上传和下载，结果包 `de105ba4…` 已核验并 clean。0 warning，写包核对一致，三个整包与 DEV-068 字节相同，32 帧单独重压与整包逐字节相同，49 段 0 失败，恒等式成立。**结论**：拆散了相近内容（B）——差额 +1 496 805 B 几乎全来自 32 MiB 帧 10：rustup 1.85.0 的 `libstd-….rlib` 与 `std-….dll` / `.pdb` 被 64 MiB 边界分开，多 2 425 941 B；合并变差（A）与"两套工具链"猜想都不成立。常规档 32 MiB 不变；按内容放帧边界值得在冻结前研究。已提交为 `e38288c` 并推送，2026-12-02） | 用户 2026-12-02 同意"先把 T2 的验证跑完，然后搬进 core"，并要求先写计划。[计划](research/experiments/20261202-t2-split-main-001/record.md)：每个 32 / 64 / 128 MiB 帧及其交集碎片单独整帧打包，按恒等式 Σ C(Q) − Σ C(P) = Σ g(P) − Σ g(Q) 分解，判定事先写死。研究工具不改；上传源码 zip 和脚本，不传数据；上传、下载都要用户同意 | 用户同意计划后实施 |
| DEV-064 | 按偏好搜索种子：设计想法稿 | 主Agent（Claude） | `research/ideas/preference-search-r0.md`、GUI 功能规划 §2.4 与 user-vision 的链接、`STATUS.md` | 想法稿完成，§8 用户已按推荐定（2026-12-01）；下一步 E1 | 只写文档；E1–E3 未运行；不改格式与种子含义 |
| REF-001 | `append4_study.cpp` 源文件瘦身（[指导](docs/source-slimming-guide.md)） | Agent (Gemini 4 Hydrogen) | `research/tools/append4_study.cpp`、新片段 `research/tools/append4_{volumes,plan_search,encode,container,decode,commands}.hpp`、`STATUS.md` | 完成，协调者复核通过，已提交 | A–F 六步全过：`append4_study.cpp` 4537→601 行；`move_check.py` 3996 行搬移 / 0 未解释新增 / 0 丢失；MSVC Release 6 步均 0 warning、CTest 52/52、usage（3933 B）与 `sdk_cross.py`（1010 B）逐字节相同；WSL GCC 15.2.0 Release（53/53，0 warning）与 Clang 21.1.8 ASan+UBSan（53/53，0 warning / 0 报告）通过；§6 可选 `store_archive_tests.cpp` 未拆，CLion 未运行 |
| DEV-028 | 降低多代追加漂移（探针） | 主Agent（Claude） | dictionary.{hpp,cpp}（参考前缀 / 字典的研究帧）、drift_probe.hpp、check_drift_probe.cmake、drift_probe_task.py、[设计草案](research/ideas/append-drift-r0.md) | 探针完成，执行者报告通过；未改格式 | 印度任务`20261126T054303Z-a0c79396` exit0，[记录](research/experiments/20261126-append-drift-main-001/record.md)：训练字典全都更差；Zstd-9下按前3层目录分组、各组引用同组旧文件，源码类追加漂移缩小30–52%（新批少4–7%，单帧依赖7–31MiB），Zstd-3几乎无效；本机小样（64%）高估。建议先做不改格式的整理建议，分组参考作候选格式能力待补测提取依赖代价。MSVC 48/48、WSL GCC 49/49、ASan 20/20、印度48/48+新测试，0警告。另记：DEV-026本机索引剖析读过append-r1 holdout的Linux小树（仅测耗时、未调参） |
| DEV-029 | 不改格式的整理建议 | 主Agent（Claude） | recipe_commands.hpp（`describe` 新增 consolidation 字段；`consolidate-check` / `consolidate`）、append4_study.cpp（命令分派）、check_solid_recipe.cmake §3b、[设计草案 §6](research/ideas/append-drift-r0.md) | 实现完成，执行者报告通过；未改格式；**整理门槛未定（由用户决定）** | `describe` 只报事实（代数、追加原文占比），不猜漂移；`consolidate-check` 解码全部文件、按配方（默认最后一代）重建为一代、逐字节核对后报告节省，不写文件；`consolidate` 另写出新包（不覆盖）。测试核对：4种情形（保持配方 / explicit / 混合修订 / 换成 LZMA2）重建结果与同一棵树的 `recipe-pack` **逐字节相同**，输入不被修改，各种拒绝均不写出。MSVC 48/48、WSL GCC 49/49、Clang ASan+UBSan 20/20，0警告。真实规模的整理耗时与内存已由 DEV-030 实测 |
| DEV-030 | 整理代价实测 | 主Agent（Claude） | consolidate_dev.py / consolidate_task.py、[记录](research/experiments/20261126-consolidate-main-001/record.md) | 完成，执行者报告通过；未改格式 | 印度任务`20261126T082951Z-44c21edb` exit0，120条命令全部成功：每代 check 字节=全新打包，最终整理包SHA=全新打包。源码第4代节省 Zstd-3 10.7% / Zstd-9 13.0% / LZMA2-9 15.0%（与追加比例近似成正比），文本≤1%。Zstd-9 追加1.4s、整理12.6s、全新打包10.6s；LZMA2-9 22s / 132s / 136s；研究工具峰值约原文2.3倍（正式实现须流式）。check≈重压一次，便宜的估算（抽样）未做。**门槛待用户定** |
| DEV-031 | 跨CPU / 跨构建逐字节核对 | 主Agent（Claude） | cross_cpu_check.py / cross_cpu_india_task.py、[记录](research/experiments/20261126-cross-cpu-main-001/record.md) | 完成，执行者报告通过；未改格式 | 46个包+2个探针结果：印度构建在 in1 / us2 / hk1，us2 构建在 us2 / hk1，MSVC 在 Windows，全部与印度参考逐字节相同（codec 版本固定为 zstd 1.5.7 / liblzma 5.8.4）。us2：GCC 14 Release 49/49、Clang 20 ASan+UBSan 49/49，0警告0报告（Clang 18 因 `<expected>` 兼容问题不可用）。修了核对脚本自身的排序缺陷（Windows 上 Path 排序不分大小写）。hk1 小内存摸底：42MB 输入最高用 820/961 MiB。Clang 构建没有参与 SHA 比较，ARM 未覆盖 |
| DEV-032 | 研究容器读取的模糊测试 | 主Agent（Claude） | append4_fuzz.cpp（严格解析 + 完整解码 + 损坏恢复；每个输入原样一遍、重算全部 CRC 再一遍）、append4_study.cpp（`main` 在模糊测试构建里改名，可接受的帧上限只在模糊测试构建里降到 64 MiB）、research/tools/CMakeLists.txt、fuzz-corpus/append4（15 个种子，含 DEV-034 后新增的 2 个 extreme 种子；普通构建作回放测试 `research.append4_fuzz_replay`）、[记录](research/experiments/20261126-append4-fuzz-main-001/record.md) | 完成，执行者报告通过；未审计 | 已验证：WSL Clang 21 试跑 150 s 共 341 814 次、us2 Clang 20 试跑 300 s 共 313 843 次，均无崩溃和 sanitizer 报告，构建 0 警告；MSVC 50/50。hk1 长跑（任务 `20261126T113814Z-241afb1b`，us2 Clang 20 构建，DEV-034 之前的代码）：36 001 s 共 26 206 715 次，0 个产物，cov 2298，峰值 RSS 384 MiB；语料最小化为 1111 个，存于实验目录。DEV-034 后复核：MSVC 回放 1111 + 15 个输入通过；WSL Clang 21 回放 1126 个通过，再跑 1200 s 共 2 779 620 次，0 个产物。只覆盖研究容器读取，复核时长远短于长跑 |
| DEV-036 | 整文件重复与有界分帧 | 主Agent（Claude） | dup_probe.hpp（`dup-probe DIR VARIANT LIMIT`，schema r1 含 `dedup_same_cut`）、append4_study.cpp（命令入口）、check_codec_probe.cmake、dup_probe_task.py、dup_local_corpus.py、[dup-local-dev-r1](research/datasets/dup-local-dev-r1.md)、[记录](research/experiments/20261127-dup-probe-main-001/record.md) | 完成，执行者报告通过；未提交、未审计 | 已知答案的小树检查通过（同帧 / 跨帧 / 空文件 / 保持原帧），非法参数拒绝；本机结果与独立 Python SHA256 分组一致；r1 工具重跑 8 组的 baseline / dedup 字节与 CRC 与 r0 相同。数据集 `--check`：16 258 个文件、与留出 / 测试集共享内容 0。MSVC 0 警告、`research.codec_probe` 通过；WSL GCC Release 51/51、Clang ASan+UBSan 22/22（r1 工具）。印度任务 `20261127T070138Z-b73743dd` exit 0、CTest 51/51、写入端固定小包一致；两树 0 重复（数据集按构造每内容只留一个路径，事先未核对，已记为设计疏漏）；已取回并清理。近似重复未测，CLion 诊断未运行 |
| DEV-037 | 有界固实切点规则 | 主Agent（Claude） | cut_probe.hpp（`cut-probe DIR VARIANT LIMIT`，13 条规则）、append4_study.cpp（命令入口）、check_codec_probe.cmake、cut_probe_summary.py、[frame-cut-r0](research/ideas/frame-cut-r0.md)、[记录](research/experiments/20261127-frame-cut-main-001/record.md) | 完成，执行者报告通过；未提交、未审计 | 已知答案小树（目录交界、窗口下限、worker 数无关、非法参数）通过；greedy 与 DEV-036 baseline 8 组逐一相同；MSVC 0 警告，WSL GCC 51/51、ASan+UBSan 22/22；CLion 未运行 |
| DEV-038 | 配方整文件去重（ADR-0008） | 主Agent（Claude） | solid_plan.hpp、append4_study.cpp（encode_pending / check_recipe_frames）、recipe_commands.hpp（describe 别名数）、check_solid_recipe.cmake、recipe_fixture.py（dedup / realias）、fuzz 样本 r5-recipe-dedup-{seed,explicit}、[ADR-0008](docs/decisions/0008-recipe-whole-file-dedup.md)、[记录](research/experiments/20261127-dedup-recipe-main-001/record.md) | 完成，执行者报告通过；未提交、未审计 | 正向 / 拒绝用例（无 dedup 位、错位、指向后文件、跨组、跨代、拼写、保留位）通过；真实数据帧字节 = DEV-036 预测；MSVC 50/50、GCC 51/51、ASan+UBSan 22/22；GCC = MSVC SHA；fuzz 1200 s 0 artifact；CLion 未运行 |
| DEV-039 | 并行编码内存预算 | 主Agent（Claude） | core/codec/dictionary.{hpp,cpp}（`solid_encoder_memory`）、recipe_commands.hpp（`memory-estimate`）、append4_study.cpp（入口）、check_codec_probe.cmake、[记录](research/experiments/20261127-parallel-memory-main-001/record.md) | 完成，执行者报告通过；未提交、未审计；ADR-0009 已接受 | 估算 ≥ 实测斜率（8 配方）；SHA 与 jobs 无关；MSVC 50/50、GCC 51/51、ASan+UBSan 22/22；只测 Windows；CLion 未运行 |
| DEV-035 | 分帧并行编码 | 主Agent（Claude） | append4_study.cpp（`encode_pending` 拆为串行排帧 + 并行压帧，`--jobs` 前置选项）、research/tools/CMakeLists.txt（链接 Threads）、check_solid_recipe.cmake、[记录](research/experiments/20261126-parallel-frames-main-001/record.md) | 完成，执行者报告通过；未提交、未审计 | 4 个配方 × jobs 1/2/5 与 recipe-append（4）、consolidate（3）逐字节等于单线程，非法取值拒绝。MSVC 50/50、WSL GCC 51/51、Clang ASan+UBSan 22/22、模糊测试构建 0 警告；GCC 上 `--jobs 4` 的 lzma2-6e 固定包 SHA = DEV-034 的 `4135f930…`；ThreadSanitizer（仅工具插桩）3 配方 × jobs 1/4 0 报告。本机计时见记录（参考值）。印度复测：任务 `20261127T043709Z-23fb8de4`（独占，监控补丁 `d88dc2fc…`，入口 parallel_frames_task.py，source.zip `6694f9fc…`，工具 `46218769…`）exit 0，CTest 51/51、写入端固定小包一致；36 次打包每配方 SHA 相同，6 次 verify 通过；源码 4 线程 3.30–3.38×，文本（3 帧）1.92–2.10×；已取回并清理。CLion 诊断未运行（MCP 连接失败） |
| DEV-034 | 配方允许集加入 LZMA2 extreme（ADR-0007） | 主Agent（Claude） | solid_plan.hpp（`RecipeFields::extreme`、Seed bit 15、显式 bit 16、文本 `lzma2-<n>e`）、dictionary.{hpp,cpp}（`compress_solid_codec` 加 `extreme` 参数）、append4_study.cpp（写入端传入）、recipe_commands.hpp（describe 标为声明值）、recipe_fixture.py（retag 支持显式记录）、check_solid_recipe.cmake、check_codec_probe.cmake、ADR-0007 / ADR-0006 修订记录 | 完成，执行者报告通过；未提交、未审计 | 测试：`lzma2-9e` 两种表示载荷相同、十六进制 Seed 与文本一致、追加保留 extreme、索引式提取、合并等于直接 recipe-pack；`lzma2-6e` 21 MiB 两帧提取与追加；拒绝 7 种拼写变体与 Seed 0x8000 / 0xa400 / 0x12500；retag 出的 Zstd+extreme、保留位非零记录（Seed 与显式各两种）被 verify / describe 以"bad solid recipe record"拒绝，extract 不写输出；`recipe-pack lzma2-9e` 数据部分等于 `codec-probe-framed`。MSVC（dictstudy-check）50/50、WSL GCC Release 51/51、Clang ASan+UBSan 22/22，0 警告、0 报告。固定包 SHA（MSVC = GCC）：bounded_fixture `all` + `solid/lzma2-9e/g2-r1/frame-16MiB` = 11773ac2…259b；recipe_fixture `big` + `solid/lzma2-6e/g1-r0/frame-16MiB` = 4135f930…a2a3。未在印度 / us2 / hk1 上复核，CLion 诊断未运行（MCP 连接失败），cross_cpu_check.py 的配方集未改 |
| DEV-033 | 现有编解码器没用上的能力 | 主Agent（Claude） | dictionary.{hpp,cpp}（只供研究的 `compress_solid_variant` / `decompress_solid_variant`）、codec_probe.hpp（`codec-probe` / `codec-probe-classes`）、append4_study.cpp（命令分派）、check_codec_probe.cmake（`research.codec_probe`）、codec_probe_task.py、[设计草案](research/ideas/codec-capabilities-r0.md)、[记录](research/experiments/20261126-codec-capabilities-main-001/record.md) | 完成，执行者报告通过；**未改格式、未改配方允许集** | 印度任务`20261126T122803Z-2b7b1942` exit0，40条命令全部成功，CTest 51/51；本机 MSVC、WSL GCC、ASan+UBSan 0 警告。整帧结果：LZMA2-9e 比 LZMA2-9 再小 2.7%（源码）/ 2.1%（文本）/ 1.6%（native-bin，仅本机），编码慢 1.3–1.9×，解码不变；Zstd 强开 LDM 无效（level≥16 且窗口 2^27 时 zstd 已自动开启）；Zstd-22 被 LZMA2-9 支配；Zstd 多线程输出与线程数无关但≠单线程，+0.01–0.07%，源码 Zstd-19 4 核 2.97×、文本 1.18×、Zstd-9 无提速；BCJ 在固实帧里 +4.3%（破坏重复副本匹配），按类分帧 +0.4%，均不采纳。第二轮（任务`20261126T142050Z-a05e18e1` exit0，新增 `codec-probe-framed`，与 recipe-pack 数据部分逐字节相等）：32 MiB 分帧完整归档上 LZMA2-9e 比 LZMA2-9 小 2.72%（源码）/ 2.08%（文本），编码慢 1.69× / 1.43×；LZMA2-6e 也小 2.8% / 1.9%，源码上甚至比 LZMA2-9 小 1.4%；分帧下强开 LDM 仅 −0.26% / −0.15%。用户已接受 [ADR-0007](docs/decisions/0007-recipe-lzma2-extreme.md)，实现见 DEV-034 |
| DEV-026 / 027 | 多算法 / 级别曲线；多代追加生命周期 | 主Agent（Claude） | dictionary.{hpp,cpp}（LZMA2固实帧）、solid_plan.hpp（允许集Zstd1–19 / LZMA2 0–9）、append4_study（按配方codec编解码）、archive_path / unicode_profile（清单检查提速）、codec_curve_dev / task、配置 | 完成，执行者报告通过 | 印度任务`20261126T030601Z-7c37b24c` 622命令exit0；[记录](research/experiments/20261125-codec-curve-main-001/record.md)；未提交 | 用户2026-11-25指示"先做234"；MSVC 47/47、WSL GCC 48/48、ASan+UBSan 19/19，0警告；清单检查本机29→约10ms（9.2k条目） |
| DEV-025 | Seed配方r1（ADR-0006） | 主Agent（Claude） | solid_plan.hpp、append4_study.cpp、recipe_commands.hpp、recipe_fixture.py、check_solid_recipe.cmake、ADR-0006 | 实现与验证完成，执行者报告通过 | 用户确认三项推荐方案；MSVC 47/47、Linux GCC 48/48、ASan+UBSan相关6/6，0警告；未提交 |
| DEV-024 | 索引式真实单文件提取 | 主Agent（Claude） | append4_study（parse拆分、bounded_extract.hpp、Windows UTF-8参数）、check_bounded_extract.cmake、bounded-solid-r0文档 | 实现、验证与首轮测量完成，执行者报告通过 | MSVC 46/46、Linux GCC 47/47、ASan+UBSan相关5/5，0警告；[测量记录](research/experiments/20261125-bounded-extract-main-001/record.md)：任务`20261125T173431Z-7f6b8cdd` 80命令exit0（第1次运行器目录冲突已修复并保留证据） |
| DEV-023 | 有界固实扩展dev与批次取舍测试 | 主Agent（2026-11-25领取，Claude） | 本任务Python运行器 / 配置 / 清单 / 实验记录与分析；`research/experiments/20261125-bounded-expand-main-001/` | 执行者报告通过，待主模型审计 | [记录](research/experiments/20261125-bounded-expand-main-001/record.md)：阶段A复算0差异；496命令 / 4单元独立审计通过，128主编码全verify，ELF与DEV-022同SHA，CTest46/46；任务`20261125T154526Z-8e750889` exit0、bundle核验、已clean；未改协议与压缩实现 |
| DEV-022 | 有界固实平衡顺序稳定性复测 | 主Agent | 轮换运行器 / 分析 / 研究选项与记录 | 复测完成，研究选项已列出 | 四轮120命令 / 44包SHA一致，32/64MiB读取收益均复现；同数据 / 热缓存，下一步扩数据 / I/O，见记录 |
| DEV-021 | 有界固实分段联合取舍dev | 主Agent | append4私有写入选项 / 计量、测试、研究脚本 / 文档 | 首轮dev完成 | 128命令 / 40包 / 20对载荷，Windows45、Linux46、相关ASan4；小体积代价换提取改善，单遍待轮换复测，见完整记录 |
| DEV-020 | 异构与正式版本变化策略复用dev | 主Agent | 新数据清单 / Python运行器 / 分析 / 研究文档 | 完成机制基线，转速度 / 恢复目标 | 25命令 / 10包 / 5对载荷、Linux45/45；237MB正式版本127修改，按速度优先不主推87s只省5KB；详见DEV-020记录 |
| DEV-019 | 固实预算搜索、旧计划复用与公平对照 | 主Agent | solid_plan.hpp、append4_study.cpp、CMake / 研究测试、新清单 / 运行器 / 分析 / 文档 | 实现与本轮实验完成，IDE待补 | Windows44/44、印度Release45/45、相关ASan2/2；25命令 / 10包 / 5载荷对照，4×搜索无收益，追加大7%但更快；见当前基线与DEV-019记录 |
| DOC-001 | 研究归档及协作规范 | 本次主 Agent | AGENTS、STATUS、README、研究目录及相关流程文档 | 完成 | 本地链接、JSON 模板与归档结构检查通过；仅文档工作 |
| DOC-002 | 第三方源码目录与 UI 计划同步 | 本次主 Agent | third_party/README、AGENTS、README、STATUS、开发计划与架构文档 | 完成 | 21 份 Markdown 本地链接检查通过，third_party 文档未被项目规则忽略；无源码引入或构建测试 |
| DOC-003 | 用户想法更新检查与设计输入 | 主 Agent | AGENTS、STATUS、README、开发计划与流程文档 | 完成 | 已读两份原稿，记录哈希与影响；23 份 Markdown 本地链接及原稿哈希核对通过，原稿未改动；仅文档工作 |
| IDE-001 | CLion MCP 诊断接入与规范 | 主 Agent | AGENTS、开发说明、STATUS，必要的相关代码修正 | 完成 | 超时根因已定位（Nova 只分析可见编辑器；窗口失焦后不出结果），方法写入开发说明；17 个源文件 / 头文件取得 errorsOnly=false 诊断，修复 1 个 ERROR（越界枚举转换），其余仅风格提示；见 [M1 记录](docs/m1-validation.md#clion-诊断第四轮) |
| DEV-001 | M0 工程骨架 | 主 Agent | CMake 配置、core、cli、tests、构建说明与 STATUS | 完成 | 六套配置各 13/13，ASan 13/13、格式及静态检查通过；见 [M0 记录](docs/m0-validation.md) |
| REV-001 | 外部审查阶段 1 修复 | 主 Agent | README、开发计划、验证记录、ADR、CLI 提示、error.hpp、archive.hpp、safe_output、相关测试、ADR-0002 | 待验收 | 审查原文 [docs/review_results/](docs/review_results/SeedArc_项目代码审查.md) 未改动。采纳：状态统一到 STATUS；CLI 提示去里程碑化；新增 `ErrorCode::cancelled`；`max_blocks` 1000000→262144 并加 `limits_are_coherent` 与边界测试；M2 约束写入 [ADR-0002](docs/decisions/0002-m2-store-archive-constraints.md)。延后：流式写出 / 事务 / 完整索引（M2）、CI（需用户决定，Linux 需先定 POSIX 路径规则）、CRC32C 加速（先测量）。六套 + ASan 18/18、format / tidy 通过；CLion（前台、逐个打开）复查 6 个改动文件无 ERROR，仅风格提示；safe_output.cpp 两条 `Clang-Tidy: Potential memory leak`（第 248 行 `new (storage.data()) FILE_RENAME_INFO{}` 及其在析构处的报告点）判为误报：placement new 不分配堆内存，对象可平凡析构，存储归 `std::vector` 所有；未压制检查 |
| DEV-003 | M2 Store 归档端到端 | 原实现 / 修复会话；本轮主 Agent 独立验收 | core、cli、tests、fuzz、ADR-0002、M2 记录、README、STATUS | 完成 | P1 / P2 独立复验通过：Release / ASan 各 25/25，IDE Debug 定向回归成功，4 文件完整诊断无 ERROR；本轮未改实现、未提交推送；[验收记录](docs/m2-acceptance.md) |
| DEV-013 | 跨文件共享字典可行性（阶段 D）、r2 分组语料、G5 设计 | 主 Agent（B2 协调会话委派） | core/codec/dictionary.*、core/CMakeLists.txt（一个研究目标）、tests/codec_dictionary_tests.cpp 与 tests/CMakeLists.txt、research/tools/dict_study.cpp 与 CMakeLists、research/scripts/b2_corpus_r2.py / b2_dictionary.py / README、research/datasets/b2r5-corpus-r1*（缺陷登记）/ r2*、research/ideas/shared-dictionary-r1.md / seed-ablation-r1.md、runs 20261113-dict-*、20261112-b2-independent-main-001/record.md（更正）、STATUS | 完成，待用户评估 | dev 252 次 + test 90 次往返全部一致，同组产物相同；5 种损坏或截断的容器都被拒绝；`codec.dictionary_research` 通过；MSVC Release / ASan、GCC Debug / Release、Clang Debug / Release 全量 CTest 各 37/37（新增 codec.dictionary_research），构建 0 警告，clang-format 通过，Clang Debug 下研究工具 `seedarc_dict_study` 也编译通过；CLion 阶段诊断（2026-11-14，`errorsOnly=false`）：没有 ERROR，删掉了 `dict_study.cpp` 中未使用的 `<map>`，保留的 WARN 及理由见 [L2 / L3 记录 §8.4](docs/linux-l2l3-validation.md)。合并后 `fbeffb4` 两个平台的全量矩阵见同一记录 §8 |
| DEV-012 | 冻结 r1、独立语料、B2-r5 P1 评估、Seed 消融设计、夹具清理统一 | 主 Agent（B2 协调会话委派） | research/configs/adaptive-file-r1.frozen.json、research/datasets/b2r5-corpus-r1*、research/scripts/b2_corpus.py / b2_independent.py 与 README、research/ideas/seed-ablation-r1.md、seed-adaptive-file-r5.md、新 run 20261112-b2-independent-main-001、tests/test_fixture.hpp（由 seed_test_fixture.hpp 改名并扩充）、tests/{seed_adaptive,seed_archive,store_archive,codec,store_acceptance}_tests.cpp、STATUS | 完成，待用户评估 | 350/350 往返、同组哈希一致；MSVC Release / ASan、GCC Debug / Release、Clang Debug / Release 全量各 36/36，构建 0 警告；GCC Debug 与 Clang Debug 下改动的 5 个测试各重复 50 次，0 失败、0 超时、无残留夹具；CLion 6/6 文件 0 ERROR / 0 WARN（store_archive_tests.cpp 在前台补查） |
| DEV-011 | `seed.archive_integration` 偶发失败排查 | 主 Agent（B2 协调会话委派，用户同意） | tests/seed_archive_tests.cpp、tests/seed_adaptive_tests.cpp、新 tests/seed_test_fixture.hpp、docs/b2-compression-validation.md、STATUS | 完成 | 根因：外部组件在删除后短暂列出的“原名大写 + .tmp”条目干扰了测试计数，另有 libstdc++ remove_all 死循环；实现无残留、无句柄泄漏。Release/ASan 全量 36/36；重复运行 Release 1000、ASan 200、Clang 1500 次 0 失败；见验证记录 DEV-011 节 |
| DEV-010 | B2-r5 P0 可复现基线、Adaptive-file 与统一预算对照 | 主 Agent（B2 协调会话委派） | core/seed/adaptive_file.*、core/CMakeLists 一行、research/tools/seed_archive.cpp（r5 输出、adaptive-file / oracle-file）、tests/seed_adaptive_tests.cpp 与 tests/CMakeLists、research/scripts/b2_adaptive.py 与 README、research/ideas/seed-adaptive-file-r5.md、新 run 20261112-b2-adaptive-main-001、STATUS | 完成 P0，待用户评估 | Release 36/36；195/195 往返，P0-A 45 组同哈希；ASan 36/36，Clang 定向通过（修 1 条有效警告后 0 警告），最终二进制复核 35 例一致；CLion 6 文件 0 ERROR，2 条 WARN 已修；既有 seed.archive_integration 偶发失败已由 DEV-011 修复 |
| DEV-009 | B2-r4 P0 逐块诊断与简单分配基线 | 主 Agent（B2 协调会话委派） | research/tools/seed_archive.cpp（r4 输出与 file-plan 模式）、research/scripts/b2_diagnose.py 与 README、research/ideas/seed-codec-allocation-r4.md、新 run 20261112-b2-diagnose-main-001、STATUS | 完成 P0，待用户评估 | Release 35/35；150/150 往返、对账 50/50、块边界一致、原方案 40 组归档与 B2-r3 同哈希；ASan 35/35，Clang 定向构建 0 警告；file-plan 负面 11 项；格式化后复核；CLion seed_archive.cpp（errorsOnly=false）0 ERROR / 0 WARN，仅 INFO |
| DEV-008 | B2-r3 具体计划压缩接入与小型基线 | 主 Agent | core内部计划入口、seed研究适配、工具 / 测试 / CMake、规则 / 新实验与状态 | 集成与小型基线通过，待用户评估 | Release/ASan各35/35、Clang5/5，修正后定向回归通过；120次磁盘往返、双向兼容、5例跨工具链一致；9文件CLion无ERROR，限制见 [记录](docs/b2-compression-validation.md) |
| DEV-007 | B2-r2 文件身份与叠加契约 | 主 Agent | core/seed/path_overrides、测试 / 研究工具 / 规则与新实验、相关 CMake、STATUS | 集成验证通过，待用户评估 | Release34/34、最终定向4/4；ASan定向4/4及最终新测试1/1，Clang3/3；7文件IDE无WARN/ERROR，IDE测试与工具退出0；见 [记录](docs/file-contract-validation.md) |
| DEV-006 | 文件级等级覆盖最小原型 | 主 Agent；子任务 m4_seed_prototype | core/seed/file_overrides、研究工具、相关 CMake / 测试、规则与本轮实验 / 验证记录 | 集成验证通过，待用户评估 | Release 33/33，IDE 修正后定向3/3、ASan定向3/3、Clang定向2/2；4组跨编译器输出一致，4文件IDE无ERROR（保留1条已核实include提示）；不改A/B或归档，见 [验证记录](docs/file-scope-validation.md) |
| DEV-005 | M4-A 种子候选原型与小型 M3 基线 | 主 Agent；子任务 m4_seed_prototype | core/seed、research/tools、相关 CMake / 测试、third_party/splitmix64；research 配置 / 脚本 / 本轮实验 / 文档 | 原型通过，待用户评估 | 主线程 Release / ASan 各 32/32、Clang 定向 2/2，跨工具链 4 组输出字节一致；6 文件完整 IDE 诊断无 WARN / ERROR，IDE 两个目标运行成功；基线 27/27，通过范围与限制见 [M4-A 记录](docs/m4a-validation.md) |
| PLAN-004 | Seed 探索路线与优先级调整 | 主 Agent | 开发计划、架构、research/ideas、STATUS | 完成（仅设计记录） | 位宽 / 字段 / 映射未冻结；新增表示与映射替换边界、候选修订及旧包解码约束，加入 Agent 规范；A/B/C 候选与用户评估关口，GUI 按需、Actions 延后；未实施算法或运行实验，见 [设计探索](research/ideas/seed-design-study.md) |
| IDE-002 | CLion 默认 Debug 依赖配置修复 | 主 Agent | 本地 CLion Debug profile、开发说明、M3 记录、STATUS | 完成 | MCP 重新加载成功；确认 MSVC / C++23 模式与 vcpkg 依赖；IDE CLI 版本、codec 测试均 exitCode=0，CMake 文件完整诊断无问题，见 M3 记录末节 |
| ACC-003 | M3 独立验收 | 本轮主 Agent；只读子审查 m3_review | STATUS、M3 验收记录；不改原实现 | 完成 | Release / ASan 各 30/30；format / diff 检查通过，IDE 13/14 文件完整无 ERROR；1 文件人工补查仅拼写提示；IDE 运行已在 IDE-002 补齐，详见 [M3 记录](docs/m3-validation.md#独立验收2026-11-12) |
| DEV-004 | M3 Zstd / LZMA2 块编码 | 主 Agent | vcpkg manifest、CMakePresets、core/codec、archive / store_archive / safe_output、CLI、tests、fuzz 语料、ADR-0003、M3 记录、README、开发说明、STATUS | 完成（独立验收通过） | zstd 1.5.7 / liblzma 5.8.4 经 vcpkg 钉住；七套配置 + ASan 30/30，format / tidy 通过，archive Fuzz 180 s 无崩溃；CLion 诊断 13 个文件无 ERROR，修 2 条 WARN 后 MSVC Release / Clang Debug / GCC Release 复测 30/30；[M3 记录](docs/m3-validation.md) |
| DEV-014 | Linux L1 + L2 / L3：WSL 构建与 presets；POSIX 输入枚举与安全输出（ADR-0004）；测试移植到与 Windows 同广度 | DEV-014 子会话（协调会话委派） | WSL 克隆分支 `linux-l1`（L1）与 `linux-l2l3`（L2 / L3）：CMakePresets、根 / core / cli / tests / fuzz CMake、core/filesystem/{archive_path,safe_output,input_tree}.cpp 与新 *_posix.cpp / posix_common.hpp、safe_output.hpp、cli/main.cpp、tests 下 FS 测试与 test_fixture、新 safe_output_posix_tests.cpp、check_cli.cmake、ADR-0004、docs/development.md §7、linux-l1 / linux-l2l3 验证记录、posix 草案、STATUS | 已合并到 main（`fbeffb4`，已推送），待用户验收 | L2 / L3：GCC / Clang Debug / Release 与 ASan+UBSan 各 37/37（36 项与 Windows 同名 + `cli.posix_refusals`，无 DISABLED），全量重编 0 警告；FS 九项各重复 20 次 0 失败；fuzz 三目标各 300 s 0 崩溃；内存有界在上限内（RSS 口径）。Windows（3f8d84c，协调会话在独立 worktree 中验证）：MSVC / UCRT64 GCC / UCRT64 Clang 的 Debug / Release 与 MSVC ASan 各 36/36，0 警告，无 ASan 报告；合并后 `fbeffb4`（2026-11-14）：全量矩阵 Windows 7 套各 37/37、Linux 5 套各 38/38，0 警告，没有 sanitizer 报告；msvc-fuzz 与 clang-linux-fuzz 三个目标各 300 s，0 崩溃；两个平台各 20 次重复测试，0 失败；xfs / btrfs / tmpfs / ext4 都是 12/12；印度服务器内核 6.8 上 12/12，strace 证实走了 `/proc/self/fd` 发布回退；CLion 诊断没有 ERROR（POSIX 源文件在 Windows IDE 中没有覆盖）。非 ASCII 名字按用户选择暂不支持。见 [L2 / L3 记录](docs/linux-l2l3-validation.md)、[L1 记录](docs/linux-l1-validation.md) |
| DEV-015 | 跨平台 Unicode 路径规则（[ADR-0005](docs/decisions/0005-portable-unicode-path-profile.md)）：Linux 支持 Unicode 名字；Windows 不再调用 IsNormalizedString / CompareStringOrdinal | 协调会话 | core/filesystem/{unicode_profile.*,unicode_tables_gen.py,unicode_tables.inc,archive_path.cpp,safe_output_posix.cpp}、archive_path.hpp、core/CMakeLists.txt、tests（unicode_tests.cpp 及路径 / store / codec / seed_path / check_cli 用例）、research/tools/unicode_win_diff.cpp、third_party/unicode-ucd/、.gitattributes、ADR-0001 / 0004 / 0005、[验证记录](docs/unicode-path-validation.md)、STATUS | 完成，待用户验收（未提交）。中途曾按用户要求暂停，当天恢复 | 最终代码：Windows 7 套各 39/39、Linux 5 套各 40/40，0 警告，没有 sanitizer 报告；NormalizationTest 全量一致；`unicode.tables_current` 为最新；msvc-fuzz 三个目标各 300 s、Linux path / archive fuzz 各 300 s，0 崩溃；两个平台各 12 项 × 20 轮重复测试，全部通过；Win32 差分显示新规则只更严。CLion 补查四个文件，没有 ERROR，WARN 及理由见验证记录 §3。**未解决**：暂停前出现过一次 Linux `.sandbox-test` 残留，之后未再出现，原因不明。见[验证记录](docs/unicode-path-validation.md) |
| DEV-016 | G5：带预算搜索的结构化 Seed（分组与字典分配），新留出集 `g5-holdout-r1`（本机 + 公开混合） | 协调会话 | research/ideas/seed-g5-r1.md、research/tools（dict_study 扩展与路径检查工具）、research/scripts（建库与分析）、research/datasets/g5-holdout-r1*、research/configs、research/experiments/2026111x-g5-*、research/local/g5-holdout-r1（被忽略）、STATUS | 完成，待用户评估：留出集 [g5-holdout-r1](research/datasets/g5-holdout-r1.md)（2,679 个文件，11.4 MB，与 r2 内容交集 0）已建并评估一次；`seedarc_g5_study`（研究容器 v2，random / coord / seed 三种搜索）已实现；结果为负面（H2 不成立） | 测试 `research.g5_study`（确定性、往返、Seed 只在 seed 方法中出现、116 个损坏样本全拒、10,000 个 Seed 往返）在 MSVC Release、GCC UCRT64、Linux GCC、Linux ASan+UBSan 上都通过；`seedarc_path_check` 在两个平台上判断一致；dict_study 改用共享头文件后输出逐字节不变；主测试 MSVC Release 39/39。dev 探索 [001](research/experiments/20261114-g5-dev-main-001/record.md) 和确认扫描 [002](research/experiments/20261114-g5-dev-main-002/record.md)（180 次搜索，全部逐字节往返）：小预算下方法之间有差别；docs 4× 时 seed 最好，config 4× 时 coord 最好；8× 起 coord 和 seed 打平，收益 0 到 −2.6 %（dev，不作结论）。配置已冻结为 [g5-r1](research/configs/g5-r1.frozen.json)（随 `362fb81` 推送），假设没有根据 dev 结果修改。**留出集正式评估（唯一一次）[20261115-g5-holdout-main-001](research/experiments/20261115-g5-holdout-main-001/record.md)：H0 成立（549 个产物逐字节往返，18 格重跑结果相同），H1 不成立，H2 不成立，即没有发现 Seed 的独立价值（负面结果）。** 分组搜索相对单个全局字典只多 0 到 −1.5 %；单个全局字典相对 LZMA2-6 的优势在新数据上复现（直接 −11 % 到 −35 %，折算 −8 % 到 −25 %）。分析由 `g5_analyze.py` 从原始数据生成；评估结果未提交 |
| DEV-002 | M1 实验格式与安全 I/O 设计 | 主 Agent；两个已结束子任务 | 候选 ADR、archive / filesystem 模块、tests、验证记录 | 完成 | 用户 2026-11-11 验收。error 5（沙盒 ACL）定位、提交重命名修复；卷身份 / 深度预算 / 共享模式 / 故障注入 / Fuzz 完成；六套 + ASan 18/18，format / tidy 通过；CLion 诊断完成并修 1 个 ERROR；真实 SUBST 未测；[M1 交接](docs/m1-validation.md) |

## 验证与证据

- 文档及模板检查：本地 Markdown 链接目标存在、JSON 模板可解析、研究归档目录齐备。
- M0：MSVC 19.51、GCC 16.2、Clang 22.1 的 Debug / Release 编译、链接、运行及 CTest 全部通过，每套 13 项；MSVC Release ASan 13/13，clang-format 与 clang-tidy 的分析器检查通过。命令、范围和日志位置见 [M0 验证记录](docs/m0-validation.md)。
- M2（2026-11-11）：七套配置全量重建后 CTest 24/24、构建 0 警告、MSVC ASan 无报告；`clang-format` / `clang-tidy` 通过；64 MiB 单文件往返峰值工作集增长约 1.4 MiB（断言上界 16 MiB）；Fuzz 短跑结果、命令、日志位置和未验证项见 [M2 记录](docs/m2-validation.md)。本轮未取得 CLion 诊断（clion MCP 服务 ECONNREFUSED）。
- M4-A：研究运行包括 20261112-m3-baseline-main-001、20261112-seed-plans-main-001，以及文件覆盖观察 20261112-file-scope-main-001、行为契约观察 20261112-file-contract-main-001、真实压缩首轮 20261112-b2-compression-main-001；前者为小型单块合成基线，后者仅观察拟议计划。已运行小型磁盘源码/自制样本压缩基线；尚未运行独立代表性真实语料 / Seed搜索评估、持续Fuzz。
- 本轮 DEV-008 由主 Agent 实现与验证，未启动新子任务；前轮子任务 m4_seed_prototype 已交还写权限；无运行中的构建 / 研究任务。实验事实与源码快照见上述 run ID。
- CLion MCP：通过客户端已有配置发现回环服务（不硬编码连接地址），initialize 确认为 CLion MCP Server 2026.3.0.1；实际调用 tools/list、get_run_configurations、get_compiler_info、open_file_in_editor、get_all_open_file_paths 和 get_file_problems。确认 SeedArc 项目、MSVC Debug、`-std:c++latest` 和 `/Zc:__cplusplus`；活动编辑器为 cli/main.cpp。当前会话无原生 JetBrains 工具入口，使用已配置服务的实际 MCP JSON-RPC 调用，不以命令行分析冒充 IDE。
- M1 第三轮（2026-11-11）：六套 presets 与 MSVC ASan 构建 0 警告、CTest 18/18（新增 fuzz 语料重放 2 项）；`msvc-fuzz` libFuzzer header 3065144 次 / path 576342 次（各 151 s）无崩溃；format / tidy（13 个 .cpp）通过；CLion 仍 timedOut。用户想法 SHA256 复核未变。
- M1 第二轮（2026-11-11）：六套 presets 与 MSVC ASan 构建 0 警告、CTest 16/16；clang-format / clang-tidy（全部 10 个 .cpp）通过；CLion get_file_problems 对 4 个文件仍 timedOut。详见 [M1 记录](docs/m1-validation.md)。用户想法两份 SHA256 复核未变。
- CLion 检查：早期超时的根因已在 IDE-001 定位（只分析可见编辑器、窗口需在前台），方法见[开发说明](docs/development.md#clion-mcp-检查)。返回 `timedOut=true` 的空结果不代表没有诊断。

## 阻塞、限制与下一步

- DEV-013 验证情况：已运行 dev 调参（run 001 因路径问题失败，记录保留；run 002 共 252 次）、test 正式评估一次（90 次），每次都逐字节往返，同组产物一致；5 种损坏或截断的容器都被拒绝；6 套配置全量 CTest 37/37。CLion 阶段诊断已于 2026-11-14 补做（见 [L2 / L3 记录 §8.4](docs/linux-l2l3-validation.md)）；合并后 `codec.dictionary_research` 在 Linux GCC / Clang / ASan+UBSan 下也通过。**没有验证的**：针对字典适配器的专门 Fuzz；字典实验在非 Windows 平台上的重跑；冷缓存与多机复现；研究容器的流式写出和原子提交（本来就没有实现）。实验结论只适用于 r2 test 的三类文本数据（11.6 MB / 2,294 个文件），r2 test 已用过一次。

- DEV-013 后续（尚未实施）：(1) G5 按 seed-ablation r2 的设计实现时，只能在 r2 dev 上开发，评估需要新的留出集（r2 test 已用过一次）；(2) 固实压缩作为对照方向；(3) 若要让字典进入生产路径，需先做格式设计并写 ADR（C 级，涉及格式），并改为流式写出和原子提交；(4) 研究工具目前把整个输入读进内存，压缩内存数字不能代表流式实现。Linux 移植（DEV-014）由另一会话在 WSL 的 `linux-l1` 分支进行，`dictionary.cpp` 和 `dict_study.cpp` 都没有新增 Windows 专用代码（计时与内存在 `_WIN32` 之外改用 getrusage）。

- DEV-012 下一步建议（尚未实施）：在 **dev** 划分上做 adaptive-file-r2：把 LZMA2-6 纳入默认或候选顺序、重新审视 16 KiB 小文件阈值（terminfo 上 LZMA2 能省 11 %，r1 为 0）、用廉价特征跳过已压缩数据（compressed-packages 试编码 8.6 MB 一字节未省）、改按时间计预算，最后再在 test 上做一次性评估。G5 搜索器、跨文件字典 / 固实压缩（P1-1）仍待立项。CLion 对 tests/store_archive_tests.cpp 的诊断已在前台补查，只有 INFO。本轮未提交推送。

- DEV-011 已排查并修复 `seed.archive_integration` 偶发失败（DEV-010 发现）：**测试观测问题，不是实现问题**。在同一次遍历中计数并记名的诊断下，Release 300 次失败 22 次，全部是外部组件在文件删除约 0.7 ms 后短暂列出、随后约 0.2 ms 消失的“原名大写 + .tmp”条目（`FIXED-*.SARC.tmp`）。这些条目打开即 NOT_FOUND，与被删对象的 FileId 不同；所删的是测试自己刚用 `fs::remove` 删掉的已提交对照归档，失败写入从未残留。具体是哪个外部组件未查明（Defender 未运行；Windhawk 已注入但只有时钟 mod；`fltmc` 无权限）。验证过程中另发现 libstdc++ 16.2 的 `remove_all` 遇到同类正在消失的条目时死循环（Clang 下 CTest 超时；gdb 栈为 `remove_all→__erase→remove→symlink_status`，卡住的路径是失败写入临时名对应的外部条目；外部可 rmdir，证明没有泄漏句柄）。改动只涉及测试：失败写入改到专用目录并按对象核对（删除挂起仍算残留，并有自检）；清理改用有界的 `seed_test::remove_tree`；安全扫描对已消失的名字视为安全。验证：Release / ASan 全量各 36/36；`seed.archive_integration` 在 Release 200+300 次、ASan 200 次、Clang 200+300 次 CTest 重复中 0 失败，另有直接运行 Release 500 次、Clang 2×500 次 0 失败 / 0 卡死 / 0 残留；CLion 3 个测试文件 0 ERROR，新增 1 条 WARN 已修。证据见 `build/dev011/` 与 [验证记录](docs/b2-compression-validation.md#dev-011seedarchive_integration-偶发失败排查2026-11-12)。后续：`store_archive_tests`、`codec_tests`、`store_acceptance_tests` 的夹具清理仍用 `remove_all`，在 GNU 工具链下理论上同样可能卡死，未改。

- B2-r5 下一步（P1，未做）：引入独立授权语料，预先划分开发集与评估集，在评估集上一次性检验 `adaptive-file-r1`；不在现有 5 组样本上调阈值。本轮未提交推送。

- DEV-009（B2-r4 P0）已解释 text / mixed 差距：主因是 B-r1 把约 1/3 块计划成 Store。建议候选（未实施，需用户评估）：B 的 Codec 字段不再把 Store 作为可计划项、交给 core 回退；后续 Seed 对照至少包含 B1-fixed-zstd3 与 B2-file-codec 基线并计入试编码成本与元数据。下一步按评估计划 P1 扩充代表性授权语料。本轮未提交推送。

- DEV-008已完成B2-r3真实压缩首轮。下一步评估小型基线并选择更有代表性的授权数据，再设计公平预算的候选/搜索对照；固定Codec分配中的Store占比代价需要考虑。最终Seed编码、身份和映射仍可探索。当前B2-r1/r2/r3与文档规则改动均未提交推送；用户原稿与旧实验未改写。

- 2026-11-12 用户最新方向：优先种子设计，先比较候选、让用户测试语义，再选择实验方案；不提前冻结位宽 / 字段 / PRNG；后续持续探索，通过表示与映射解耦、候选修订和旧数据兼容保留修改空间，不预建插件系统。设计输入见 [Seed 设计探索](research/ideas/seed-design-study.md)。GUI 仅在交互测试需要时启动；Actions 延后，本轮未创建工作流。M4-A与B2-r3小型真实压缩实验已完成；下一步评估基线及更有代表性的语料，再决定搜索对照，不自动冻结协议。

- CLion 旧手工 Debug profile 缺 vcpkg 工具链问题已修复（IDE-002）：当前使用 `cmake-build-debug-vcpkg`，MCP 重新加载、IDE CLI 和 codec 测试均成功；旧目录保留。用户人工补查最后一个旧测试文件仅拼写提示，忽略。历史 IDE 运行失败已由本次成功验证补齐，详见 M3 记录末节。

- M3 2026-11-12 独立验收通过：独立验收阶段只改文档，随后修复 CLion 本地配置；Release / ASan 各 30/30，IDE 13 文件完整诊断、1 文件人工补查仅拼写提示，IDE CLI / codec 运行已补齐。M3 实现及记录按用户授权提交交付，限制见 M3 记录。用户想法两份哈希未变；下一步 M4。

- M0 已核对实际工具链并完成验证；GNU presets 要求当前终端设置 SEEDARC_UCRT64_ROOT，ASan 运行时路径按实际 VC Tools 安装位置设置，详见构建说明。未验证 Windows 之外平台。
- 之前 Gopeed MCP 不可用；许可证正文已从本机标准副本取得，此问题不阻塞工程骨架。
- Git 默认 Schannel 访问曾失败，单次 OpenSSL 查询成功；沙盒读取用户全局 ignore 文件受限，项目内规则已检查。未改系统或全局 Git 配置。
- M1 已由用户验收（已知限制：真实 SUBST 盘符未测、Fuzz 仅短跑），首次提交 `fbd3fb8` 已推送到 origin/main。外部审查阶段 1 修复（REV-001）已提交为 `4c25a27`（本地 main 与 origin/main 的跟踪引用一致，未联网复核），任务仍待用户验收。
- M2（DEV-003）P1 / P2 已在代码 `4c547b2` 修复并独立复验通过；本轮仅更新验收 / 状态文档，未提交或推送。私有 DACL 行为已确认；ASan 需 VC Tools `bin\Hostx64\x64` 在进程 PATH。用户想法两份 SHA256 未变，测试无残留，无后台任务；下一步为 M4；M3 独立验收见 ACC-003，本轮不启动新阶段。
- **M2 独立验收历史**：首轮 Release 24/24，但新增回归在 Release / CLion Debug 复现两项缺陷而未通过；本轮修复后已通过上述独立复验。历史失败、修复、最新证据分别保留在 [验收记录](docs/m2-acceptance.md)，不删除负面证据。需要 IDE 前台时先提醒用户配合。
- Git 仓库属主为沙盒账户，当前用户执行 git 报 dubious ownership；本轮仅以单次 `git -c safe.directory=…` 读取状态，未修改全局 Git 配置（是否添加 safe.directory 由用户决定）。
- 2026-11-12 用户确认 CLion 改为阶段性集中检查：日常小步修改运行编译器 / 测试 / 格式检查，完整研究迭代、功能接入或里程碑验收前统一检查相关文件；IDE 独有问题、配置问题及用户指定提示按需提前检查，纯文档修改免检。所有 Agent 遵守，协调者可集成后统一检查；异常记录未覆盖范围并继续独立工作，不冒充通过。规则已同步 AGENTS.md 与开发说明。需要诊断时仍先确认前台，逐文件打开再查询。历史 REV-001 诊断证据保留于任务表。
- DEV-014（2026-11-13，Linux，分支 `linux-l2l3` 未推送，包含 `linux-l1`）：用户决定先只推进 Linux。L2 / L3 按 [ADR-0004](docs/decisions/0004-posix-filesystem.md) 实现，compress / verify / extract 在 Linux 上端到端可用，测试广度与 Windows 相同（见 [L2 / L3 记录](docs/linux-l2l3-validation.md)）。用户选定方案 A：非 ASCII 文件名在 Linux 上明确拒绝，Unicode 路径规则另行立项。与 Windows 的剩余差异见 ADR-0004 §9。Windows 侧构建与全量测试已在 3f8d84c 上通过（见 L2 / L3 记录 §7）。2026-11-14 用户同意后合并到 main（`fbeffb4`，合并前先提交了 DEV-013 `1b04a14`）并推送。合并后补做了这些项目，结果见 L2 / L3 记录 §8：
- 两个平台的全量矩阵；
- 两个平台的 fuzz 与 20 次重复测试；
- xfs / btrfs 实测（WSL 回环镜像，由用户挂载）；
- 旧内核实测（印度服务器，6.8.0）；
- CLion 诊断。

仍未做：
- 服务器上的长时间压缩测试（性能 / 压力）；
- POSIX 源文件的 IDE 检查与 clang-tidy；
- 2026-11-14 收尾：WSL 克隆已切回 `main`，同步到 `01cce38`（`linux-l2l3` 已合并，分支保留）。clang-tidy 21 在 POSIX 和 Unicode 源文件上 0 条诊断，探针对照有效（见 [L2 / L3 记录 §9](docs/linux-l2l3-validation.md)）。那处 Linux 残留做过限时排查，无法确定原因（见 [Unicode 记录 §3](docs/unicode-path-validation.md)）。

- DEV-017（2026-11-15，**计划，未实现**）：按用户的定位，Seed 的价值在于“压缩率接近固实压缩的同时，追加文件时免于重新搜索”，优势区间是大文件、无法穷举的场景。计划见 [seed-append-r1](research/ideas/seed-append-r1.md)：对照全量重建、固实、直接搜索 + 分配表、Seed 规则追加和 LZMA2-6；假设 H-ratio / H-append / H-drift / H-generalize。必须先解决的一点：G5 的“按字节排名”分组在插入新文件后不稳定。数据：用户选定本机 + 公开混合；Silesia 语料已获同意并下载（68,182,744 字节，SHA256 `0626e25f…`，zip CRC 全部通过，12 个文件、211.9 MB，只在本机），本机部分用 MSVC / MSYS2 原生二进制。用户随后同意下载 enwik8（zip CRC 通过，解出 100,000,000 字节）和 Linux 6.12 源码（SHA256 与 kernel.org 的 `sha256sums.asc` 一致）。Linux 源码含 Windows 保留名和只差大小写的文件对，改在 WSL 中解包：WSL 一度启动失败（`HCS/0x800705aa`），用户处理后恢复；已解到 `~/corpora/linux/`（86,618 个文件、1.48 GB、62 个树内符号链接）。用户补充了可复现性的两个方面（再次压缩 / 追加，以及解压）；解码端的边界（Seed 必须存进归档，不能由外部提供）和新增假设 H-meta / H-decode-repro 已写进计划 §1.1–1.2。语料 [append-r1](research/datasets/append-r1.md) 已建（2026-11-15）：四个池（linux-src、native-bin、silesia、wiki-text），dev 241.8 MB、holdout 305.0 MB，内容交集 0；每个划分都切成初始集加 3 批追加；3 条路径被 ADR-0005 拒绝（Linux 的 `aux.*`），26 个可能大小写冲突的文件被排除；每个划分都通过了生产清单检查（`seedarc_path_check --manifest` 新增模式，会补上隐含的父目录）。v3 容器和 `append_study` 工具的设计见计划 §7.2（`g5_study` 随 g5-r1 定型，不再修改）。用户决定 Seed 以明文放在文件尾部（§7.3）；“去掉 Seed 当作密码”的想法已说明风险，记为待定、需要 ADR（§7.4）。`seedarc_append_study` 已实现（§7.3.1）：v3 容器，seed / explicit / solid 三种模式，追加时旧包是新包的前缀，固实对照另有整组重压。新增测试 `research.append_study` 和固实编解码测试，在 MSVC、GCC UCRT64、Linux GCC、Linux ASan+UBSan 上都通过（Linux 42/42），0 警告。以上已在 `ae1b994` 提交并推送。用户随后指出尾部单点失效（尾部坏了或还没下载到，整个包就打不开），要求只下载了前面一部分也能先解压前面：决定新做容器 v4，加每代的代头（Seed、组键表、字典）和每个文件的本地头，尾部保留索引副本，不一致就报错；恢复记录以后单独立项（C 级 ADR）。用户又指出代头使各代成为队列：每代可以有自己的 Seed，也可以从旧 Seed 热启动、在旧 + 新文件上重搜。三种追加做法（沿用 / 新代新 Seed / 整体重搜）和新增假设 H-warm / H-queue / H-partial 见计划 §7.5（2026-11-15，未实现）。用户又指出小文件时本地头浪费，要按大小推荐并允许用户自选：代头始终写，第二层分“关 / 检查点 / 逐文件”三档，按估算开销推荐，用户可覆盖，门槛在 dev 上定（§7.5.2）。v4 已实现（§7.5.3，2026-11-15）：新工具 `seedarc_append4_study`，含代头 / 逐文件 / 检查点 / 固实帧四种记录、按头部检查点大小核对位置、做法 A / B 追加、截断恢复命令 `partial`、临时推荐规则 rec-r0（数值未经测量）；共用代码移到 `append_common.hpp`，v3 输出经核对逐字节不变；研究适配器新增 `decompress_solid_prefix`。新测试 `research.append4_study` 和固实前缀解码测试在 MSVC、GCC UCRT64、Linux GCC、Linux Clang ASan+UBSan 上通过（Linux 43/43，Windows 42/42），0 警告；selftest 1242/1242 个损坏样本被拒。已在 `c41d078` 提交并推送。用户又提出分卷压缩：设计记入计划 §7.6（卷头、按逻辑流偏移、追加从新卷开始且不改旧卷、缺卷时跳过空洞；跨卷文件、字典只在一代开头、固实帧跨卷这几处依赖已列出）。用户要求立即实现：已在 `seedarc_append4_study` 中实现 `split` / `vappend` / `vverify` / `vpartial`，含卷头、档案标识、卷链 CRC、三种复写（none / gen / dicts）和缺卷恢复（§7.6.1）；四个平台 0 警告，Linux 43/43，无 sanitizer 报告，selftest 1675/1675。已在 `7961c99` 提交并推送。
- 2026-11-16 集中检查（用户把 CLion 放到前台后）：CLion（MSVC Debug 配置，`-std:c++latest`、`/W4`，`errorsOnly=false`）检查了 `append4_study.cpp`、`append_common.hpp`、`append_study.cpp`、`path_check.cpp`、`core/codec/dictionary.{hpp,cpp}`、`study_common.hpp`、`tests/codec_dictionary_tests.cpp`、`g5_study.cpp`，**0 个错误**。
  - 已修的警告：`append4_study` 7 处可改用 `views::keys/values`、2 处可化简的 `!(a == b)`、1 处可 `constexpr`，以及 2 处“赋值用作条件”（借此收紧 `append` 的参数解析：未知参数、缺值和重复的 `--plan` 都返回 2，已手工验证）；`append_study` 1 处 `views::keys`，1 处按值传参改为 const 引用（v3 输出复核仍逐字节相同，7/7）；`path_check` 2 处移入 `if` 初始化。
  - 保留不改的：`<cstring>` “可能未使用”是误报（直接用了 `memcmp` / `memcpy`）；`DictionaryEncoder::encode` / `DictionaryDecoder::decode` “可设为 const”不改，因为它们通过 `impl_` 改动 zstd 状态；`g5_study.cpp` 随 g5-r1 冻结，其警告（`<cstring>` 误报、未使用的 `budget()`）只记录不改。INFO 级风格提示未处理；其中“冗余 static_cast”在 32 位目标上并不冗余。
  - 改后：MSVC Release 42/42、GCC UCRT64、Linux GCC 和 Clang ASan+UBSan 43/43，均 0 警告，无 sanitizer 报告。
- **MSVC ASan**（`build/msvc-asan-uv` 打开研究工具后重建；确认链接 `clang_rt.asan_dynamic`）：`research.append_study`、`research.append4_study`、`codec.dictionary_research` 通过；在 70 个文件的树上 selftest 1675/1675，无 ASan 报告。stderr 里有 zstd 字典训练器对极小分组的提示（训练失败后回退为无字典），不是错误。
- **热启动搜索**（2026-11-16，用户同意后实现，计划 §7.5.4）：`append4_study search seed|coord START … [restart|local]`，G5 r1 的两种算法按本工具的插入稳定分组重新实现，预算口径同 G5；目标与 `pack` 写出的“字典 + 数据 + 组元数据”逐字节一致（测试核对）。MSVC、GCC UCRT64、Linux GCC、Linux Clang ASan+UBSan、MSVC ASan 均 0 警告且通过。这段新代码的 CLion 复查两次超时，未完成，下次 IDE 在前台时补查 `append4_study.cpp`。
- 以上改动未提交。**尚未**：运行脚本、dev 运行（含 rec-r0 门槛、检查点大小、复写字典的开销）、门槛冻结。（MSVC ASan 和 CLion 检查已于 2026-11-16 完成，见下。）

- DEV-016（2026-11-14 开始）：G5 带预算搜索。用户选定留出集用本机 + 公开混合语料，同意下载 Django 6.1.3，已下载并核对。字典进生产的 ADR 按稳妥路线，等 G5 和固实对照都有结论后再写。计划见 [seed-g5-r1](research/ideas/seed-g5-r1.md)。

- Linux Unicode 路径支持：已作为 DEV-015 完成（[ADR-0005](docs/decisions/0005-portable-unicode-path-profile.md)），待用户验收，状态见下一条。

- DEV-015（2026-11-14，**完成，待验收，未提交**）：用户选定两个平台共用固定版本的 Unicode 规则（简单大小写折叠，Unicode 17.0.0），数据下载已获同意。中途按用户要求暂停过，当天恢复后在最终代码上补齐了全部构建、测试、fuzz 和 20 次重复，结果见 [Unicode 路径验证记录](docs/unicode-path-validation.md) §2.1。改动在 Windows 主检出的工作区里（基于 `3ddc66e`）。临时引用：Windows 仓库的 `refs/wip/unicode`（快照 `457a2d4`，不在任何分支上）、WSL 的 `refs/remotes/win/wip-unicode`，以及 WSL 工作树 `~/SeedArc-unicode`，提交后删除。CLion 诊断已于同日补做。提交和推送须由用户决定。

## 更新约定

开始、完成、阻塞、交接时更新日期、任务行和必要证据；负责人协调共享文件写入，不覆盖其他任务记录。详细日志引用文件，不复制到此处。修改长期目标时同步开发计划；研究结论必须链接对应 run ID。

## 用户想法已读快照

读取日期：2026-11-11；读取者：主 Agent（2026-11-12 种子路线调整前复核：文件清单与两份 SHA256 均未变化）。目录：[docs/users_idea/](docs/users_idea/)。这是一份已读基线，不代表后台监控。后续开发 / 规划、关键决定和交接时重新比较文件清单及 SHA256，变化后阅读并覆盖更新本节，不修改用户原稿。

| 文件 | 已读 SHA256 | 评估与处理 |
| --- | --- | --- |
| [历史 v0.2 构想](docs/users_idea/SeedPack_项目设计方案_v2.md) | `550DD2BA06CE33032850AD6D973E05C0A8F9FC58AEAEE8D1201F71745E61D715` | 基础方向已纳入路线；旧名 / 扩展名 / 阶段示例不作为现行契约，GUI 按用户最新决定在人工交互测试需要时启动 |
| [结构化种子草案](docs/users_idea/SeedArc_结构化种子设计草案.md) | `368AD5B9138F5AB3691DEF36CD0A190D70DDE5EB8086AA956B7D1AA7D6FB376A` | 纳入候选：M1 评估编码 / 版本边界，M4 字段语义与影响隔离测试，M5 随机搜索对照下的局部变异；缓存须测量并验证完整键 / 失效。128 位、字段位宽与搜索方法仍待 ADR / 实验，不提前冻结 |

本轮仅补充开发输入与检查规则，不实现种子 / 缓存、不运行性能实验。重大冲突按 AGENTS 权限模型处理，不能由草案自动覆盖已确认决策。
