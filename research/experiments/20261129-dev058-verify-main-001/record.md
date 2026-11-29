# DEV-058 代码的补充验证（DEV-059）

- 日期：2026-11-29
- 执行：主 Agent（Claude）
- 代码：`4627f6b`（DEV-058，ADR-0012 的配方编码器字段，以及随仓库保存的 LZMA SDK 26.06）
- 用户要求："先补验证"。本次上传和下载已得到用户同意。

## 问题

DEV-058 在 MSVC、WSL GCC 和 WSL ASan+UBSan 上跑过完整 CTest，但还有两项没做：

1. `seedarc_fuzz_append4` 现在链接了 SDK，libFuzzer 只跑过 replay；
2. 原生 Linux 机器上没跑过，`-sdk` 配方也没做过 GCC 与 MSVC 的跨工具链字节核对。

## 方法

### 本机 MSVC 参考值

- 工具：`build/msvc-sdk` 的 Release `seedarc_append4_study`，从 HEAD 的工作树增量构建，没有本地改动。
- [sdk_cross.py](sdk_cross.py) 用 `recipe_fixture.py big / far` 和 `bounded_fixture.py` 生成确定性的输入树，打 11 个包：
  - SDK 配方 8 个：9e 整体、9e 整体加 dedup、6 级 16 MiB 帧（1 个和 2 个 worker）、1 级（far）、1 级 dict128（far）、9e g2、9 级；
  - liblzma 对照 2 个；
  - `recipe-append` 1 个。
- 每个包都用 `verify` 读回。还要求 1 个和 2 个 worker 打出的包字节相同。
- 结果写在 [msvc-reference.json](msvc-reference.json)，用时 93 s。
- `check_bounded_solid.cmake` 的写包哈希写在 [bounded-reference.json](bounded-reference.json)，与 DEV-051 的参考值逐项相同。

### us2 任务

- 任务 `20261129T145945Z-12607e2d`，独占模式，4 h 上限。脚本见 [us2/task.sh](us2/task.sh)。
- 输入（`research/local/dev059-input/`，不入库）：
  - `source.zip`：`git archive HEAD` 中构建要用的部分，SHA256 `c7984624…`；
  - 两份参考哈希和 `sdk_cross.py`；
  - DEV-051 的最小化语料 `corpus-min.tar.gz`；
  - 三个小的 SDK 配方包，从 MSVC 那次打出的包里挑的（`small-*`，合成数据），用作 fuzz 种子，让变异能碰到编码器字段的校验。
- 步骤：
  1. GCC 14 Release 构建（C 编译器 gcc-14），完整 CTest；
  2. 写包哈希和 `sdk_cross.py` 都要与 MSVC 参考逐项相同；
  3. clang 20 构建 libFuzzer 版 `seedarc_fuzz_append4`，跑 3600 s。限制与 DEV-051 相同：`-rss_limit_mb=1024 -malloc_limit_mb=800 -max_len=16384 -timeout=30`。

## 结果

- **任务**：15:00–16:32 UTC，exit 0，日志没有截断。
  - 取回的 bundle `4bd063c5…` 已核验，之后 clean。bundle 不入库，放在 `research/local/us2-task/artifacts/`。
  - 中途有一次 SSH 连接超时，那次查状态没成功；重试后正常，任务本身没有受影响。
- **环境**（[us2/toolchain.txt](us2/toolchain.txt)、[us2/cpu.txt](us2/cpu.txt)）：
  - Intel Xeon E312xx（Sandy Bridge，没有 AVX2），3 vCPU，2 GiB 内存；
  - g++ / gcc 14.2、clang 20.1.2、cmake 3.28.3；
  - vcpkg `9eec002d`，liblzma 5.8.4，zstd 1.5.7。
- 上传的文件逐个核对过 SHA，见 [us2/received.sha256](us2/received.sha256)。

| 项 | 结果 |
| --- | --- |
| GCC 14 Release 构建（C 部分用 gcc-14） | 0 warning |
| 完整 CTest | **52/52**，1 337 s，见 [us2/release-ctest.log](us2/release-ctest.log) |
| `check_bounded_solid` 写包哈希 | 13 项，与 MSVC 参考逐项相同，见 [us2/linux-bounded-hashes.json](us2/linux-bounded-hashes.json) |
| `sdk_cross.py`（SDK 配方 8 个、liblzma 2 个、追加 1 个） | 11 项，与 MSVC 参考逐项相同，全部 `verify` 通过，见 [us2/linux-sdk-hashes.json](us2/linux-sdk-hashes.json) |
| libFuzzer 构建 `seedarc_fuzz_append4`（clang 20） | 0 warning，SHA256 `b36de707…` |
| fuzz 3 600 s | 4 577 049 次，**0 个产物**；cov 从 2 365 升到 2 414，ft 从 10 848 升到 11 809；新增 392 个单元；峰值 RSS 365 MiB，见 [us2/fuzz.log.gz](us2/fuzz.log.gz) |

- fuzz 种子共 1 162 个：仓库语料、DEV-051 的最小化语料，加上三个 SDK 配方包。
- **结论**：DEV-058 的代码在原生 Linux 的 GCC 14 上全量通过。SDK 配方的字节在 MSVC（Windows、x64）和 GCC（Linux、没有 AVX2 的 CPU）之间相同。链接了 SDK 的 fuzz 目标跑 1 小时没有发现问题。

## 限制

- fuzz 目标只覆盖读取一侧，也就是解析和 liblzma 解码。SDK 的编码器不在 fuzz 路径上；它的内存安全靠 ASan+UBSan 下的 CTest 和 DEV-054 的 TSan 来覆盖。
