# ADR-0020：拼包与拆包（按代搬运，不重压）

- 状态：**已接受（2026-12-13）**。§2 的五项由用户逐项确认，全部选了推荐项："一律拒绝"、"任意几代"、"(a)，全选时全保留"、"都允许"（修订可混拼，可拼两个以上的包）。实现见文末"实现"一节。
- 日期：2026-12-13
- 起草：主 Agent（Claude），依据[交接文档](../splice-split-handoff.md)
- 决定人：用户
- 相关：[ADR-0014](0014-format-version-1.md)（格式 v1）、[ADR-0016](0016-appended-generations.md)（多代、追加）、[ADR-0017](0017-freeze-format-version-1.md)（冻结）、[ADR-0019](0019-mapping-revision-5-x86-bcj.md)（修订 5）、想法稿 [archive-splice-r0](../../research/ideas/archive-splice-r0.md)（其中 `.seed` 部分不做）
- 用户想法原稿复核（2026-12-13）：两份 LF 规范化 SHA256 仍是 `368ad5b9…`、`550dd2ba…`，没有变化。

## 背景

ADR-0016 让一个包可以有多代，但"代"只能靠追加产生。用户要两个对称的操作（2026-12-13："分包是手误，就是拆包和拼包"）：

- **拼包（splice）**：把几个各自压好的包按给出的顺序接成一个多代包；
- **拆包（split）**：从一个多代包里取出某几代，存成独立的包。

两者都只搬帧的存储字节，不解压后重压。这项工作不改格式 v1，也不改 Seed 映射：拼出、拆出的都是普通的 v1 包。

## 决定

### 1. 格式规则：每一代必须自足（写成明确的规则）

格式 v1 的每一代满足：

1. 它的帧只用本代 GEN 记录里的配方和分组独立压缩，解码不需要任何其他代的数据（没有跨代字典、没有跨代引用）；
2. 去重别名只指向同一代里的帧（ADR-0016 第 4 条，读取端已检查）。

所以一代的帧字节与它在包里的位置无关，可以原样搬到另一个包的任意位置。这条以前是事实上成立的隐含假设，现在作为格式 v1 的规则固定下来：**将来任何引入"依赖其他代"的做法（例如 DEV-026 提过的用旧数据训练字典）都必须是新的格式版本或新的映射修订，并且这类代不能被拼包、拆包原样搬运（只能拒绝或重压）**。

### 2. 搬运时重写什么

帧的存储字节原样复制。按新位置重写：

- **GEN 体的前 16 字节**：记录自己的偏移（8）、代号（4）、本代第一个文件（4）。体的其余部分（修订号、Seed、组键表、组表）逐字节保留；GEN 记录后面的 CRC32C 重新计算。
- **trailer**：每代一项（GEN 偏移、截至本代的累计文件数、体长、GEN 体），每个文件的首帧号，每帧的偏移和代号。文件的路径、大小、CRC32C、修改时间和帧内偏移不变。
- **头部**：trailer 级别取新包最后一代配方的级别（ADR-0016 第 3 条）。
- **空目录表**：见第 5 条。

新包写到暂存文件，trailer 和 footer 写完后用读取端的完整检查读回一遍，与要写的索引逐项相同才发布（与追加共用 `finish`）；发布时整个文件再读一遍核对校验和。

### 3. 输入当作不可信

- 每个输入都先经读取端的全部索引检查（严格解析、配方与帧边界、路径清单）。
- 要搬运的每一帧在复制前都解码，帧里每个文件核对 CRC32C（与追加相同，`visit_files` 的 `VisitStored` 回调）。拆包只解码所选各代的帧：没选中的帧不进新包，不读也不解码。
- 所有计数和偏移用检查过的算术；超出上限按 `resource_limit` 拒绝。
- 同一时刻最多打开一个输入：计划时读完各输入的索引就关闭文件，写出时逐个重新打开，并要求大小和索引与计划时完全相同（否则 `io_error`）；帧里的字节若被改动而索引不变，解码时的 CRC 核对会发现。原因：1024 个输入同时打开会先撞上进程的打开文件上限（Linux 默认 1024 个描述符，Windows C 运行库默认 512 个流），见下文实现一节 2026-12-14 的修正。

### 4. 拼包规则

`splice_archives(archives, output, options, stop)`：

1. **输入个数**：至少 2 个，按给出的顺序拼接。新包的代 = 第 1 个包的全部代，接第 2 个包的全部代，……，代号从 0 重新编号。总代数超过 `max_generations`（1024）就拒绝（`resource_limit`）。
2. **路径冲突一律拒绝**（用户确认）：判断与追加相同，整包过一遍 ADR-0005 的清单检查（`check_paths`）。两个输入有同一路径、只差大小写、一边是文件另一边在同一路径下有东西（文件压目录），都按 `output_conflict` 拒绝，在写出任何字节之前。同一个包给两次也因此被拒绝。"后者覆盖"不做。
3. **修订可以混拼**（用户确认）：只要求都是格式 v1（读取端已保证）。修订 4 和修订 5 的代可以在一个包里，因为每个 GEN 记录写着自己的修订号，追加早已允许这样。
4. **只有空目录的包**：格式要求第 0 代之后每代至少有 1 个文件。一个只有空目录、没有文件的包（它唯一的一代没有文件）只能排在第一个；排在后面就按 `invalid_argument` 拒绝。
5. **空目录**：各输入的空目录表合并；合并后下面有了文件的目录从表里去掉（与追加相同）。
6. **上限**：新包的文件数加空目录数不超过 `max_archive_files`，帧数不超过 u32。
7. 跨包相同的内容各存一份（去重只在一代之内）；要省这份空间，拼好后再整理（consolidate）。

### 5. 拆包规则

`split_archive(archive, generations, output, options, stop)`：

1. **选哪些代**（用户确认）：任意几代，不要求相邻。代号列表不能为空、不能越界、不能重复（都按 `invalid_argument` 拒绝）；给出的顺序无关，新包里按原先后顺序排列，从 0 重新编号。
2. **空目录**（用户确认 "(a)，全选时全保留"）：包里的空目录表属于整个包，不分代，所以要定规则：
   - **选中全部代**：空目录表原样保留。所以整包拆出与原包逐字节相同。
   - **选中部分代**：一个记录的空目录 `d` 保留，当且仅当 `d` 不在顶层（路径里至少有一个 `/`），并且 `d` 的顶层目录（第一段路径）下面有所选各代的文件。换句话说，"落在所选代的文件所在的目录树下"，但包的根目录不算这样一棵树，否则所有顶层空目录都会被留下。`d` 在新包里一定仍是空的，因为原包里它下面就没有文件。
   - 已知局限（告知用户）：追加时，如果一个空目录后来有了文件，它会从空目录表里删掉；之后再把那个后加的代拆掉，原来的空目录找不回来。部分拆出时，顶层的空目录一律不保留。
3. 拆出的包如果既没有文件也没有空目录（例如只选了一个只有空目录、没有文件的第 0 代，而它的空目录都在顶层），按 `invalid_argument` 拒绝。

### 6. 输出

- 输出不能已经存在（`output_conflict`），从不覆盖。它与某个输入是同一个文件（同一路径、经符号链接、或只差大小写而指向同一文件）时，那个输入必然存在，所以也按 `output_conflict` 拒绝。预检和正式操作都先查一遍；最终由安全输出的独占创建和不替换的改名保证。
- 先写暂存文件，读回检查通过后改名发布。失败或取消时只删除自己的暂存文件，输出位置没有残留。

### 7. 预检（只读）

`check_splice(archives, output, stop)` 与 `check_split(archive, generations, output, stop)`：不写任何文件，只读各输入的头、GEN 记录和索引（与 describe 相同的检查，**不解码帧**），把能找到的问题全部列出：每个输入各自的错误、输出已存在、代号列表的问题、只有空目录的包排在后面、超出上限、全部同路径冲突（逐条列出前 100 个，`path_conflicts` 给总数）；没有同路径冲突时，再报第一个大小写或文件压目录冲突（`check_paths` 只给第一个）。一个输入读不开时，后面依赖它的检查不再做。帧数据的损坏只有在正式操作解码时才会发现（与 describe 和 verify 的分工相同）。没有问题时给出新包的代来源、文件数、空目录数、帧数和 trailer 之前的字节数（新包大小减去压缩的 trailer 和 footer），供界面显示和估计磁盘空间。

正式操作内部先走同一套计划逻辑，有问题就报第一个，所以预检说能做的，正式操作不会因为规则不同而拒绝。

### 8. 进度与取消

沿用 `ProgressCallback` 和 `std::stop_token`：先报 `decoding`（总数 = 要搬运的各代文件大小之和，与 verify 相同的计法），再报 `checking`（发布前读回）。`SpliceOptions` / `SplitOptions` 可以给解码线程数和内存预算（与 `VerifyOptions` 相同），只影响速度，不影响字节和错误。

### 9. 错误码

| 情形 | 错误码 |
| --- | --- |
| 少于 2 个输入、代号列表为空 / 越界 / 重复、只有空目录的包不在第一个、拆出的包为空 | `invalid_argument` |
| 路径冲突、输出已存在（含输出就是某个输入） | `output_conflict` |
| 总代数、文件数、帧数超出上限 | `resource_limit` |
| 输入的索引或帧不合规 / 校验不过 | 读取端原样返回（`malformed_archive`、`integrity_error`、`unsupported_feature`、`resource_limit`） |
| 输入在预检之后被换掉或改动（重新打开时大小或索引不同） | `io_error` |
| 取消 | `cancelled` |

## 后果

- 拼包和拆包的代价只是读写各输入（以及解码要搬运的帧做校验），与整理（全部重压）不在一个量级。
- 拼包后再按输入的边界拆包，得到与原输入逐字节相同的包，只要原输入没有顶层空目录、其空目录的顶层目录里也没有其他输入的文件。测试用这条证明"没有重新压缩"。
- "每一代自足"成了格式规则，限制了将来在 v1 里引入跨代字典的做法（那要新版本或新修订）。

## 实现（2026-12-13）

- 公共接口（`core/include/seedarc/solid_archive.hpp`，`seedarc::experimental`，未冻结）：
  - `splice_archives(archives, output, SpliceOptions, stop)`、`split_archive(archive, generations, output, SplitOptions, stop)`，都返回 `GenerationsSummary`（每代来源 `GenerationSource{input, generation}`、文件数、空目录数、帧数、新包大小、输入总大小）；
  - `check_splice(archives, output, stop)`、`check_split(archive, generations, output, stop)`，返回 `GenerationsCheck`（`issues` 每项有错误码、说明和所涉输入；`path_conflicts`；没有问题时给出新包的代来源、文件数、空目录数、帧数、`bytes_before_trailer`）；
  - `SpliceOptions` / `SplitOptions` 即 `GenerationsOptions`：`jobs`、`memory_budget`、`on_progress`。
- `core/solid/splice.cpp`：预检和正式操作共用一套计划（`plan_splice` / `plan_split`），正式操作在计划无问题时才开始写；写出时逐个输入调用 `visit_files`（拆包用 `wanted` 只读所选各代的帧），在 `VisitStored` 回调里先补写到该代为止的 GEN 记录，再核对偏移后原样追加帧字节；最后用 `finish_archive` 写 trailer、读回检查并发布。
- `core/solid/splice.hpp`（内部）：`moved_index`（由若干整代拼出新索引：GEN 体前 16 字节重写，帧偏移、代号和文件首帧号平移，其余原样，检查过的加法）和 `split_directories`（第 5 条的空目录规则）。单独放出来是为了 fuzz 能在内存里调用。
- `core/solid/pack.hpp` / `solid_archive.cpp`：`begin_output`、`finish_archive`（原 `finish`）、`empty_directories` 从匿名命名空间移到 `solid` 命名空间，追加、打包、拼包、拆包共用，行为不变。
- CLI：`seedarc splice <a> <b>... -o <out>`、`seedarc split <archive> --generations i,j -o <out>`，都可加 `--check`（只预检，不写文件）、`--json`、`--jobs`、`--memory-budget`；帮助文字已更新。
- 测试：
  - `solid.archive` 新增 `splice_tests`：修订 4 和 5 混拼、三个输入（其中一个有两代）、从拼出的包里按输入边界拆回得到与输入**逐字节相同**的包、整包拆出与原包逐字节相同、不相邻的代、顶层空目录的取舍、只有空目录的包只能排第一、线程数不影响字节、预检的数字与正式结果一致；拒绝：同路径（预检列出全部 5 个）、只差大小写、文件压目录、只给一个包、超过 1024 代、代号为空 / 越界 / 重复、输出已存在、输出就是输入（Windows 上还试了大小写不同的写法）、帧损坏（预检通过、正式操作失败）、截断；取消（开始前、复制中途）无残留；进度先 `decoding` 后 `checking`，各到总数。
  - CLI：新 `cli.splice`（预检不写文件、拼包、验证、解出、`--json`、拆回逐字节相同、冲突和错误退出码），`cli.usage` 加 12 条用法错误。
  - 金样本 `tests/golden/v1/spliced.sarc`（两代的包加两个单代包一次拼接，修订 4、5、4）和 `split-out.sarc`（四代中拆出第 0、3 代），`golden.py` 新增 `splice` / `split` 步骤；`spliced.sarc` 也复制进 `fuzz/corpus/solid/core-v1-spliced.sarc`。
  - fuzz：`solid_fuzz` 对每个被接受且帧全部解码通过的输入，按输入字节选几代，在内存里照拆包的写法写出新包，要求读取端接受且索引与计划完全相同。
- 验证（2026-12-13，本机）：
  - MSVC Release（`build/msvc-sdk`，VS 2026）：0 警告（本任务改动的文件）；全量 CTest 48/48 通过（含 `solid.many_files`，共 957 s，与 fuzz 同时跑）。
  - 本机 MSVC libFuzzer + ASan（`msvc-fuzz`）：`seedarc_fuzz_solid` 短跑 300 s，17 889 个输入，没有崩溃，没有产物。
  - WSL GCC 15.2 Release（提交 `513359d`，WSL 原生目录里的新克隆）：0 警告，全量 CTest 36/36 通过；`golden.v1.reproduce` 通过，即 MSVC 写出的 `spliced.sarc`、`split-out.sarc` 在 GCC 上逐字节复现。
  - us2（Intel，无 AVX2）任务 `20261213T150133Z-ad4f5838`，源码 `git archive 218a6eb`（服务器收到的哈希与上传的相同）：GCC 14 Release 0 警告、全量 CTest 49/49；Clang 20 ASan + UBSan 36/36；Clang 20 TSan 8/8（含 `solid.archive` 与 `cli.splice`）；Sanitizer 报告 0，共 111 min。
  - 服务器批次 [splice-servers](../../research/experiments/20261214-splice-servers-main-001/record.md)（`218a6eb`）：us2 Clang 20 Release 0 警告、全量 49/49（金样本在 Clang 上也逐字节复现），Clang 20 libFuzzer 两路各 8 h（solid 输入上限 128 KiB 共 4 223 817 次、path 70 646 280 次）0 个产物；印度大包（cargo + rustup 三档、整树两半两档）71 项检查全部通过，拼包（``--jobs 4``）比分别打包两个输入快：medium、smallest 约 40–50 倍，fastest 约 2.6 倍，`--jobs` 与内存预算不改字节，拆回逐字节相同，解出 16 258 个文件与清单一致。hk1 solid fuzz 10 h 在跑。
- **修正（2026-12-14）：同时打开的输入数**。印度那一轮里 1024 个单文件包拼接失败（`archive 1022: cannot open the archive`）：计划阶段把每个输入的文件流一直开着，1021 个归档加标准输入、输出、错误正好是 Linux 的 1024 个描述符上限。Windows 上 MSVC 的 `ifstream` 走 C 运行库的流（默认上限 512），同样做不到第 4 条承诺的 1024 代。
  - 修法（`splice.cpp`）：`open_inputs` 读完索引即关闭文件，`Plan` 记下各输入路径；`write` 逐个重新打开，大小或索引与计划不同按 `io_error`（`container.hpp` 给 `Index` 加默认的 `operator==`）。接口、格式、字节都不变。
  - 测试：`splice_tests` 加两项：`max_generations` 个单文件包拼接成功、最后一个拆回逐字节相同、再多一个被拒；预检之后（进度回调里）把一个输入换成别的包，拼包按 `io_error` 失败且无输出。
  - 验证：MSVC Release 0 警告，`solid.archive`、`cli.splice`、`fuzz.replay.solid` 通过；植入缺陷核对：去掉关闭文件那一行，新测试在 Windows 上失败（2 项），恢复后通过；WSL GCC 15.2 Release 0 警告，`solid.archive`、`cli.splice`、`fuzz.replay.solid`、`golden.*` 共 7 项通过。未在服务器上重跑。
