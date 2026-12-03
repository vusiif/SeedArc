# 偏好分级 r1 的 T3：最快档要不要 LZ4；顺带复测较快档、查 T2 的原因（DEV-069）

- 日期：2026-12-02（本机时间，UTC−08:00）
- 执行：主 Agent（Claude）
- 状态：**完成**（印度和 us2 都已跑完、取回、清理）。用户 2026-12-02 同意计划（"Go ahead"），随后要求把能跑的测试都放到服务器上跑、本机不跑长测试（"都跑起来吧，在服务器上跑"）。改动已在 `0b3dbe6` 提交（2026-12-02，未推送）；上传的源码来自 `git stash create` 的工作区快照（见"运行"）。
- 来由：[preference-search-r1](../../ideas/preference-search-r1.md) §5、§6 的 T3；DEV-068 留下的两件事（较快档复测，用户 2026-12-02 定 "Keep, retest later"；T2 在 32 → 64 MiB 变大的原因）。用户 2026-12-02 定下"先把该测的测完"，并同意从 T3 的计划写起。

## 问题

1. **T3-A（外部）**：不开 `--long` 的 zstd 最快几档，和 lz4 -1 比到底慢多少？DEV-066b 测的 zstd 快档都开着 `--long=27`，可能把差距放大了。
2. **T3-B（SeedArc 内）**：最快档（`solid/zstd-3/g1-r0/frame-32MiB/dedup`，整包约 5.1 s）的时间花在哪？如果编码本身只占一小部分，换 LZ4 也省不了多少。
3. **复测**：较快档 `zstd-17 32 MiB`（43.2 s）离 45 s 上限只有 4%，换一次任务还在不在界内？
4. **T2 的原因**：64 MiB 帧比 32 MiB 帧大 1.5 MB，是哪几帧造成的？

## 要先改研究工具（A 级，只加输出，包的字节不变）

现在 `recipe-pack` 只输出总时间和每帧的原始字节，答不了 T3-B 和 T2。要加：

- 每帧压缩后的字节 `frame_stored_bytes`，以及每帧第一个文件在排序后文件表里的序号 `frame_first_file`（用来把 32 MiB 和 64 MiB 的帧按文件范围对齐）。
- 流式 `recipe-pack` 的分段时间 `phases`：
  - `list_ms`：列目录；
  - `layout_ms`：串行的第一遍，逐个文件读一遍算 CRC32C，dedup 时逐字节比对候选；
  - `encode_wall_ms`：并行编码阶段的墙钟；
  - `read_ms_sum`、`compress_ms_sum`：各帧"读入成员文件"和"压缩"的时间，按帧累加（多个 worker 并行时，总和会大于墙钟）；
  - `write_ms_sum`：写出各帧的时间；
  - `finish_ms`：写索引和 trailer；
  - `verify_ms`：读回整包、逐帧解码、与磁盘文件逐字节比对。

只改 `research/tools/` 下的打包输出和计时（`stream_pack.hpp`、`append4_encode.hpp` 的 `encode_solid` 加一个可选的计时参数、`frame_stats_json`），不改编码、分帧、dedup 和容器。验证：

- MSVC Release 0 warning，完整 CTest；
- `sdk_cross.py` 的 11 个包与 `msvc-reference.json` 逐字节相同；
- WSL GCC Release 完整 CTest；
- 任务里照常用 `check_bounded_solid.cmake` 对 MSVC 参考哈希。

改完要有一个固定的代码版本才能上传：要么提交（需要用户同意），要么用 `git stash create` 打包工作区、把差异另存进实验目录。推荐提交。

## 方法

数据、机器和构建都同 DEV-068：dev 的 "all" 树（dup-local-dev-r1，544.7 MB）和它的去重流（491 439 783 B，`1d6acc90…`），用印度服务器上已有的副本，逐文件核对 SHA；不上传数据；印度独占任务；固定工具链 GCC 14 Release 构建，完整 CTest，写包哈希与 MSVC 参考核对。规则在运行前写死在脚本开头。

### T3-A：外部，单核（`taskset -c 0`），沿用 `codec_scan.py`，加一个 `t3` 集合

| 单元 | 用途 |
| --- | --- |
| zstd `--fast=4`、`--fast=1`、`-1`、`-3`，都不开 long，`-T1` | 新测 |
| lz4 -1 | 对照，与 DEV-066 / 066b 字节应相同 |
| zstd `-1 --long=27`、`-3 --long=27` | 锚点，看 long 的开销，与 DEV-066b 字节应相同 |

- 每格的做法同 DEV-066：压缩、解压、逐字节核对；不到 120 s 的单元重复计时。
- **条件 (a)**：在不开 long、压缩后字节不超过 lz4 -1 的 zstd 单元里，取压缩最快的那个；它的压缩时间 ≥ 1.5 × lz4 -1 的，(a) 成立。

### T3-B：SeedArc 最快档的分段时间

- 配方：`solid/zstd-3/g1-r0/frame-32MiB/dedup`（最快档）和 `solid/zstd-1/g1-r0/frame-32MiB/dedup`（映射修订 3 里最快的合法 Zstd），`--jobs auto`，各打 3 次（字节必须相同），分段时间取平均。
- **条件 (b)**：最快档的"压缩所占时间" = `compress_ms_sum` ÷ worker 数，占整次调用墙钟（含 verify）的一半以上，(b) 成立。
- **判定**：(a) 和 (b) 都成立，LZ4 才进入 B 级评估（r1 §5）；否则最快档保持 zstd-3，不引进 LZ4。
- 另外报告一个估计（只作参考，不进判定）：假设压缩那一段按外部 lz4 -1 ÷ zstd -3 的时间比缩短，整包能快多少。

### 复测较快档

- 单元：zstd-17 32 MiB、zstd-17 128 MiB，锚点常规档 LZMA2 32 MiB、zstd-9 32 MiB，都是 `dedup`、`--jobs auto`。
- 3 轮轮流打包（每轮每个单元打一次，顺序固定），减少机器状态漂移的影响；每个单元 3 次字节必须相同；打包时间按进程墙钟计（同 DEV-068）。最后各跑一次 `verify`。
- **判定**：zstd-17 32 MiB 三次平均 ≤ 45 s，较快档就保留它；超出就如实报告，换不换由用户定，不自动改。zstd-17 128 MiB 的结果一并报告。

### T2 的原因

- `lzma2-9e-sdk` 32 MiB 和 64 MiB 帧（dedup），各打一次，用新输出的每帧压缩字节和首文件序号。
- 分析：按文件范围把每个 64 MiB 帧和覆盖同一段文件的 32 MiB 帧对齐（边界对不齐的部分按原始字节比例分摊），找出"64 MiB 帧比对应 32 MiB 帧更大"的那几帧，列出它们覆盖的顶层目录。只描述，不设通过与否；要验证"不同类型的文件混进一个流"的猜想，另做后续实验。

## 安全阀与资源

- 每个进程最长 3 h，超时报告为"被硬超时截停"；磁盘上同一时间只有一个包。
- 预计：构建和 CTest 约 35 min；T3-A 约 5 min（含 apt 装 lz4）；T3-B 约 2 min；复测 3 轮约 10 min；T2 约 3 min。合计约 1 h。软超时 2 h，任务上限 5 h。
- 上传：源码 zip（约 1.85 MB）和脚本，不传数据。下载：结果包，估计 1–5 MB。两样都要用户同意。

## 实现

- 研究工具（只加输出）：
  - `append4_encode.hpp`：新结构 `SolidTiming`；`encode_solid` 多了一个可选参数 `SolidTiming *timing`（默认空，内存路径不传），记录第一遍的时间、编码阶段墙钟、worker 数，以及每帧读入和压缩的时间（每帧只由一个 worker 处理，按帧存，不用加锁）。
  - `stream_pack.hpp`：写出计时；输出里加 `"phases"`。
  - `append4_plan_search.hpp`：`frame_stats_json` 加 `frame_stored_bytes` 和 `frame_first_file`。
  - `append4_study.cpp`：加 `<format>`、`<numeric>`。
- 脚本：
  - [codec_scan.py](../../scripts/codec_scan.py) 加 `t3` 集合；
  - [t3_fastest.py](../../scripts/t3_fastest.py)：SeedArc 一半、复测、T2，以及全部判定；
  - [t3_task.py](../../scripts/t3_task.py)：印度任务封装，由 `tier_t1t2_task.py` 和 `codec_scan_task.py` 合成。lz4 照旧从 Ubuntu 签名包 `apt-get download` 并解包，不安装。

## 运行前的检查

- **本机 MSVC**：`seedarc_append4_study` Release 构建 0 warning；完整 CTest 52/52（434.65 s）；`sdk_cross.py` 打的 11 个包与 `msvc-reference.json` **逐字节相同**，即包的字节没有变。
- **WSL**：把 4 个改动文件盖到 `~/SeedArc-append`（`29bea3d`）上，GCC 15 Release 构建 `seedarc_append4_study`，0 warning。
- **WSL 冒烟**：从 dev 树里取 91 MB 的子树（npm 加一部分 cargo），`t3_fastest.py run` 和 `analyse` 完整跑通：
  - 13 次打包和 4 次 verify 全部成功，每个单元几次打包的字节相同；`phases`、`frame_stored_bytes`、`frame_first_file` 都有值，T2 的帧对齐能算出来；
  - 外部一半：WSL 里没有 zstd、lz4 命令行，`codec_scan.py run … t3` 把 7 个单元都报成"tool missing"并跳过，T3 判定为"not decided"，符合预期；
  - 用一份手写的外部摘要只检查判定逻辑：(a) 成立而 (b) 不成立时，判定是"最快档保持 zstd-3"，正确。
  - 冒烟中发现并修正一处：`run` 原来要求 RAW.jsonl 的目录已存在（任务里总是存在），现在会自动创建。
- 上面的检查做完后，用 clang-format 22.1.8 只格式化了改动的行（只是换行和缩进），MSVC 重新构建 0 warning；CTest、11 包核对和 WSL 冒烟用的是格式化之前的同一份代码。
- WSL 上的完整 CTest 启动过，但跑到一半时会话结束，进程被停掉，**结果作废**。按用户要求不在本机重跑，改由 us2 任务做（见下）。
- 小树上的数字只说明管线能跑，不作结论。不过已经能看到：最快档在小树上压缩只占调用时间的 14%，`finish_ms`（写索引和压缩 trailer）也不小。

## 运行

- **代码版本**：没有提交。`git stash create` 在 `d50f076` 上做了工作区快照 `3ccca98a…`（不存进 stash 列表，可能被 gc 掉）；源码 zip 用和以前相同的 `git archive` 路径清单从它打出，`8c5bba7c…`，1 874 471 B。相对 `8ea3656` 的差异另存为 [tool-diff.patch](tool-diff.patch)（研究工具和 `codec_scan.py`）。
- 上传：用户的"都跑起来吧，在服务器上跑"视为同意这两次上传。只传源码 zip、脚本和参考哈希，不传数据。用户随后同意两个结果包的下载（"Approve downloads"）。
- **印度**：独占任务 `20261202T173019Z-4c4fcb6a`，5 h 上限，2026-12-02 17:31 UTC 启动。输入在 `research/local/dev069-input/`：

  | 文件 | SHA256 前缀 | 字节 |
  | --- | --- | ---: |
  | `source.zip` | `8c5bba7c` | 1 874 471 |
  | `cross-reference.json`（MSVC 参考，与 DEV-068 相同：包的字节应不变） | `4abb3b2a` | 1 106 |
  | `bounded_expand_dev.py` | `21658250` | 13 850 |
  | `codec_scan.py` | `d8a8dea3` | 15 817 |
  | `t3_fastest.py` | `02d0d4a5` | 17 004 |
  | `t3_task.py` | `5d09924d` | 12 997 |
  | `task.sh` | `8a11c2c1` | 76 |

  监控补丁 `d88dc2fc…`，见 [monitor-patch.json](monitor-patch.json)。
- **us2**（代替作废的 WSL CTest）：独占任务 `20261202T173152Z-31397c0e`，6 h 上限，17:32 UTC 启动。同一份源码 zip，脚本在 `research/local/us2-task/dev069/task.sh`：
  1. GCC 14 Release 完整 CTest；有界写包哈希和 SDK 11 包与 MSVC 参考核对；
  2. Clang 20 ASan + UBSan 完整 CTest，`research.solid_recipe` 除外，它用 `cmake -P` 单独跑（在 us2 上要 2 400–2 600 s，超过它自己的 CTest TIMEOUT，REF-001-V 的教训）；
  3. Clang 20 TSan 只编研究工具，在任务里生成的约 70 MB 合成树上用 `--jobs 3` 打包（zstd-3 和 lzma2-3-sdk，16 MiB 帧，多帧多 worker，正好覆盖新的计时代码），再 verify，数 ThreadSanitizer 报告。
  - 没有安排 fuzz：这次只改打包输出，fuzz 目标解析的是包，没有涉及。

## 结果：印度

- 任务 17:30–18:00 UTC，exit 0，用时 29 min（比估计的 1 h 短：外部扫描和打包都比预计快）；日志未截断。结果包 `fd0c9a79…`（1 923 108 B），取回后本机复核一致，在 `research/local/dev069-artifacts/`。证据（去掉服务器路径）在 [india/](india/)；逐文件列表 `files.tsv.gz` 只留在本地。
- 构建与核对：Release 0 warning；CTest 53/53（831 s）；有界写包哈希与 MSVC 参考（DEV-068 同一份）**逐项一致**，包的字节确实没变。lz4 是 Ubuntu 的 `lz4 1.9.4-1build1.1`。
- 与以前对得上的字节：外部 lz4 -1、zstd -1 long、zstd -3 long 与 DEV-066 / 066b 相同；SeedArc 的 zstd-3、zstd-17、LZMA2、zstd-9 与 DEV-068 相同；T2 的 32 / 64 MiB 包与 E1、DEV-068 相同。

### T3-A：不开 long 的 zstd 对 lz4 -1（单核）

| 单元 | 字节 | 压缩 s | 解压 s |
| --- | ---: | ---: | ---: |
| zstd -3 `--long=27` | 97 246 573 | 4.08 | 1.06 |
| zstd -1 `--long=27` | 105 456 249 | 3.05 | 1.11 |
| zstd -3 | 108 704 813 | 2.75 | 1.15 |
| zstd -1 | 123 832 044 | 2.28 | 1.16 |
| zstd `--fast=1` | 142 034 037 | 2.19 | 1.15 |
| zstd `--fast=4` | 165 642 218 | 2.01 | 1.08 |
| lz4 -1 | 178 279 398 | 1.38 | 1.17 |

- long 的开销确实不小：zstd -3 开 long 慢 48%，-1 慢 34%。DEV-066b 的差距被它放大了。
- **条件 (a) 不成立**：不比 lz4 -1 大的 zstd 里最快的是 `--fast=4`，2.01 s，是 lz4 -1 的 1.45 倍，没到 1.5 倍（差得不多）。
- 解压都在 1.1 s 左右，是测量地板，看不出差别。

### T3-B：SeedArc 最快档的时间花在哪（`--jobs auto`，4 个 worker，3 次平均，单位 ms）

| 段 | zstd-3（最快档） | zstd-1 |
| --- | ---: | ---: |
| 列目录 `list_ms` | 961 | 929 |
| 第一遍（CRC32C + dedup，串行）`layout_ms` | 821 | 763 |
| 编码阶段墙钟 `encode_wall_ms` | 1 046 | 678 |
| 　其中各帧读入之和 / 压缩之和 | 812 / 2 869 | 796 / 1 526 |
| 写出之和 | 127 | 152 |
| 写索引和 trailer `finish_ms` | 570 | 577 |
| 读回、解码、逐字节比对 `verify_ms` | 1 553 | 1 556 |
| **整次调用** | **4 961** | **4 508** |
| 字节 | 106 454 377 | 120 393 382 |

- **条件 (b) 不成立**：压缩所占时间 = 2 869 ÷ 4 ÷ 4 961 = **14.5%**，远低于一半。zstd-1 只有 8.5%。
- 真正的大头是编码以外的部分：自检 verify 31%，列目录 19%，串行的第一遍 17%，写索引 11%。
- 参考估计：就算压缩那段按外部 lz4 / zstd-3 的时间比（0.50）缩短，整次调用也只从 4.96 s 降到约 4.60 s（−7%）。zstd-1 换 zstd-3 只快 9%，包却大 13%。
- **T3 判定：最快档保持 zstd-3，不引进 LZ4。** (a)、(b) 都不成立。

### 复测较快档（3 轮轮流）

| 配方 | 字节 | 打包 s（3 轮） | 平均 | verify s |
| --- | ---: | --- | ---: | ---: |
| **zstd-17，32 MiB** | 84 517 666 | 42.10 / 42.43 / 42.60 | **42.38** | 3.09 |
| zstd-17，128 MiB | 80 003 124 | 45.41 / 46.80 / 46.64 | 46.28 | 3.18 |
| 常规 LZMA2 9e，32 MiB | 73 514 934 | 77.95 / 79.59 / 78.24 | 78.59 | 6.38 |
| zstd-9，32 MiB | 95 792 272 | 7.82 / 8.21 / 9.05 | 8.36 | 3.26 |

- **判定：保留**。zstd-17 32 MiB 平均 42.4 s，三次都在 45 s 以内，比 DEV-068 的 43.2 s 还快一点；三轮之间只差 1.2%。
- zstd-17 128 MiB 仍然超出（46.3 s），这次三次都在 45 s 以上。

### T2：变大的那一步在哪

把 9 个 64 MiB 帧按文件范围和 18 个 32 MiB 帧对齐（32 MiB 帧的压缩字节按文件大小摊开，只是近似）：

| 64 MiB 帧 | 内容 | 实际 − 按 32 MiB 估计 |
| --- | --- | ---: |
| 0–3 | cargo 源码 | 每帧 −58 到 −77 KB，共 −264 KB |
| 4 | cargo 末尾、npm，接 rustup 1.85.0 的 Windows 库 | +989 KB |
| 5 | rustup 1.85.0 与 stable 的 Windows 库交界 | +1 497 KB |
| 6 | rustup stable（Windows） | −2 280 KB |
| 7 | rustup stable（Windows） | +1 933 KB |
| 8 | rustup stable 末尾 | −378 KB |
| 合计 | | +1 497 KB（与两包之差一致） |

- **位置清楚了**：变大全部来自 rustup 的 Windows 工具链二进制（`.rlib`、`.rmeta`、`.exe`、`.dll`）；cargo 源码那四帧在 64 MiB 下正常地变小（约 1.3%）。
- 帧 6 的 −2.28 MB 和两边的 + 号相互抵消，说明按文件大小平摊在这类大二进制上很不准：压缩率在文件之间差得很大，只能看几帧合起来的趋势。
- **原因的猜想**（仍未验证，但比 DEV-068 的"模型被带偏"更符合这些数）：rustup 里有两套几乎相同的工具链（1.85.0 和 stable）。64 MiB 的帧边界和 32 MiB 不同，可能把彼此相近的文件分到了不同的帧里，长距离匹配就没了；128 MiB 帧能把它们装进同一帧，所以又明显变小（70.4 MB）。要验证，需要逐文件看它和哪个文件匹配，或者只把这两套工具链换个顺序重打，这留到以后。
- 对 r1 没有新的影响：提取上限规则已经改为查实测表。

## 结果：us2

任务 `20261202T173152Z-31397c0e`，17:32–19:11 UTC（99 min），exit 0；结果包 SHA-256 `800dbe22…` 取回校验一致，服务器上的任务已清理。收到的源码 zip 哈希与上传的 `8c5bba7c…` 相同。证据（服务器家目录已换成 `~`）在 [us2/](us2/)。

| 检查 | 结果 |
| --- | --- |
| GCC 14.2 Release 构建 | 0 warning |
| GCC 完整 CTest | 53/53 通过，1 373 s |
| 有界写包哈希（13 项） | 与 MSVC 参考一致 |
| SDK 11 包哈希 | 与 MSVC 参考一致 |
| Clang 20.1.2 ASan + UBSan 构建 | 0 warning |
| ASan + UBSan CTest（除 `research.solid_recipe`） | 52/52 通过，1 253 s |
| ASan + UBSan `research.solid_recipe`（`cmake -P`） | 通过，2 463 s |
| sanitizer 报告（ASan / UBSan / LSan） | 0 |
| Clang 20 TSan 构建（只编研究工具） | 0 warning |
| TSan：zstd-3 和 lzma2-3-sdk，`--jobs 3`，16 MiB 帧，各 11 帧，打包 + verify | 都成功，ThreadSanitizer 报告 0 |

- 这补上了作废的 WSL CTest：DEV-069 的改动在 Linux GCC / Clang 下构建无警告、测试全过，写出的字节与 MSVC 参考相同，新的计时代码在 3 个 worker 并发写时 TSan 没有报告。
- 计划里说合成树"约 70 MB"，实际生成的是 173 348 416 B（约 173 MB，我按平均文件大小估错了）；只是更大，不影响结论。
- TSan 下的阶段数字（插桩后变慢，**不能当性能数据**）只用来看计时字段都填上了、`workers` = 3：zstd-3 的 `compress_ms_sum` 12 789 ms 对应 `encode_wall_ms` 6 898 ms，lzma2-3-sdk 是 280 053 对 106 783 ms，都在 3 个 worker 的合理范围内。
