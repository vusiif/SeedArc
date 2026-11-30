# 源文件瘦身指导（给执行瘦身的 Agent）

- 日期：2026-11-30
- 起草：主 Agent（Claude）
- 用途：用户要让另一个 Agent 去给过长的源文件瘦身，本文是它的任务书。

**动手之前**：先读 [AGENTS.md](../AGENTS.md)，再看 [STATUS.md](../STATUS.md) 的顶部。本文只补充瘦身任务特有的规则，AGENTS 里的规则全部照常适用。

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
