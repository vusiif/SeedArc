# KindProbe seedarc-r2 规则包

## 名称与用途

KindProbe 为 SeedArc 导出的文件类型规则包（schema `kindprobe-seedarc-rules/1`）。`core/kind/`
的只读匹配器（`seedarc::experimental::kind`）按 `rules.json` 判断文件格式、载荷是否已压缩及少量
容器事实，`tests/kind_probe_tests.cpp` 用 `vectors.jsonl` 逐条核对。保存原件是为了：规则以字节形式
编进 libseedarc，CMake 配置时校验其 SHA256；向量与检查说明是匹配器正确性的唯一依据。

只导入规则包本身，不导入 KindProbe 的 Rust 源码；匹配器是按 `seedarc/CHECKS.md` 独立实现的 C++23 代码。
目前**未接入打包**：`tiers.cpp`、`pack_tree` 的默认行为不变。

## 来源

- 仓库：<https://github.com/vusiif/KindProbe>（公开）
- 标签：`seedarc-r2`（附注标签对象 `e7453e9035fedd664edaa94742470de1ccd64a36`）
- 提交：`58709739353d6ae58921da34bf44decacec93b77`
- 规则生成来源（见 `rules.json` 的 `source`）：kindprobe 0.2.1，提交 `e7ed28b0a05b43674963efe9c03ae689b34e9feb`
- `ruleset_id`：`sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c`

原始路径：仓库根目录的 `LICENSE`，以及 `seedarc/` 下的同名文件。

## 固定文件

由 `git cat-file blob <tag>:<path>` 原样取出，字节与上游 blob 一致；`.gitattributes` 对本目录设
`-text`，防止换行转换。

| 文件 | 字节 | SHA256 |
| --- | ---: | --- |
| `LICENSE` | 35149 | `3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986` |
| `seedarc/CHANGELOG.md` | 13588 | `d571c45bf14930a503851e1cd9b1ce13fad26fbafb2ca5ece860ff8593f6d46f` |
| `seedarc/CHECKS.md` | 42626 | `bd190490bf599bb7fcf7dadedfd0de22165d163a88f3550a2de5e1a33ec9d40c` |
| `seedarc/PAYLOAD.md` | 58099 | `e5438edcb6be48a052166dbe1486874c58ec318de7efb498ea0cd4e2feacf4aa` |
| `seedarc/PROVENANCE.md` | 10565 | `afebae456a9b62d949c6e7150ebbb41a425d15343b5a0dea8c8bfeb9eaea2183` |
| `seedarc/rules.json` | 137775 | `87415d101a6e8b9bc6c906a37bbee57327d7d11143b6cd80ad3542ad52c304ab` |
| `seedarc/vectors.jsonl` | 5988929 | `8b2d6459b91fc4866b36da633cd618cddbf8d5864226f9c56d7676fab56d70e2` |

## 许可与版权

- KindProbe：GPL-3.0，全文见本目录 `LICENSE`。与 SeedArc 的 GPL-3.0-or-later 兼容。
- 部分签名数据源自 Apache Tika（Apache-2.0），署名与说明在 `seedarc/PROVENANCE.md`，须随规则包保留。

## 本地修改

无。七个文件均为上游原样。

## 构建集成

- `core/CMakeLists.txt`：配置时 `file(SHA256)` 校验 `seedarc/rules.json`，不符即 `FATAL_ERROR`；
  再把字节写成 `generated/seedarc/kind_rules_json.inc`（字节数组，避开 MSVC 字符串字面量长度上限），
  由 `core/kind/builtin_rules.cpp` 编进 libseedarc。规则文件列入 `CMAKE_CONFIGURE_DEPENDS`。
- 匹配器源码：`core/kind/json_reader.{hpp,cpp}`（仅 ASCII、仅非负整数的严格 JSON 读取器）、
  `core/kind/kind_probe.cpp`；公共头 `core/include/seedarc/kind_probe.hpp`。
- 匹配器只接受已实现的 20 个检查且版本完全相同（`binary_not_ascii` 与 `text_utf8` 为 v2，其余 v1），
  上游改了检查算法会抬版本，届时解析直接拒绝，不会静默套用。
- 测试：`tests/CMakeLists.txt` 的 CTest `kind.vectors`。

## 验证

见 STATUS 中 KindProbe 集成任务的记录（实际命令与结果）。导入时已核对：

- 七个文件的字节数与 SHA256 与上游 blob 一致；
- `rules.json` 为规范化 JSON（键排序、紧凑、纯 ASCII），按其规则重算的 `ruleset_id` 与声明值一致；
- `vectors.jsonl` 为纯 ASCII，1386 行。

## 更新方法

1. 在 KindProbe 仓库取新标签（如 `seedarc-r3`），读 `seedarc/CHANGELOG.md` 了解变更，尤其是检查版本变化。
2. 用 `git cat-file blob <tag>:<path>` 取出上述七个文件覆盖本目录，记录新标签、提交与各文件 SHA256。
3. 更新 `core/CMakeLists.txt` 中的 SHA256 与 `kind_probe.hpp` 中的 `builtin_ruleset_id`。
4. 检查版本有变时，对照新 `CHECKS.md` 修改 `core/kind/kind_probe.cpp` 并更新注册表版本。
5. 构建并运行 `ctest -R kind.vectors`，全部向量通过后才算完成；若已接入打包，另需评估对归档字节的影响。
