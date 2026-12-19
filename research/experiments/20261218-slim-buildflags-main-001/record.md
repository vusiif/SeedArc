# 20261218-slim-buildflags-main-001：Release 编译 / 链接参数对可执行文件体积的影响

状态：已完成（只测体积与正确性，未测速度）
负责人：主 Agent（Claude）；关联 STATUS 任务：SLIM-003；时间：2026-12-18 22:09–22:29（UTC+8；MSVC 22:09–22:24，随后 WSL）。

## 问题、假设与相关工作

来源：[代码与体积精简审查报告](../../../docs/review_results/SeedArc_代码与体积精简审查报告_2026-12-18.md) 第 3.2 节及第十节的核对结论。要回答的问题：

1. MSVC Release 加 `/Gw` 能否缩小 exe？（核对认为 `/O2` 已含 `/Gy`、链接器默认 `/OPT:REF,ICF`，预期收益接近 0。）
2. MSVC / GCC 开 LTO（`CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=ON`）能省多少？（报告估算 100–450 KB，未实测。）
3. GCC 加 `-ffunction-sections -fdata-sections -Wl,--gc-sections` 能省多少？
4. vcpkg zstd 的旧格式解码器（`ZSTD_LEGACY_SUPPORT`）是否真的链进 exe，占多少？（报告说每个 exe 88,037 B，那是 `.obj` 大小，不是链接后的大小。）

## 实验设计

- 每组配置单独一个构建目录，与基线只差 Release 编译 / 链接参数；源码相同。
- 指标：`seedarc.exe` / `seedarc_gui.exe`（Windows）与 `seedarc`（Linux，原始与 `strip` 后）的字节数、`.text`（Linux）、构建警告行数、全量 CTest 结果（含 `golden.v1.*` 逐字节重现，确认归档输出不变）。
- 每组只构建一次：体积是确定量，不需要重复；构建时间只作参考，不是正式计时。
- **未测吞吐**：LTO 会改变代码生成，速度影响要在印度服务器上按正式计时规则测，本次没做。

## 代码、环境与输入

- 代码：`main` = `918dcd6`，Windows 侧工作区只多了本目录与 STATUS 一行登记（不影响构建）；Linux 侧为 WSL 分离 worktree，检出 `origin/main` = `918dcd6`，工作区干净。
- Windows：Windows 10 Pro 19045，AMD Ryzen 7 7840H，31 GB；MSVC 19.51.36243.0（VS 2026 Build Tools），CMake 4.4.3，预设 `msvc-vs2026-gui-release`（vcpkg 三元组 `x64-windows-static-md`，Qt 6.12.0 msvc2022_64）。
- Linux：WSL Ubuntu 26.04，16 线程，15 GB；GCC 15.2.0，预设 `gcc-linux-release`（仅 CLI）。
- 输入：仓库内测试与金样本，无外部数据。

## 复现命令

```powershell
# 仓库根目录；需要 SEEDARC_QT_ROOT 与 VCPKG_ROOT
pwsh -NoProfile -File research/experiments/20261218-slim-buildflags-main-001/run_msvc.ps1
```

```bash
# WSL，<worktree> 为检出同一提交的 Linux 原生目录
bash research/experiments/20261218-slim-buildflags-main-001/run_linux.sh <worktree>
```

脚本 SHA256：`run_msvc.ps1` `358C946E…`、`run_linux.sh` `B2E2464C…`（实际运行的版本；第一次 MSVC 运行因未设 `VCPKG_ROOT` 在 configure 失败，结果已丢弃，脚本随后加了 configure 失败即停）。

## 执行与原始结果

原始数据：[msvc-results.jsonl](msvc-results.jsonl)、[linux-results.jsonl](linux-results.jsonl)；各配置的 configure / build / ctest 日志（`*.log`，本机路径已替换为 `<repo>` / `<home>`）。Linux 日志留在 WSL 的 `/tmp/slim-*.log`，未拷回。

**MSVC（所有配置 0 警告，CTest 42/42）**

| 配置 | `seedarc.exe` | 相对基线 | `seedarc_gui.exe` | 相对基线 |
| --- | ---: | ---: | ---: | ---: |
| base（`/O2 /Ob2`） | 1,903,104 | — | 2,935,296 | — |
| `/Gw` | 1,903,104 | 0 | 2,935,296 | 0 |
| LTO | 1,853,440 | −49,664（−2.6%） | 2,941,440 | +6,144（+0.2%） |
| `/Gw` + LTO | 1,852,928 | −50,176（−2.6%） | 2,941,440 | +6,144（+0.2%） |

zstd 旧格式：四组的两个 `.map` 都含 `zstd_v05`、`zstd_v06`、`zstd_v07` 的代码（v01–v04 不在）。按 map 中公共符号地址差估算，base 的 `seedarc.exe` 约 53,408 B、`seedarc_gui.exe` 约 53,356 B 来自这三个目标文件（估算口径：同一目标文件的相邻符号地址之差之和，静态函数计入前一个公共符号，误差在千字节级）。

**GCC 15.2（所有配置 0 警告，CTest 40/40）**

| 配置 | `seedarc` 原始 | `strip` 后 | 相对基线（strip 后） | `.text` |
| --- | ---: | ---: | ---: | ---: |
| base（`-O3`） | 2,917,288 | 2,660,904 | — | 2,136,602 |
| `--gc-sections` | 2,843,512 | 2,599,448 | −61,456（−2.3%） | 2,083,447 |
| LTO | 2,585,488 | 2,353,688 | −307,216（−11.5%） | 1,852,455 |
| `--gc-sections` + LTO | 2,584,528 | 2,353,688 | −307,216（−11.5%） | 1,852,647 |

Linux 二进制同样含 76 个 `ZSTDv0*` 符号。

## 分析与结论

1. **`/Gw` 无收益**（0 字节），核对结论成立，不采纳。
2. **MSVC LTO 收益很小且不一致**：CLI 省 2.6%，GUI 反而大 0.2%（GUI 主体是 Qt Widgets 代码，跨单元内联反而增加体积）。单看体积不值得引入；是否采纳取决于吞吐实测。
3. **GCC LTO 收益明显**：CLI 省 307 KB（11.5%）；`--gc-sections` 单独省 61 KB，但与 LTO 叠加后不再有额外收益。Linux 只发 CLI，如果要做，只开 LTO 即可。
4. **zstd 旧格式确实链入**，每个 exe 约 53 KB（不是报告写的 88 KB）。`core/codec/solid.cpp` 本来就拒绝这些帧，用 overlay port 关掉 `ZSTD_LEGACY_SUPPORT` 能拿回这部分，代价是仓库里维护一个 vcpkg overlay port。
5. 所有配置的金样本重现测试都通过，即归档输出未因这些参数改变（在测试覆盖的范围内）。

限制：只测了体积；构建时间受同机其他负载影响，仅作参考；未测吞吐和峰值内存，未在 Clang 上测。

下一步（均需用户决定，属 B 级）：
- Linux CLI 开 LTO：先在印度服务器按正式计时比较 base 与 LTO 的压缩 / 解压吞吐，再决定。
- 关闭 zstd 旧格式：**用户 2026-12-18 决定暂缓（"先不急，先记录一下吧"）**。理由：每个 exe 约 53 KB，相对 32.5 MB 的 `dist/` 收益小；复制整个 vcpkg zstd port 做 overlay 要长期手工跟版本。读取侧已在 `core/codec/solid.cpp` 用 `ZSTD_getFrameHeader` 拒绝旧帧（已核对），所以这些代码执行不到，不是安全问题。将来要做时先试轻的路线：自定义 triplet 里只对 `PORT STREQUAL "zstd"` 追加 `-DZSTD_LEGACY_SUPPORT=OFF`（是否会被 port 自带选项覆盖未核实，需构建后看 map 里 `zstd_v05`–`v07` 是否消失），不行再考虑 overlay port；之后跑 `fuzz.replay.frame` 与全量 CTest。
- MSVC 不开 LTO、不加 `/Gw`。

## 独立验证与更正

尚未独立验证。
