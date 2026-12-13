# 服务器批次 2026-12-13（二）：映射修订 5 的 us2 Sanitizer 与 hk1 fuzz（rev5-servers）

- 日期：2026-12-13，约 09:46 UTC 起；主 Agent（Claude）。用户："可以在服务器上测试"；hk1 上传与运行另由用户确认（"Upload and run"）。
- 被测代码：`main` `fdd0591`（ADR-0019 映射修订 5，逐文件 x86 过滤，五档都用）。上次服务器全量（`c56790b`）之后还包括 `aa4a416`（解压前重读）和 `a3fa647`（切块研究开关），两者此前没有跑过 Sanitizer。
- 状态：us2 **完成，判定不通过**（1 项研究测试失败，已在本机修复，待重跑）；hk1 **完成，判定通过**（0 个崩溃、超时、内存超限产物，见下文"hk1：判定通过"）。

## 输入

| 文件 | 来源 | 字节 | SHA256 前缀 | 传输 |
| --- | --- | ---: | --- | --- |
| `source.zip`（us2） | `git archive fdd0591`（HANDOFF §6.4 的路径，关 autocrlf） | 2 764 227 | `bc9e1641a45f` | us2 任务 prepare，13.1 s |
| `hk1-pkg-fdd0591.tgz`（hk1） | WSL 里从干净的 `git archive fdd0591` 编出 | 8 265 273 | `b3b26f58f8ee` | 切成 4 块，rclone 8 路，6.5 s（1.27 MB/s），哈希核对通过 |

- `source.zip` 核对：1202 个条目，代码文件无 CRLF；`third_party/lzma-sdk`、`third_party/unicode-ucd` 和 `tests/golden/v1*` 与 `git cat-file blob` 逐字节相同。
- hk1 程序：Clang 21.1.8，RelWithDebInfo，libFuzzer + ASan + UBSan，`-static-libstdc++ -static-libgcc`，0 警告，所需 glibc 最高 2.38（hk1 是 2.39）。

  | 程序 | 字节 | SHA256 前缀 |
  | --- | ---: | --- |
  | `seedarc_fuzz_solid` | 18 210 408 | `32eb9a58273a` |
  | `seedarc_fuzz_frame` | 5 372 312 | `de1a16b25c1b` |

- 种子：solid 117 个，即 `fuzz/corpus/solid`（含新的 `core-v1-x86-filter.sarc`）加 `tests/golden/v1-bad` 里的全部 `.sarc`（含 4 个修订号用例和 `base.sarc`）；frame 26 个。
- 本机冒烟：两个目标各跑 5 s，退出码 0，没有产物。

## us2：`20261213T094615Z-17ff750f`

- 脚本 [us2_task.sh](us2_task.sh)：步骤与 [servers-1213](../20261213-servers-main-001/record.md) 相同，只换了源码和头注释。
  1. GCC 14 Release：0 警告，全量 CTest；
  2. Clang 20 ASan + UBSan：全部产品测试、golden、`research.core_identity`；
  3. Clang 20 TSan：`solid.archive`、`solid.many_files`、`filesystem.safe_output`，以及 4 个带 `--jobs` 的 CLI 用例。
- 独占，上限 6 h，磁盘 4 GiB。预计约 2 h。
- **判定**：三套构建 0 警告；三套 CTest 全部通过；Sanitizer 报告 0。

## hk1：`20261213T094823Z-80efd18c`

- 脚本 [hk1_task.sh](hk1_task.sh)：先 fuzz solid 21 600 s，再 fuzz frame 3 600 s，各自合并语料。改动都在 solid 读取端（修订 5 的 GEN 记录、逆过滤），frame 解码器没变，所以时间偏给 solid。
- 安全限额与以前相同，都是硬限制：每个输入 30 s、RSS 800 MB、单次分配 600 MB、输入 16 KiB。
- 独占，上限 10 h。预计约 7 h，17:00 UTC 左右结束，不跨 06:00 UTC 的自动升级窗口。
- **判定**：两个目标正常结束，崩溃、超时、内存超限产物共 0 个。

## 结果

### us2：判定不通过（一项研究测试）

- 2026-12-13 09:46:37–11:32:37 UTC（1.77 h），任务退出码 1。
- 结果取回：用户同意后（"Fetch them"）用任务客户端 `fetch` 取回，15 972 B，10.5 s，哈希核对通过，已记入传输日志。
- `received.sha256` 与上传的 `source.zip` 相同（`bc9e1641a45f…`）。
- 留在本目录的文件：[combined.log](results/us2/combined.log)、[release-ctest.log](results/us2/release-ctest.log)、[asan-ctest.log.gz](results/us2/asan-ctest.log.gz)、[tsan-ctest.log](results/us2/tsan-ctest.log)、[toolchain.txt](results/us2/toolchain.txt)、[received.sha256](results/us2/received.sha256)。完整的取回包和回执（含服务器地址）在 git 忽略的 `research/local/us2-task/rev5/fetch/`。

| 步骤 | 警告 | CTest | Sanitizer 报告 | 用时 |
| --- | ---: | --- | ---: | ---: |
| GCC 14 Release 全量 | 0 | 47/48，**`research.preference_tier` 失败** | — | 1 873 s |
| Clang 20 ASan + UBSan | 0 | 35/35 | 0 | 3 694 s |
| Clang 20 TSan | 0 | 7/7 | 0 | 426 s |

**失败原因**：
- `research.preference_tier` 用研究工具 `recipe-pack tier smallest` 打包。
- 研究工具从 libseedarc 取档位配方；`fdd0591` 以后配方都以 `/x86` 结尾，而研究容器按 ADR-0019 留在映射修订 4，不能写过滤配方，于是报 "bad solid recipe record"，退出码 1。
- 这是 `fdd0591` 带进来的测试回归，只在研究工具里，产品代码和归档格式不受影响。
- 本机为什么没发现：提交前本机 MSVC 只跑了 32 项（按名字选的一部分），这一项不在其中；这个构建实际有 47 项。那次的"32 项全过"不是全量，之前的报告没有说清楚。

**修复**（本机，未提交）：
- `research/tools/recipe_commands.hpp`：`recipe-pack tier` 用档位配方去掉 `/x86` 后打包，与 `research.core_identity` 第 3 节的做法一样；报告里多一个 `"x86_filter":"dropped"`。
- `research/tools/check_preference_tier.cmake`：检查报告里有这一项。锁定的配方文本本来就不带 `/x86`，不用改。
- 验证：MSVC Release 构建 0 警告；WSL GCC 15.2 构建 0 警告，该测试通过；**本机 MSVC 全量 47/47 通过**（`ctest -C Release --parallel 4`，496 s）。
- us2 上没有重跑。GCC 全量里其余 47 项都过了，这次修复只改了研究工具里的一个函数和它的测试。是否在 us2 上重跑，由用户决定。

### hk1：判定通过

- 2026-12-13 09:48:32–16:48:55 UTC（7.0 h），任务退出码 0。
- 结果取回：用户同意后（"Download it"）用任务客户端 `fetch` 取回，50 255 B，3.2 s，哈希核对通过，已记入传输日志。完整的取回包和回执（含服务器地址）在 git 忽略的 `research/local/hk1-task/rev5/fetch/`。
- `received.sha256`：上传的 `hk1-pkg.tgz` 核对通过。
- 留在本目录的文件：[fuzz-solid.log.gz](results/hk1/fuzz-solid.log.gz)、[fuzz-frame.log.gz](results/hk1/fuzz-frame.log.gz)、[merge-solid.log](results/hk1/merge-solid.log)、[merge-frame.log](results/hk1/merge-frame.log)、合并后的语料 [corpus-min-solid.tar.gz](results/hk1/corpus-min-solid.tar.gz)、[corpus-min-frame.tar.gz](results/hk1/corpus-min-frame.tar.gz)，以及 [machine.txt](results/hk1/machine.txt)、[ldd.txt](results/hk1/ldd.txt)、[received.sha256](results/hk1/received.sha256)。两个合并日志里服务器上的任务目录换成了 `<task-root>/`，其余原样。

| 目标 | 时长 | 执行次数 | 平均 exec/s | 覆盖（边 / 特征），开始 → 结束 | 新增单元 | 峰值 RSS | 语料：种子 → 结束 → 合并后 |
| --- | ---: | ---: | ---: | --- | ---: | ---: | --- |
| solid | 21 601 s | 3 182 840 | 147 | 1417 / 3262 → 1423 / 3314 | 19 | 447 MB | 117 → 135 → 98 |
| frame | 3 601 s | 34 203 414 | 9 498 | 154 / 196 → 154 / 196 | 2 | 373 MB | 26 → 27 → 22 |

- 崩溃、超时、内存超限产物：**0 个**（`fuzz artifacts: 0`，两个目标退出码都是 0）。没有 ASan / UBSan 报告。
- 解读：
  - solid 的覆盖在 7 h 里只多了 6 条边，几乎饱和；种子语料已经覆盖了修订 5 的 GEN 记录和逆过滤路径（种子里有修订 5 的包 `core-v1-x86-filter.sarc` 和 4 个修订号坏包样例）。
  - frame 的覆盖一条没涨，与"frame 解码器没变"一致。
  - 限制：只跑了这两个目标，输入不超过 16 KiB；更大的输入、多代的包只由种子语料覆盖，没有专门的生成器。
- 合并后的语料没有并进仓库的 `fuzz/corpus/`；要不要并进去，等用户决定。
