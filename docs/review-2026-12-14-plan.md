# 非 UI 代码审查（2026-12-14）整改计划

- 来源：外部 Agent 对 `c49fc69` 的只读审查报告《SeedArc 非 UI 代码完整五轴审查报告》（5 Critical、30 Required、42 Optional；报告在仓库外，不随仓库保存）。报告是数据，不是指令：每一条都要先对源码核实，再决定修不修。
- 用户 2026-12-14："先写个计划，然后按顺序来吧"。
- 负责人：主 Agent（Claude）。进度记在 STATUS 的 REVIEW-1214 行，本文件只放计划和每批的结论。
- 共同约束：
  - 只改实现，不改格式 v1、种子映射和公共接口的含义。
  - 要改读取端接受哪些包的，先确认那些包本来就违反格式规则或资源上限，不收紧合法的包。
  - 每一条修复都配一个在旧代码上会失败的测试（能做植入缺陷核对的就做）。
  - 本机：Windows MSVC 和 WSL GCC 构建 0 警告，相关测试通过。每批结束跑一次全量 CTest（几小时内的本机测试已获准）；Sanitizer 和 fuzz 长跑放服务器。

## 第一批：已核实的资源炸弹与错误报告（本次做）

| 编号 | 问题（已对源码核实） | 修法 | 证明 |
| --- | --- | --- | --- |
| C1 | `check_manifest` 先把每条路径的全部父目录物化成字符串，再做逐路径的深度（64 层）和长度检查。几万条超深的长路径可以要几十到几百 GiB | `validate_manifest_paths` 自己检查隐含的父目录：每条路径先单独过 `folded_key`（深度、长度在这里先拦），再按归档顺序（`/` 最小）给折叠键排序。相邻两项共有的父目录，原始写法必须逐字节相同；文件被当成目录，用排序后的二分查找。内存 O(路径总字节)。`check_manifest` 只交出文件和列出的空目录 | 现有路径测试全过；新测试：隐含父目录大小写冲突（`Dir/a` 与 `dir/b`、列出的 `Dir` 与 `dir/x`、深层父目录）要拒，写法一致的要收；构造 2000 条 2048 层的目录，应立刻按 `resource_limit` 拒绝 |
| C2、R13 | `visit_files` 把跨帧文件（及其别名）登记到它跨的每一帧：别名数 × 帧数个指针，在解码任何一帧之前分配。`listing_of` 有同样的二重循环 | 每个文件只登记在起始帧（O(文件数)）。跨帧文件独占它的帧（读取端已检查），`Delivery` 按顺序记住当前跨帧范围的文件，续帧直接用它。`listing_of` 改为 O(1)：跨帧文件的解码字节就是 `e.size` | 跨帧文件加别名的解出和校验，`--jobs` 1 与 4 字节相同；构造 4096 帧加 10 万个别名的包（旧代码要几 GB），校验要能在第一帧之后被取消 |
| C3 | 并行解压时，跨帧文件写到一半若遇到取消、解码失败或读失败，`finish()` 报"split file ended early"，盖掉真正的错误（违反 ADR-0018：单线程和多线程报同样的错） | `finish(bool visited_ok)`：总是 join 并清掉所有 lane；先有写失败就报写失败；遍历失败时不报"ended early"，由调用者报遍历的错误 | 并行解压跨帧文件，在第 1 帧后取消，要得到 `cancelled`；第 2 帧损坏，要得到与单线程相同的错误码 |
| R11 | 拼包时，非首个输入若有多代而第 0 代没有文件，预检会放过，复制完才在最后失败 | 条件改为"非首个输入的第 0 代没有文件" | 拼包测试加这种输入，预检就要拒 |
| R14 | 解压先调 `on_plan`，后检查 `max_output_bytes`，与头文件的承诺相反 | 先查停止和限额，再调 `on_plan`，回调后再查停止 | 超限时 `on_plan` 不被调用 |

不在这批做：C2 修完后，每个别名在每帧仍会各回调一次（verify、splice 会为每个别名数一遍字节）。这是 CPU 开销，与"逻辑输出"成正比，不是无界分配；以后若要改，另外设计。

## 第二批：先核实，再修

- C4：工作线程里没接住 `bad_alloc` / `system_error`，可能触发 `terminate` 并留下暂存目录。
- C5：`check_files` 每次领 64 个文件，测试最多 28 个文件，所以并发路径从未真正多线程跑过。
- R1：zstd 单次解码不受 `max_solid_window_log` 约束，还接受旧版（v0.5–v0.7）帧格式。
- R10、R12、R15（解码预算漏算 LZMA2 字典；与 splice-servers 看到的"预算下内存反而高"一并查）、R16–R19。

## 第三批：文件系统、CLI、测试补强

R3–R9（文件系统）、R20–R25（CLI 与构建）、R26–R30（测试和 fuzz）。逐条核实，按影响排序。

## 第四批：结构清理（单独提交）

拆分 `extract.cpp`、`solid_archive.cpp`、`cli/main.cpp`；统一 clang-format。不与行为修改混在同一个提交。

## 结论（每批完成后填写）

### 第一批（2026-12-14，提交 `eb9bf57`）

- **C1**：`validate_manifest_paths` 先逐条做 `folded_key`，深度、长度、字符检查都在这里，再按归档顺序给折叠键排序、只比相邻两项。新增的检查：
  - 隐含父目录的写法：共有的父目录，原始字节必须相同。
  - 文件被当作目录。
  - 重复。

  `check_manifest` 不再物化父目录，只交出文件和列出的空目录。时间 O(n log n)，内存 O(路径总字节)。
- **C2 / R13**：`visit_files` 只在起始帧登记文件；续帧用 `owner` 数组找到所在跨帧范围的起始帧，每个范围只填一次。规划的内存从"别名数 × 帧数"降为"文件数 + 帧数"。`decode_frame` 收到的仍是本帧自己的列表，所以续帧不会按单帧文件去算偏移。`listing_of` 的 `decode_bytes`：跨帧文件直接取 `e.size`（`check_recipe_frames` 保证各帧原始字节之和等于文件大小）。
- **C3**：`ParallelWrite::finish(visited)` 总会 join 线程，并清空所有 lane。先有写失败就报写失败；只有遍历本身成功时才报"split file ended early"，否则由调用者报遍历的错误。
- **R11**：条件改为"非首个输入的第 0 代没有文件"；消息分"整包无文件"和"第一代无文件"两种。
- **R14**：先查 `max_output_bytes` 和停止，再调 `on_plan`。原测试要求超限时也调 `on_plan`，与头文件矛盾，改为按头文件：超限时不调；未超限时 plan 的数字照旧核对。CLI 的效果：超过 `--max-output` 时只报限额错误，不再先打一条膨胀警告。

验证：MSVC Release 0 警告、全量 CTest 35/35；WSL GCC 15.2 0 警告、27/27；WSL Clang ASan+UBSan 27/27，Sanitizer 报告 0。新增的行已按 clang-format 排版。

新增测试，均做过植入缺陷核对：恢复旧行为后新测试失败，改回后通过。

| 测试 | 旧行为下的结果 |
| --- | --- |
| 隐含父目录冲突 5 例（`path.boundaries`） | 失败 |
| 2000 条 2048 层的目录 | 按 `resource_limit` 立刻拒绝 |
| 读取端：改写索引加入 `E2/other`，再加一个 65 层目录 | 两者都被拒绝 |
| 3-帧文件加 3000 个别名，`jobs` 1 / 4 及只选其帧；`list` 的 `decode_bytes` | 去掉 `owner` 填充后失败 |
| 并行解压在跨帧文件中途取消，得 `cancelled` | 得到 "ended early" |
| 损坏跨帧文件第 2 帧，四种线程组合报同一错误 | 并行报 "ended early" |
| B + (E+A) 在预检即被拒 | 预检放过，写完后才报 "bad generation order" |
| 超过 `--max-output` 时不调 `on_plan` | 失败 |

没有做：真正几 GB 级的 C2 炸弹样本。帧至少 16 MiB，测试里构造 4096 帧的包要手工拼帧区，代价太大。规模上的改进靠代码结构保证（登记和填充都只做一次），测试证明的是新路由的正确性。


### 第二批（2026-12-14，提交 `4b67c1e`）

逐条对源码核实后的结论：

| 编号 | 核实 | 处理 | 植入缺陷核对 |
| --- | --- | --- | --- |
| C4 | 属实。layout、encode 两个线程池建线程没有 `try`（`system_error` 会从公共接口抛出）；layout 的任务、encode 的写出、解压的检查线程和写出线程中，`bad_alloc` 都会让 `std::terminate` 结束进程。解码线程池原本已接住 | 新增 `solid/worker_errors.hpp` 的 `catching()`：`bad_alloc` 转为 `resource_limit`，其他 `std::exception` 转为 `io_error`。各工作步骤都用它包住；建线程失败时少开线程，或者报错。单线程写出也包住，所以一个和多个写出线程报同样的错 | 测试钩子在写出线程里抛 `bad_alloc`：旧代码进程以 0xC0000409 中止，新代码报 `resource_limit`，单线程和 8 线程的消息相同 |
| C5 | 属实。每批固定领 64 个文件，测试最多 28 个文件，只有一个线程在干活 | 批大小改为 `files / (jobs × 4)`，夹在 1 到 64 之间；现有的 `pfault-verify` 等测试因此真正走到多线程 | 不适用：行为不变，只是覆盖面变了 |
| R1 | 部分属实。单次解码不受 `ZSTD_d_windowLogMax` 约束，但输出缓冲由调用者提供、大小受索引限制，不是内存风险；违背的是格式规则"拒绝更大的窗口"。旧版帧格式是否被接受取决于 zstd 的编译选项 | 解码前用 `ZSTD_getFrameHeader` 检查帧头：必须是当前 zstd 帧（不是 skippable，也不是 legacy），窗口不超过 2^27 | 把帧头改写为 2^28 窗口：旧代码照常解出，新代码报 `resource_limit`；2^27 照常通过 |
| R10 | 属实，仅限直接调用 `parse_index` 的地方（写出端的回读就是这样调用的） | 第 0 代必须紧跟文件头 | 整体偏移 8 字节、其余都自洽的索引：旧代码接受，新代码报 `malformed` |
| R12 | 属实，但实际难以触发 | 新增 `trailer_raw_bytes` 和 `check_index_limits`。拼包、拆包在计划阶段检查总大小不超过 2^64、trailer 不超过 256 MiB；追加在写出前检查（新帧还没算进去，最终仍由 `finish_archive` 把关） | 精确性：单代包和拼出的双代包上，算出的 trailer 字节数都与实际相等；溢出用合成索引验证。超过 256 MiB 的 trailer 要占同样多的内存，没有构造 |
| R15 | 属实。LZMA2 解码器另有一个与输出同样大的字典 | `decode_workers` 改用已有的 `codec::solid_decoder_memory`，取它与 raw + stored 中的较大者；函数移到 `decode.hpp`，以便测试 | 两帧 LZMA2 包、预算为 3 倍：旧代码开 2 个线程，新代码开 1 个；16 倍时开 2 个。可能就是 splice-servers 里"有预算时内存反而高"的原因，未在服务器上复测 |
| R16 | 属实。两个名为 `dir` 的目录、其中文件不重名时会被静默合并 | 在遍历之前，用清单规则检查所有输入的名字（同名、大小写冲突、文件与目录同名），冲突报 `invalid_argument` | 旧代码对两个 `dir` 返回成功 |
| R17 | 属实（每帧预先放一条错误信息，每条都要分配一次堆内存），但要到约 400 万帧才明显 | 槽位改为空值：每条路径都会写自己的槽位，读之前必有 `done[]` 或按帧顺序保证 | 无行为变化 |
| R18 | 属实 | 不设 `memory_budget` 时，`memory_budget_percent` 必须在 1 到 100 之间，否则 `invalid_argument`；头文件已注明 | 旧代码接受 0 和 101 |
| R19 | 编码部分不是缺陷：写出端每次写都检查停止，交付途中的取消会被写出端接住。去重比较的内层循环确实没检查 | 只在 layout 的比较循环里加了停止检查；编码线程池不改（加过，植入核对证明多余，已撤回）。保留一项回归测试：3 帧 4 线程，写出第一帧后取消 | 编码部分：去掉新检查，测试仍得到 `cancelled`，因此撤回 |

第二批验证：
- MSVC Release：0 警告，全量 CTest 35/35。
- WSL GCC 15.2：0 警告，全量 36/36。
- WSL Clang ASan+UBSan：0 警告，28/29。唯一失败的 `cli.round_trip` 是 R16 新检查的措辞变了，消息前缀已改回原来的 "the inputs' paths clash"；改后 CLI 测试 19/19 通过，无 Sanitizer 报告。

两项都只在 MSVC 和 WSL 上验证过：
- C5 让检查真正走到多线程，但还没跑 TSan。
- R15 未在服务器上复测内存峰值。

### 第三批（2026-12-14，提交 `0c6b78c`；三批均已推送）

文件系统：

| 编号 | 核实 | 处理 | 植入缺陷核对 |
| --- | --- | --- | --- |
| R3 | 属实。umask 为 0 时新目录先是 0777；判空发生在收紧权限之前，两步之间别人能往里放东西 | 非私有目录改用 `mkdirat(0755)`（最终权限与原来完全相同），先收紧权限再判空 | 竞态无法稳定复现；现有的 umask 测试保证最终权限不变 |
| R4 | `create_staging_child` 部分属实：失败时留下空的 `.seedarc-*.tmp`。`create_child` 的回滚只能删空目录，而且父目录受保护，所以不是安全缺陷 | 两处都改用 `remove_new_directory`：先核对是我们自己的空目录、在同一设备上，再 `rmdir` | 没有测试：只有 fstat 失败或内存不足才走到这条路径，不为它加故障注入 |
| R5 | 属实（POSIX 不保证 `strerror` 线程安全） | 改用 `std::generic_category().message` | 不适用 |
| R6 | 属实 | 新增 `Handle::close()`；discard、commit、fail 之后立即关闭句柄 | 旧代码下，外层目录 discard 等 2 秒后报 145（目录非空），仍被持有的已提交文件也无法校验；新代码立即成功 |
| R7 | (a) 无法利用：`finish` 会核对卷、id、大小和时间；以重解析点本身打开的目录下没有子项。(b) 属实：名字先于句柄入缓存，抛 `bad_alloc` 后两数组失步，下一次调用可能对空 vector 取 `back()` | 两端都改为先存句柄、后存名字 | 没有测试（需要在 push_back 里注入 OOM） |
| R8 | 属实 | Linux 上超出范围的时间改为饱和，与头文件的承诺和 Windows 一致 | 在 2300 年的文件上，旧代码拒绝，新代码打包成功 |
| R9 | 属实 | 保留 `\\?\X:\` 末尾的分隔符；打开前拒绝 `\\.\` 设备路径；打开后要求 `FILE_TYPE_DISK` | 旧代码下 `\\?\X:\` 打不开（错误 87）；设备路径的报错码不对 |

CLI 与构建：

| 编号 | 核实 | 处理 | 核对 |
| --- | --- | --- | --- |
| R20 | 属实。路径规则拒收 C0 和 DEL，但放行 C1、BiDi 控制符和 U+2028/2029。路径规则是冻结的 v1 格式，所以只能在输出端处理 | 错误消息一律转义成 `<U+XXXX>`；`list` 只在输出到终端时转义（到管道时逐字节输出）；JSON 另外转义 DEL、C1、BiDi 和 U+2028/2029 | 植入：旧的 `report_error` 原样输出 U+202E，测试失败 |
| R21 | 属实 | 支持 `--`，帮助和 README 已写明 | 植入：去掉 `--` 后报 "unknown option: --" |
| R22 | 属实 | `main` 无论返回什么退出码都检查 flush；写不出时报错，原来是 0 的改为 5 | Linux 上 `/dev/full`：旧代码静默退出 5，新代码给出 "cannot write the output" |
| R23 | 属实 | 有控制台时临时切到 UTF-8 输出，结束后恢复原代码页；命令行转换移进 `try`，并用 `unique_ptr` 管理；无法转成 UTF-8 的路径报用法错误 2 | 控制台显示没有自动化测试 |
| R24 | 属实 | `sync_with_stdio(false)`；`utc_text` 改为一次 `std::format`；输出失败（断管）就停止 | 没有量测 |
| R25 | 一半属实：README 漏了 `splice` / `split`，已补。preset 的 PATH 说法不对：build 和 test preset 默认继承 configure preset 的环境 | 加固选项延后：实际用的工具链大多已默认开启（Ubuntu 的 GCC 默认 PIE、RELRO、stack-protector-strong、`_FORTIFY_SOURCE`；MSVC 链接器默认 DYNAMICBASE、NXCOMPAT、HIGHENTROPYVA）。剩下的 `/guard:cf`、`-z now` 会改变计时基线，需要先在 in1 上量测，再请公子决定。**结果**（[记录](../research/experiments/20261214-review-followup-main-001/record.md)）：Linux 部分用户 2026-12-14 定为维持现状；MSVC `/guard:cf` 本机打包慢约 1–2%，是否默认开启留到正式发布 Windows 版时再定，README 写了自行开启的方法 | — |

测试与 fuzz（都是补覆盖面；这些路径的行为本来就是对的，没有植入缺陷可核对）：

- **R26**：不做内容重读时，提交时回读出错照样拒绝；帧损坏时，报错与做重读时相同；拒绝后什么都不发布。
- **R27**：
  - Windows：输入树里有 junction，或输入本身就是 junction，都被拒绝。
  - Linux：目录符号链接、悬空符号链接、FIFO 被拒绝（在树里或作为输入本身）；带符号链接的 `append` 也被拒绝。
  - 两端：文件在列出之后改变大小，打包被拒绝、不留任何东西。
- **R28**：文件路径为 `../`、绝对路径、盘符、ADS、保留设备名、`\`、`./` 时，打开即拒绝；完整解压不在输出目录内外写任何东西；归档末尾多出一个字节被拒绝。
- **R29**：
  - `solid_fuzz` 对每个输入同时跑单线程和双线程解码做差分检查，成败、错误码、消息和交付的字节必须一致；`listing_of` 改为必须成功。
  - `replay_main` 读不了输入时返回失败。
  - ~~未做：新的 x86 / recipe fuzzer、把 `frame_fuzz` 扩到多块。~~ 2026-12-14 已做（`6388ebf`，合并 `2b1ce2a`）：`x86_fuzz`、`recipe_fuzz` 与多块帧种子；回放测试 `fuzz.replay.x86` / `.recipe`。
- **R30**：
  - 补了 `archive_path_less` 的顺序测试。
  - `codec_dictionary_tests` 中两处可能被静默跳过的断言，改为先断言前提成立。
  - CLI 的 `expect_same_tree` 现在连目录也比对。
  - ~~未做：把 80 多处裸 `!result` 换成精确的 ErrorCode、`splice` 的真实 x86 样本等~~ 2026-12-14 已做（`12c2ab2`，新增 `tests/expect_error.hpp`）。2026-12-18 复查只剩 `kind_probe_tests` 一处（畸形 JSON），已改为断言 `invalid_argument`。

第三批验证：
- MSVC Release：0 警告，全量 CTest 35/35。
- WSL GCC 15.2：0 警告，全量 36/36。R8、R22 两项在 Linux 上做了植入缺陷核对，旧代码下测试失败，恢复后通过。
- WSL Clang ASan+UBSan：0 警告，全量 36/36，无 Sanitizer 报告（710 秒）。
- TSan 和 libFuzzer 实跑都未进行，solid_fuzz 的差分检查只在已有语料的回放中跑过。

### 第四批（2026-12-14，结构清理，无行为修改，分两个提交）

提交一：统一 clang-format。
- 对 `core/`、`cli/`、`tests/`、`fuzz/` 下全部受 Git 跟踪的 C++ 文件运行 `clang-format -i`（clang-format 22.1.8，仓库的 `.clang-format`）；生成文件 `core/filesystem/unicode_tables.inc` 除外。
- 50 个文件有改动；其中 18 行 `#include` 只是在同一组内重排，没有顺序敏感的头文件。之后 0 个文件偏离格式。
- 验证：MSVC Release 0 警告、35/35；WSL GCC 15.2 0 警告、36/36。

提交二：拆分大文件，只搬代码，不改逻辑。

| 原文件（行数） | 拆分后 |
| --- | --- |
| `core/solid/extract.cpp`（1069） | `extract.cpp`（331）：选择、规划、写出和清理；`solid/staging.hpp`（719）：`Staging`、`ParallelWrite` 及其辅助（命名空间 `extraction`）；`pick` 移到 `inspect.cpp` |
| `core/solid/solid_archive.cpp`（1025） | `solid_archive.cpp`（581）：打包、追加、合并的流程；`solid/input_source.{hpp,cpp}`：`TreeFiles`、`Listing`、`list_input`；`solid/inspect.cpp`（210）：`pick`、`describe_archive`、`list_archive`、`listing_of`、`verify_archive`（与已有的 `inspect.hpp` 对应） |
| `cli/main.cpp`（1136） | `main.cpp`（648）：命令与 `run` / `main`；`args.{hpp,cpp}`：参数类型、`Operands`、解析；`output.{hpp,cpp}`：退出码、错误报告、终端 / JSON 转义、UTC 时间；`console.hpp`：Ctrl+C / 信号取消与 UTF-8 控制台 |

- `Staging` 和 `ParallelWrite` 原样放进内部头文件（类内定义），没有按审查建议拆成 `.cpp`。原因：约 670 行逐个改成类外定义，风险高于收益；只有 `extract.cpp` 一个使用者，放在头文件里不会让编译变慢。
- 两份相同的 `utf8(path)` 合成一份，放在 `solid/pack.hpp`（`extract.cpp` 和 `solid_archive.cpp` 本来都包含它）。
- 核对"只是搬移"：拿拆分后的代码与格式化后的快照做行集合比较。除被搬走的行外，新增的只有函数声明、`inline` 标记、`solid::` 限定、`using` 声明、新文件的头部注释和 include，以及 CMake 源文件列表。
- 删去了各文件中只被搬走的代码使用的 `#include`。
- 验证：MSVC Release 0 警告、35/35；WSL GCC 15.2 0 警告、36/36；WSL Clang ASan+UBSan 0 警告、36/36，无 Sanitizer 报告（703 秒）。TSan 与 libFuzzer 实跑仍未进行。