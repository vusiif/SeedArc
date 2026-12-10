# 源文件瘦身指导（给执行瘦身的 Agent）

- 日期：2026-11-30
- 起草：主 Agent（Claude）
- 用途：用户要让另一个 Agent 去给过长的源文件瘦身，本文是它的任务书。

**动手之前**：先读 [AGENTS.md](../AGENTS.md)，再看 [STATUS.md](../STATUS.md) 的顶部。本文只补充瘦身任务特有的规则，AGENTS 里的规则全部照常适用。

> **第一轮**（§1–§7，`append4_study.cpp`）已于 2026-11-30 完成（REF-001，见 STATUS）。**第二轮计划**（2026-12-08，未开始）见文末 [§8](#8-第二轮2026-12-08-定计划未开始)。§0 和 §3.3 的原则在第二轮照样适用。

## 0. 一句话

**只搬家，不装修。** 把大文件里成段的代码原样剪切到新文件里，别的一个字都不改。不改名字，不改逻辑，不改格式，不加抽象。每一步都必须能证明"程序行为完全没变"。

## 1. 目标和优先级

用 `git ls-files` 统计，2026-11-30 时的行数：

| 顺序 | 文件 | 行数 | 做法 |
| --- | --- | --- | --- |
| **1** | `research/tools/append4_study.cpp` | 4 448 | 按 §3 拆成若干片段，**本任务的主体** |
| 2 | `research/tools/recipe_commands.hpp` | 420 | 可以不动；如果要拆，按命令拆成两份 |
| 3 | `tests/store_archive_tests.cpp` | 918 | 可选：按测试主题拆成两三个文件，见 §6 |
| — | 其他 | <800 | 不动 |

**不许碰的**：

- `research/experiments/**`：实验存档里的源码副本是证据，必须保持原样。上表里那些 734 行的 `store_archive.cpp` 副本都属于这一类。
- `third_party/**`：第三方源码，按 [third_party/README.md](../third_party/README.md) 管理。
- `research/tools/g5_study.cpp`：用户明确规定不得修改。
- `core/filesystem/safe_output.cpp`、`safe_output_posix.cpp`：解压安全边界。拆它需要安全审查，不在本任务范围内。
- `docs/users_idea/**`：用户原稿。
- `research/local/**`、`.in-tasks/`、`.sandbox-test/`、`docs/debug.log`：不入库的文件。

## 2. 先弄懂 `append4_study.cpp` 的结构

- 它是**一个编译单元**。整个文件的主体都在一个匿名命名空间 `namespace { … }` 里，从 `namespace {`（约第 53 行）开始。
- 已经有 9 个"片段"文件，例如 `bounded_solid.hpp`、`stream_pack.hpp`、`recipe_commands.hpp`、`cut_probe.hpp`。它们在文件末尾附近（约第 4209–4216 行）被 `#include` 进**匿名命名空间内部**。
  - 片段没有 include 保护，也不包含标准库头文件；它们用到的头文件都在 `append4_study.cpp` 的顶部统一包含。
  - 片段的第一行写许可证，第二行是一句说明，例如 `// Private command helpers, included inside append4_study.cpp's anonymous namespace.`
- **CMake 只编译 `append4_study.cpp`**，片段不单独编译，所以新增片段**不需要改 CMake**。
- **fuzz 目标** `append4_fuzz.cpp` 先定义 `SEEDARC_APPEND4_NO_MAIN` 和两个上限宏，再 `#include "append4_study.cpp"`。所以：
  - 片段必须放在 `research/tools/`，与 `append4_study.cpp` 同一个目录，用 `#include "名字.hpp"` 引用；
  - `#define SEEDARC_APPEND4_MAX_FRAME_RAW`（约第 125 行）这类宏，以及所有 `#ifdef SEEDARC_APPEND4_*`，**留在主文件原处**，不要搬进片段。
- 文件里已经用 `// ---- 标题 ----` 分好了节，这就是天然的切割线：

| 约行号 | 节 |
| --- | --- |
| 181–559 | header、container model、records |
| 560–777 | scanning the records |
| 778–1269 | trailer，以及 `parse_index`、`parse` |
| 1270–1468 | decoding |
| 1469–1591 | recovery |
| 1592–2401 | encoding and layout（最大，约 800 行） |
| 2402–2471 | reporting |
| 2472–2808 | volumes |
| 2809–3359 | plan search |
| 3360–4198 | commands，含 selftest |
| 4199– | 参数解析与 `main` |

动手时以文件里实际的 `// ----` 标记为准，行号只是参考。

## 3. `append4_study.cpp` 的拆法

### 3.1 推荐的片段（按顺序做，每一步一个提交）

| 步 | 新片段 | 搬入的节 |
| --- | --- | --- |
| A | `append4_volumes.hpp` | volumes（2472–2808） |
| B | `append4_plan_search.hpp` | plan search（2809–3359） |
| C | `append4_encode.hpp` | encoding and layout（1592–2401） |
| D | `append4_container.hpp` | header、model、records、scanning、trailer、parse（181–1269） |
| E | `append4_decode.hpp` | decoding 和 recovery（1270–1591） |
| F | `append4_commands.hpp` | commands 和 selftest（3360–4198） |

做完以后，主文件只剩：文件开头的长注释、`#include`、`usage`、几个小工具函数、宏、片段的 `#include` 列表、参数解析和 `main`。预计 600–900 行。

先做 A、B：这两节和其他代码耦合最少，适合用来熟悉流程。

### 3.2 每一步怎么做

0. **开工前，工作区必须是干净的**：`git status --short` 里只能剩 `.in-tasks/`、`.sandbox-test/`、`docs/debug.log`。上一步要么已经提交，要么已经撤销。否则 §4.1 的核对会把别的改动也算进去。
1. 从主文件里**剪切一整节**：从它的 `// ---- 标题 ----` 一行开始，到下一个 `// ----` 之前为止。
2. 新建片段文件，开头写两行注释：
   ```cpp
   // SPDX-License-Identifier: GPL-3.0-or-later
   // <节名>, included inside append4_study.cpp's anonymous namespace (moved verbatim, <任务ID>).
   ```
   然后**原样粘贴**剪下来的内容。不加 include 保护，不加任何 `#include`。
3. 在主文件里，被剪掉的位置写一行 `#include "append4_xxx.hpp"`。
   - **必须放在原来那一节所在的位置**，不能挪到文件末尾的片段列表里。后面的代码依赖前面的定义，位置变了就可能编译不过，或者重载解析结果改变。
4. 换行符和编码与原文件一致：UTF-8 无 BOM，仓库里是 LF（`.gitattributes` 的 `text=auto`）。在 Windows 上建议用文件写入工具，不要用 PowerShell 的 `Set-Content` 去拼代码。

### 3.3 不许做的事

- 不改任何标识符、签名、注释内容和语句顺序，不删"看起来没用"的代码。
- **不跑 clang-format**，也不做任何重新排版。搬家和重排混在一起就没法审查了。格式问题以后单独做一个提交。
- 不把片段改成独立编译的 `.cpp` 加头文件。那样会改变链接方式，匿名命名空间里的东西也就不再共享，属于真正的重构，不在本任务范围内。
- 不修 IDE 提示的风格问题，例如"可以 constexpr"、"可移入内层作用域"、"可能未使用的 #include"。那些 include 大多是给片段用的，删了会编译失败。
- 不改测试、CMake、脚本和文档里的任何行为。只在 STATUS 里记录。

## 4. 每一步的验证（全部通过才算完成这一步）

### 4.1 搬家核对：证明只是挪了位置

在 scratchpad 里保存下面这个脚本，每一步做完都运行一次：

```python
# move_check.py: the diff against HEAD may only move lines; it may add only the fragment header
# comments and #include lines. Usage: python -I move_check.py
import collections, re, subprocess, sys
diff = subprocess.run(['git', 'diff', '-U0', '--no-color', 'HEAD', '--', 'research/tools'],
                      capture_output=True, text=True, encoding='utf-8', check=True).stdout
new_files = set(subprocess.run(['git', 'ls-files', '--others', '--exclude-standard', 'research/tools'],
                               capture_output=True, text=True, check=True).stdout.split())
removed, added = collections.Counter(), collections.Counter()
for line in diff.splitlines():
    if line.startswith('---') or line.startswith('+++'):
        continue
    if line.startswith('-'):
        removed[line[1:].rstrip('\r')] += 1
    elif line.startswith('+'):
        added[line[1:].rstrip('\r')] += 1
for f in new_files:
    for line in open(f, encoding='utf-8').read().splitlines():
        added[line] += 1
allowed = re.compile(r'^(#include "append4_\w+\.hpp"|// SPDX-License-Identifier: .*|// .*included inside append4_study\.cpp.*)$')
extra = {k: v for k, v in (added - removed).items() if not allowed.match(k)}
lost = dict(removed - added)
print('lines moved:', sum(removed.values()), '| unexplained added:', len(extra), '| lost:', len(lost))
for k in list(extra)[:20]: print('  + ' + k)
for k in list(lost)[:20]: print('  - ' + k)
sys.exit(1 if extra or lost else 0)
```

- 结果必须是 `unexplained added: 0 | lost: 0`，退出码 0。
- 新片段必须是未跟踪的文件，所以**核对之前不要 `git add` 它们**。如果已经 add 了，就改用 `git diff -U0 --cached` 的版本。

### 4.2 构建和测试（Windows 本机，必做）

```powershell
$env:VCPKG_ROOT = "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/vcpkg"
cmake --build build/msvc-sdk --config Release --parallel
ctest --test-dir build/msvc-sdk -C Release --output-on-failure --parallel 4
```

- 构建要 **0 warning**，CTest 要**全部通过**（当前是 52 项，`research.solid_recipe` 约 8 分钟）。
- `build/msvc-sdk` 不存在时，先按 [HANDOFF.md](../HANDOFF.md) §6 配置；要打开研究工具（`-DSEEDARC_BUILD_RESEARCH_TOOLS=ON`）。
- 运行时间按全局的软超时规则处理：超过预计时间只提醒，不当作失败。

### 4.3 行为没变的额外证据（必做）

1. **用法文本逐字节相同**：动手前先把用法文本存下来，每一步之后再比一次：
   ```powershell
   & build/msvc-sdk/research/tools/Release/seedarc_append4_study.exe 2> usage-before.txt
   ```
2. **写出的字节相同**：
   ```powershell
   python -I -B research/experiments/20261129-dev058-verify-main-001/sdk_cross.py `
     build/msvc-sdk/research/tools/Release/seedarc_append4_study.exe research/tools <空的新目录> out.json
   ```
   `out.json` 必须与同目录的 `msvc-reference.json` 完全相同。CTest 里的 `research.bounded_solid` 也会核对写包哈希。

### 4.4 Linux（能用 WSL 时做，不能时交给协调者）

- GCC Release 和 clang ASan+UBSan 各跑一次全量 CTest，做法见 HANDOFF §6。片段在 GCC 上也必须 0 warning。
- 没有条件时，在 STATUS 里写明"Linux 未验证"，**不能写成"已通过"**。

## 5. 记录与提交

- 开始前在 STATUS 里登记一个任务 ID（例如 `REF-001`），写明负责人、写入范围（`research/tools/append4_study.cpp` 和新片段）、状态，按 AGENTS §9 的格式。
- 每一步写清：搬了哪一节，主文件从多少行变成多少行，以及 §4 每一项的实际结果。
- **只在用户要求时提交或推送**。每一步一个提交，提交信息示例：
  ```text
  refactor(research): move append4_study volumes into append4_volumes.hpp (REF-001 A)

  Verbatim move; no code change. move_check: 0 unexplained / 0 lost.
  MSVC Release 0 warnings, CTest 52/52; usage text and sdk_cross hashes identical.
  ```
- 提交内容里**不能有服务器 IP 和本机用户路径**。

## 6. 可选：`tests/store_archive_tests.cpp`

- 只有在 `append4_study.cpp` 全部完成之后才做。
- 做法：按 `TEST`/用例分组的主题，拆成两三个新的测试源文件。这需要在 `tests/CMakeLists.txt` 里登记新文件，测试名必须保持不变。
- 先看这个测试目标是怎么被注册和运行的，确认拆完以后 CTest 的项目数和名字都不变。
- 共用的辅助代码放进已有的 `tests/test_fixture.hpp`，不要另造新的框架。
- 拿不准就停下来问，不要硬做。

## 7. 什么时候停下来问

- 搬完之后编译不过，而且原因不是"`#include` 放错了位置"。
- `move_check` 报出无法解释的差异。
- 任何测试失败，或者字节核对不一致。
- 想要改名、改签名、合并重复代码，或者引入新的抽象。这些都超出了本任务的范围。

遇到这些情况：先撤销这一步（`git checkout -- research/tools/append4_study.cpp`，再删掉新建的片段），然后在 STATUS 里写明现象，等协调者或用户决定。**不得使用 `git reset --hard` 或 `git clean`**（AGENTS §7）。

## 8. 第二轮（2026-12-08 定计划，未开始）

用户 2026-12-08："就是代码源文件，先定个计划吧，之后肯定是要拆分的"。本节是计划，还没有动任何代码。

### 8.1 现状与门槛

行数按换行符计（2026-12-08，工作区，含未提交的 tier-fix 改动；`research/experiments/**` 和 `third_party/**` 不计）。统计命令：

```powershell
git ls-files -- '*.cpp' '*.hpp' '*.h' '*.py' '*.cmake' | Where-Object { $_ -notlike 'third_party/*' -and $_ -notlike 'research/experiments/*' } | ForEach-Object { [pscustomobject]@{ Lines = ([IO.File]::ReadAllText((Resolve-Path $_)) -split "`n").Count - 1; File = $_ } } | Where-Object Lines -ge 500 | Sort-Object Lines -Descending
```

注意：`Measure-Object -Line` 不数空行，会少算约 5%，不要用它。

门槛：

- **超过 800 行**：要拆。
- **600–800 行**：观察。下一次要往里加较多代码，会超过 800 行时，先单独提交一次拆分，再加功能。
- **拆完的目标**：每个文件大约 600 行以内。按已有的主题和节来切，不为凑行数硬切。

| 行数 | 文件 | 本轮处理 |
| ---: | --- | --- |
| 1250 | `tests/solid_tests.cpp` | **S1**，先做 |
| 1245 | `core/filesystem/safe_output.cpp` | **S2**，冻结验收之后 |
| 1000 | `core/filesystem/safe_output_posix.cpp` | **S2**，与上一个一起做 |
| 1179 | `research/tools/g5_study.cpp` | 不动（用户规定不得修改，§1） |
| 1090 / 857 / 840 | `research/tools/append4_{container,encode,commands}.hpp` | **S3**，可选 |
| 786 | `research/tools/check_solid_recipe.cmake` | 不动：CMake 检查脚本，内容是一长串用例，拆开没有好处 |
| 782 / 655 / 643 / 625 | `core/solid/{solid_archive,container,extract}.cpp`、`cli/main.cpp` | 观察 |
| 607 / 607 / 592 / 569 / 524 | `tests/safe_output_posix_tests.cpp`、`research/tools/append4_study.cpp`、`core/filesystem/input_tree.cpp`、`research/tools/append4_plan_search.hpp`、`core/filesystem/input_tree_posix.cpp` | 观察 |

### 8.2 顺序和时机

1. **S1：tier-fix-r1 提交之后马上做，在 holdout-r2 之前**。`solid_tests.cpp` 里现在还有未提交的 tier-fix 改动，必须先提交，工作区干净了才能做搬家核对（§3.2 第 0 步）。这一步风险低，只动测试。
2. **S2：v1 冻结验收（ADR-0017）之后，作为单独的任务**。这两个文件是解压的安全边界。拆它们要额外做一轮安全审查和全套验证，放在冻结之前会拖长冻结的关键路径；拆分本身不改格式，也不改行为，不影响冻结。冻结时 CLion 诊断查的是旧布局，S2 做完后只需对新文件补查一次。
3. **S3：可选**。只有当研究工具还要继续改的时候才做，按第一轮的方法（§3、§4）。

每一步登记一个任务 ID：REF-002（S1）、REF-003（S2）、REF-004（S3）。

### 8.3 S1：`tests/solid_tests.cpp`

**已完成（REF-002，2026-12-09，`17b910d`）**：一步完成，没有分 a、b、c 三小步，作为一个提交。验证 1–4 都已通过，第 5 项 CLion 诊断留到 v1 冻结时做。下文是当时的计划。

现在的结构（行号是参考，以实际为准）：

| 约行号 | 内容 | 约行数 |
| --- | --- | ---: |
| 1–127 | include、`failures` 计数、小工具（`pack_options`、`check`、`check_code`、`u8path`、`read_all`、`write_all`、`text`、`noise`、`blocks`） | 127 |
| 128–445 | 内存里的测试：recipe、tier、constraint、grouping、job、header | 318 |
| 446–544 | 目录树工具：`make_tree`、`snapshot`、`leftovers`（第 455 行起在 `#if defined(_WIN32) \|\| defined(__linux__)` 里） | 99 |
| 545–734 | `archive_tests` 和 CRC 工具 | 190 |
| 735–862 | `dedup_tests`、`deep_tests`、`file_times` | 128 |
| 863–1046 | `split_tests`、`merged` | 184 |
| 1047–1208 | `generation_tests` 及其后的读取端用例 | 162 |
| 1209–1250 | `main` | 42 |

拆成**同一个可执行文件 `seedarc_solid_tests` 的几个源文件**。CTest 名 `solid.archive`、它的参数和 TIMEOUT 都不变：

| 新文件 | 内容 | 约行数 |
| --- | --- | ---: |
| `tests/solid_test_support.hpp` | 小工具和目录树工具；各组测试函数的声明 | 250 |
| `tests/solid_tests.cpp` | 内存里的测试和 `main` | 400 |
| `tests/solid_archive_tests.cpp` | archive、dedup、deep | 330 |
| `tests/solid_format_tests.cpp` | split、generation 及读取端用例 | 350 |

这一步**不完全是原样搬家**。为了跨文件共用，下面几处必须改，也只允许改这几处：

- 共用的工具和测试函数从匿名命名空间移到具名命名空间 `solid_test`；
- `int failures` 改成头文件里的 `inline int failures`；
- 小工具在头文件里加 `inline`（`check_code` 本来就是模板）；
- 新文件的许可证行、说明注释和 `#include`；
- 平台条件：整个文件都在 `#if defined(_WIN32) || defined(__linux__)` 里，保持原来的守卫，不能放宽也不能收窄；
- `tests/CMakeLists.txt` 的 `add_executable` 加上新文件，并更新那里的注释。

分三小步做。每一步单独构建并通过，合成一个提交还是分三个提交由用户决定：

- a. 抽出 support 头文件；
- b. 搬出 split / generation；
- c. 搬出 archive / dedup / deep。

验证，全部通过才算完成：

1. 搬家核对：用 §4.1 的脚本，把路径改成 `tests`，并在允许的正则里加上上面列的那几类行。结果必须是 `unexplained added: 0 | lost: 0`。
2. 测试一个都不能少：拆分前后，`tests/solid_*` 里 `check(` 和 `check_code(` 的出现次数相同；每组测试函数在 `main` 里都只调用一次。
3. MSVC Release 0 警告，`solid.archive` 通过，输出 `solid archive tests passed`。
4. WSL GCC Release 0 警告，`solid.archive` 通过；Clang ASan + UBSan 跑一次 `solid.archive`。`inline` 变量和具名命名空间是新出现的链接方式，ASan 能查出 ODR 冲突。
5. CLion 查新文件和改过的文件（`errorsOnly=false`）。

### 8.4 S2：`safe_output.cpp` 和 `safe_output_posix.cpp`

**实际做法（REF-003，2026-12-11）与下面的原计划不同**：没有拆成独立编译的 `.cpp` 和私有头，而是用 §3 的片段法，原样剪成 6 个 `.inc` 片段，在原位置 `#include`：

| 片段 | 内容 | 行数 |
| --- | --- | ---: |
| `safe_output_nt_tools.inc` | NT 工具（匿名命名空间内，`using` 声明之后） | 263 |
| `safe_output_directory.inc` | `SafeOutputDirectory` 的方法（含非 Windows 的桩） | 515 |
| `safe_output_file.inc` | `SafeOutputFile` 的方法（含桩） | 186 |
| `safe_output_posix_tools.inc` | POSIX 工具 | 220 |
| `safe_output_posix_directory.inc` | `SafeOutputDirectory` 的方法 | 486 |
| `safe_output_posix_file.inc` | `SafeOutputFile` 的方法 | 155 |

主文件 `safe_output.cpp` 1 245 → 290 行，`safe_output_posix.cpp` 1 000 → 148 行。

改用片段法的理由：原计划要把匿名命名空间里的工具改成 `internal::nt` / `internal::posix` 下的外部链接函数，再在私有头里另写一份声明（`relative_open` 还有默认参数要挪进声明）。这些都不是"原样搬"，在安全边界上多了一层要人工审查的东西。片段法不改链接、不改任何标识符，并且可以机械地证明没有改动：把每个 `#include` 换回片段正文（去掉两行头注释），得到的文件与拆分前**逐字节相同**。代价是片段不能单独编译，IDE 对它们的检查弱一些。若以后真要独立编译单元，可以在此基础上再做。

下文是原计划，保留作记录。

这两个文件是解压写出的安全边界（AGENTS §2，[memory-safety.md](memory-safety.md)），第一轮没有碰。

现在的结构：

| 文件 | 约行号 | 内容 |
| --- | --- | --- |
| `safe_output.cpp`（在 `_WIN32 \|\| !__linux__` 下编译） | 33–146 | `internal` 里的共用部分：错误转换、对象 ID、卷 GUID 根判断 |
| | 149–420 | 匿名命名空间里的 NT 工具：`leaf`、`verify_object`、`require_absent`、`rename_in_place_no_replace`、临时名、暂存安全描述符等 |
| | 421–535 | `SafeOutputDirectory::Impl` 和 `SafeOutputFile::Impl` |
| | 537–1065 | `SafeOutputDirectory` 的方法。每个方法里都是 `#ifdef _WIN32` 实现，`#else` 是"不支持"的桩 |
| | 1066–1244 | `SafeOutputFile` 的方法，含 `commit` |
| `safe_output_posix.cpp`（只在 Linux 编译） | 31–254 | 匿名命名空间里的工具：`stat_fd`、`require_absent`、`require_kind`、`require_protected_parent`、`require_no_user_xattrs`、`list_names`、`link_temporary` 等 |
| | 255–363 | 两个 `Impl` |
| | 364–853 | `SafeOutputDirectory` 的方法 |
| | 854–1000 | `SafeOutputFile` 的方法 |

两个文件都沿同样的三道线切：私有工具、`Directory`、`File`。

| 新文件 | 内容 | 约行数 |
| --- | --- | ---: |
| `core/filesystem/safe_output_nt.hpp` | NT 工具的声明，两个 `Impl` 的定义（私有头，不进 `include/`） | 200 |
| `core/filesystem/safe_output_nt.cpp` | NT 工具的实现 | 300 |
| `core/filesystem/safe_output.cpp` | `internal` 共用部分和 `SafeOutputDirectory` | 680 |
| `core/filesystem/safe_output_file.cpp` | `SafeOutputFile` | 190 |
| `core/filesystem/safe_output_posix_detail.hpp` | POSIX 工具的声明和两个 `Impl` | 150 |
| `core/filesystem/safe_output_posix_detail.cpp` | POSIX 工具的实现 | 250 |
| `core/filesystem/safe_output_posix.cpp` | `SafeOutputDirectory` | 500 |
| `core/filesystem/safe_output_posix_file.cpp` | `SafeOutputFile` | 160 |

`safe_output.cpp` 拆完仍有约 680 行，在观察区里。真要再拆，就把 `require_exact_children` 和 `open_owned_child` 那一段单独拿出来。到时候看实际行数再定。

允许的改动，只有这几类：

- 工具函数从匿名命名空间移到 `internal::nt` 或 `internal::posix`。两边有同名函数（`leaf`、`require_absent`、`temporary_name`、`staged_changed`），用不同的命名空间隔开；
- `Impl` 的定义从 `.cpp` 挪到私有头文件；
- 新文件的头部注释和 `#include`；
- `core/CMakeLists.txt` 里登记新文件，各自放在原来的平台条件下面。Windows 文件放在第 5 行那一组，POSIX 文件放在第 12 行的 `target_sources`。

**函数体一个字都不改**，系统调用的顺序、标志和检查都原样保留。§4.1 的搬家核对必须证明这一点：多出来的行只能是命名空间、声明和 include。

验证比 S1 多，因为这里是安全边界：

1. 搬家核对 0 / 0。另外由人逐个审查新加的声明，确认签名和原定义一致，没有引入默认参数或隐式转换。
2. **Windows 本机（只有本机能跑）**：MSVC Release 0 警告，全量 CTest 通过，其中 `filesystem.safe_output` 和故障注入用例必须在列；再跑一次 MSVC ASan 下的 `filesystem.*` 和 `solid.archive`。
3. **Linux**：GCC Release 全量 CTest；Clang ASan + UBSan 和 TSan 下跑 `filesystem.*` 和 `solid.archive`；用 path fuzz 目标重放语料，再短跑一次。本机 WSL 能跑时在本机做，不能时交给 us2。
4. hk1 那条"非 Windows、非 Linux"的桩分支没有机器能编。用 `-U__linux__` 之类的办法硬编也不可靠，所以只做人工核对：桩的 `#else` 分支原样搬到了新文件里。
5. CLion 查所有新文件和改过的文件。
6. 记录里写明这是**纯布局重构**、安全行为不变的证据（上面 1–5 项），以及没覆盖到的部分（第 4 项）。

### 8.5 S3（可选）：研究工具的三个大片段

- `append4_container.hpp`（1090 行）可以按文件里已有的 `// ----` 节拆成两个片段：头部、记录、扫描为一个，trailer 和解析为一个。
- `append4_encode.hpp`（857 行）和 `append4_commands.hpp`（840 行）只略超门槛，可以不动。
- 方法完全照第一轮：原样搬进匿名命名空间里的片段，§4 的全部核对（用法文本、`sdk_cross` 哈希）。
- 只有在研究工具还要改的时候才做。如果它已经不再更新，就不必花这份功夫。

### 8.6 共同规则

- §0 和 §3.3 照旧：只搬家，不装修；不跑 clang-format；不顺手修风格提示；不改名，不改签名。
- 拆分提交里不能夹带功能改动，功能改动里也不能夹带拆分。
- 开工前在 STATUS 登记，写明任务 ID、写入范围和验收条件。只在用户要求时提交，提交信息参照 §5。
- 防止文件再长回去：每次阶段验收时，用 §8.1 的命令统计一次，把超过 800 行的文件记进 STATUS。不另写检查工具，因为一条命令就够了。
