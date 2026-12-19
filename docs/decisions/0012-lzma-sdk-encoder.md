# ADR-0012：LZMA2 帧改用 LZMA SDK 编码器

状态：**已接受**（用户 2026-11-29："Accept B"，即第 4 节收窄后的方案 B），已在研究工具中实现（同日，"Implement now"，见文末"实现"一节）。日期：2026-11-29。起草：主 Agent（Claude）。决定人：用户。

接受的范围：
- 配方增加一个编码器字段，取值为 liblzma 5.8.4 或 LZMA SDK 26.06 mf2（单流）。mf1 和块模式都不进配方。
- 严格版种子锁定这个字段；块线程数、worker 数等不改变字节的参数不进种子。
- SDK 源码连同两处本地补丁，按 third_party 规范收进仓库。
- 帧格式和解码器不变。

本节以下保留起草时的论证。

研究工具里已经能用 SDK 写帧（`append4_study --lzma2-encoder`，只在配置了 `SEEDARC_LZMA_SDK_DIR` 的构建里存在），这是测量用的旋钮，不是采用。本 ADR 要决定的是：配方和严格版种子是否接纳 SDK 编码器。

- 引入 SDK 源码是新依赖，属于 B 级。
- 把它写进配方，或者让严格版种子去锁定编码器、mf 模式和分块，是扩大配方 / 种子的允许集，属于 **C 级**，必须由用户明确授权。

## 输入

- [DEV-054](../../research/experiments/20261129-lzma-sdk-spike-main-001/record.md)，单帧近似，491 MB：
  - 体积：在同样的搜索参数下，SDK 比 liblzma 小 0.50%，峰值内存还少 0.37 GiB。
  - 速度：匹配查找开独立线程（mf2）后，印度上快 1.43–1.47×，WSL 上快 1.55–1.60×；单线程（mf1）慢约 6–7%。
  - 字节：
    - mf1 与 mf2 的字节不同，各自都是确定的。原因是两种匹配查找的候选列表规则不同，与调度无关。
    - 块模式的字节只取决于块大小，与块线程数无关。
    - 4 台机器（Zen 2 / Zen 3 / Zen 4 / 无 AVX2 的 Sandy Bridge）、两个编译器、CPU 占满或多份同时跑，逐字节相同。
  - 解码：SDK 写出的 raw LZMA2 流，现有的 liblzma 解码器原样解开，解码路径不需要任何改动。
- DEV-054 收尾：
  - TSan 报出的 `stopWriting` 数据竞争已经用原子访问修掉（[sdk-patch](../../research/experiments/20261129-lzma-sdk-spike-main-001/sdk-patch/)）。修复后 TSan 跑 6 次，0 报告；真实数据上的字节与修复前完全相同。
  - UBSan 又查出 3 个位置：`CpuArch.h` 的读写宏在 x86 上做不对齐的指针强转，`LzFindOpt.c` 对负数左移。第二个本地补丁把读写宏改成 `memcpy`，把左移改成乘 2；GCC / Clang 下另加 `-fno-strict-aliasing`。
    - 修复后 UBSan 0 个位置，字节不变，x86 上的机器码与修复前逐条相同。
    - ASan+UBSan 完整 CTest 52/52 通过，SDK 的 C 源码也加了检查。
    - MSVC 构建 0 warning，`research.lzma_sdk` 通过。
  - 研究工具的适配层在 `core/codec/lzma_sdk.{hpp,cpp}`；CTest `research.lzma_sdk` 覆盖往返、字典透传、与块线程数和 worker 数无关、拒绝非法拼写和预设 0。
- [DEV-057](../../research/experiments/20261129-lzma-sdk-matrix-main-001/record.md)：在印度用速度矩阵的真实配方写完整归档，结果见第 4 节。
- 用户的决定（2026-11-29）："线程也写进种子里面"；"作为基线的严格版就应该严格一些，后面可以衍生出各种不严格的版本"（[policy-layers §0](../../research/ideas/seed-policy-layers-r0.md)）。

## 可选方案

| | 内容 | 归档 / 解码 | 种子 | 代价 |
| --- | --- | --- | --- | --- |
| **A** 不采用 | 保持 liblzma | 不变 | 不变 | 放弃 0.5% 体积和 1.4–1.6× 速度 |
| **B** 采用为 LZMA2 帧的编码器（推荐，等 DEV-057 确认） | 配方增加"编码器"字段：liblzma 5.8.4 / SDK 26.06 mf1 / SDK 26.06 mf2，以及可选的块大小 | 帧格式不变，解码仍用 liblzma | 严格版种子锁定编码器及版本、mf 模式和块大小；块线程数和 worker 数不进种子 | SDK 源码随仓库保存并长期维护；每个进过种子的编码器版本都要一直保留，才能按种子重现字节 |
| **C** 只在非严格版里用 | 严格版仍是 liblzma，SDK 只作为"同配方、字节不保证"的快速路径 | 不变 | 严格版不变 | 与"严格版是基线"的原则冲突：同一个配方会对应两种字节 |

## 推荐：B，只加 SDK mf2（DEV-057 已在完整归档上复现单帧的结论）

### 1. 只换编码端

- 帧仍然是 raw LZMA2 流，`decompress_solid_codec`（liblzma）不变，旧读取器能读新包。
- 新字段只描述"字节是怎么写出来的"。和 level、extreme、dict 一样，`describe` 会注明它由写入方声明，没有从数据中核实。

### 2. 种子里锁什么

- **进种子**（改变字节的都进）：
  - 编码器及其版本：liblzma 5.8.4 或 SDK 26.06。新版本即使只改一个字节，也是新的编码器 ID，不重新解释旧 ID。
  - mf 模式和块大小：按第 4 节收窄后，这两项由编码器取值本身确定（"SDK 26.06 mf2，单流"），不再各占一个字段。以后如果要加 mf1 或块模式，就新增编码器取值。
- **不进种子**（不改变字节）：块线程数、帧 worker 数、在途窗口、内存预算。
- 具体的位分配，与[种子字段候选表](../../research/ideas/seed-codec-tree-r0.md)一起定，属于该算法自己的分段（codec-tree §3.4），这里不预先占位。

### 3. 第三方源码

- 按 [third_party 规范](../../third_party/README.md)，只收进 `C/` 里编码器需要的 11 个 `.c` 文件及其头文件。
  - 固定版本：26.06，`lzma2606.7z` 的 SHA256 `1d9da340…`。
  - 记录来源和许可（公有领域）。
  - 本地修改两处，各附 diff：`stopWriting` 改为原子访问（`LzFindMt.c`）；`CpuArch.h` 的读写宏和 `LzFindOpt.c` 的有符号左移（UBSan）。另外，GCC / Clang 下要加 `-fno-strict-aliasing`。
- 两处修改的 MSVC 分支都已编译通过（2026-11-29）。
- 两个问题都报告给上游，是否接受由上游决定；本地补丁一直保留到上游修好为止。
- `-fno-strict-aliasing` 不改变字节，但改变了 5 个文件的机器码，对速度的影响还要在印度上实测。

### 4. 完整归档上的结果（DEV-057）

在印度上用速度矩阵的真实配方写完整归档，两棵树，每格测一次：
- **体积**：SDK mf2 在全部 14 个配方格上都更小。append-r1-dev 小 0.18–0.25%，"全部"小 0.35–0.50%。
- **速度**：1–2 个 worker 的格子快 1.40–1.61×；3–4 个 worker 的格子只快 1.09–1.45×，因为 4 vCPU 上 mf2 已经超订。
- **峰值内存**：大多数格子低 3.6–10.4%，两格基本持平。
- **字节与读回**：WSL 与印度 6/6 逐字节相同；liblzma 的格子与 DEV-053 14/14 相同；所有归档都由现有的 liblzma 读取器完整解开，90 次单文件提取全部正确。
- **块模式**：与 SeedArc 自己的同尺寸分帧相比，各有胜负（"全部"树大 0.47%、慢 4%；append-r1-dev 大 0.29%、快 24%），峰值还更高。所以**块模式不进配方**，帧内并行仍由 SeedArc 的分帧负责。

据此，推荐的 B 收窄为：**只加一个编码器字段，取值为 liblzma 5.8.4 或 SDK 26.06 mf2**；mf1 和块大小都不进配方。

### 4a. 采用后再做（不影响决定）

- 让 `--jobs auto` 知道 mf2 每个 worker 约占 1.4 核，避免超订。
- 在印度上测 `-fno-strict-aliasing` 对速度的影响。

### 5. 资源

- `--jobs auto` 对 SDK 沿用 liblzma 的状态估计。它高于 SDK 的实测峰值（3.20 对 3.57 GiB），所以只会偏保守。
- 块模式按块线程数成倍估计，每个块线程再加一个块大小的输出缓冲。
- worker 数规则暂不考虑 mf2 自己多占的约 0.4 核，DEV-057 会显示这样是否造成超订。

## 未决

- 用户是否接受 B（按第 4 节收窄后的范围：只加 SDK mf2，不加 mf1，也不加块模式）。
  - mf1 只比 mf2 小约 3 KB / 491 MB，却慢 1.6×，所以不推荐。
  - 块模式在 DEV-057 中没有显示出比 SeedArc 分帧更好的地方。
- 采用之后，现有配方的默认编码器是否改为 SDK。如果改，严格版里旧配方的含义不能变，只能新增配方值。

上面第一条已由用户决定（接受 B）。

第二条在 2026-11-30 了结，用户对偏好档提案的回复是"按推荐定"，见 [ADR-0013](0013-preference-tiers.md)：
- 已有配方的含义不改，不带 `-sdk` 的配方仍是 liblzma，旧种子不会被重新解释；
- 偏好档的三档都选带 `-sdk` 的配方。

## 实现（2026-11-29，用户："Implement now"）

- **字段**：方式与 ADR-0007 / 0008 / 0011 相同，扩大配方映射修订 3 的允许集。只把原来必须为 0 的位变成合法值，已有的 Seed 含义都不变，容器修订不变。
  - Seed 的 bit 20–21 是 `encoder` 码：0 表示 liblzma 5.8.4，1 表示 SDK 26.06 mf2 单流，2–3 保留并拒绝。保留位改为 bit 22–31。
  - 显式表示第二个字的 bit 21–22 是同一个码，保留位改为 bit 23 及以上。
  - 文本形式在级别和字典之后加 `-sdk`，例如 `solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole`，解析时严格匹配规范拼写。
  - 用了 2 位而不是 1 位，是给下一个编码器取值（例如新的 SDK 版本）留位置；启用它仍需另写 ADR。
  - 拒绝的情况：Zstd 配方带编码器码；预设 0 不带 extreme 时用的是 HC3，SDK 没有对应的匹配查找方式。
- **只影响编码端**：解码仍走 `decompress_solid_codec`（liblzma）。`describe` 会写明编码器是"declared, not verified from data"。`memory-estimate` 和 `--jobs auto` 用 SDK 的估计（与 liblzma 的状态估计相同，偏保守）。
- **SDK 源码**：收进 `third_party/lzma-sdk/`，2026-12-19 起改名 `third_party/7zip/`（[UPSTREAM.md](../../third_party/7zip/UPSTREAM.md)，ADR-0023），研究目标总是从这里构建。DEV-054 / DEV-057 用过的 `SEEDARC_LZMA_SDK_DIR` 和研究旋钮 `--lzma2-encoder` 都已删除：旋钮会写出"配方说 liblzma、帧却是 SDK"的包，这与严格版的原则相冲突。
  - `speed_matrix.py --lzma2-encoder sdk` 改为给每个配方加上 `-sdk`。
  - DEV-057 的任务脚本作为历史记录保留原样。
- **测试**：`research.lzma_sdk` 改为按配方字段测试：
  - 字典透传；Seed、文本、显式三种形式一致；与 worker 数无关；`recipe-append` 保留编码器；`describe` 和 `memory-estimate` 写出编码器；
  - 拒绝：10 种文本拼写、4 种 Seed、Zstd 的 `memory-estimate`；
  - 预设 0e 可以使用。
  - `research.solid_recipe` 里原来的"保留位"用例移到 bit 22 / 23，另加 Zstd 带编码器码的两条拒绝用例。
