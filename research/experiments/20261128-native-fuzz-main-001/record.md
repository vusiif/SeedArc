# 原生 Linux 全量、跨 CPU 字节核对与长 fuzz（DEV-051）

2026-11-28，主 Agent（Claude），无委派。状态：执行者报告，**未经独立审计**。

## 问题

`634c7a3` 带来两处改动：DEV-046 的 slice-by-8 CRC32C 和 DEV-048 的流式 `recipe-pack`。需要回答三件事：

- 它们在另一种 CPU 上是否仍然正确，写出的字节是否不变？这台机器是 Intel Sandy Bridge，没有 AVX2。
- 在 sanitizer 下是否干净？
- 研究容器的读取路径在长时间 fuzz 下是否稳定？

## 1. us2：原生构建、ASan+UBSan、fuzz 构建

- **任务**：`20261128T141746Z-1dfb9a56`，独占模式。14:18–15:53 UTC，exit 0，日志未截断。
- **输入**：源码 zip 是 `634c7a3` 的 `git archive`，与 DEV-049 相同，SHA256 `41146164…`。另带 MSVC 的写包参考哈希。
- **脚本**：[us2/task.sh](us2/task.sh)。
- **取回**：bundle `aaf7092a…` 核验后已 clean。
- **环境**（见 [us2/toolchain.txt](us2/toolchain.txt)）：
  - 3 vCPU，Intel Xeon E312xx，cpuinfo 中没有 `avx2`；
  - g++-14.2、clang 20.1.2、cmake 3.28、ninja 1.11；
  - vcpkg `9eec002d`，zstd 1.5.7，liblzma 5.8.4。

| 项 | 结果 |
| --- | --- |
| GCC 14 Release 构建 | 0 warning |
| GCC Release CTest | 51/51，1 412 s，见 [us2/release-ctest.log](us2/release-ctest.log) |
| 写包交叉哈希（check_bounded_solid） | 与 MSVC 参考逐项相同，见 [us2/linux-cross-hashes.json](us2/linux-cross-hashes.json) |
| Clang 20 ASan+UBSan 构建 | 0 warning |
| ASan+UBSan CTest（除 `research.solid_recipe`） | 50/50，903 s，见 [us2/asan-ctest.log](us2/asan-ctest.log) |
| ASan+UBSan `check_solid_recipe.cmake` 直接运行 | 通过，2 602 s，含 DEV-048 新增的流式用例 |
| sanitizer 报告 | 0 |
| libFuzzer 构建 `seedarc_fuzz_append4` | 0 warning，SHA256 `1858546c…` |
| fuzz 冒烟 300 s | 362 605 次，0 个产物，cov 2225、ft 9909，峰值 RSS 263 MiB |

- **为什么 `solid_recipe` 单独跑**：它在 ASan 下用了 2 602 s，超过 CTest 中它的 TIMEOUT 属性（2 400 s），而 `ctest --timeout` 不能覆盖这个属性。所以改用 `cmake -P` 直接运行同一个脚本。这不算放宽要求：用例内容一样，只是时限不同。按软超时规则，这是"超过估计"，不是失败。
- **打包**：`fuzz-pkg.tgz` 的 SHA256 是 `e4454deb…`，本机核对一致后交给 hk1。

## 2. hk1：10 小时 fuzz

- **任务**：`20261128T155559Z-af3d2d5f`，独占模式，11 小时上限。15:56 UTC 开始。
- **种子**：仓库中的 [fuzz-corpus/append4](../../tools/fuzz-corpus/append4)，加上 DEV-032 的最小化语料（[corpus-min.tar.gz](../20261126-append4-fuzz-main-001/hk1/corpus-min.tar.gz)，`0ef55fc3…`）。
- **参数**：与 DEV-032 相同，`-max_total_time=36000 -rss_limit_mb=800 -malloc_limit_mb=600 -max_len=16384 -timeout=30`。
- **结果**：尚未结束（运行中）。

## 结论与限制（第 1 部分）

- 在没有 AVX2 的 Intel 机器上，两套编译器分别跑全量测试，全部通过。写包字节与 Windows MSVC 相同。slice-by-8 CRC 只用可移植的 C++，没有依赖 CPU 指令集，这个结果与此一致。
- ASan+UBSan 覆盖了流式打包的新路径（`OUT.partial`、读回校验、拒绝覆盖），没有报告。
- 只在一台 Intel 机器上做了一次；没有在大端机器上测试。
