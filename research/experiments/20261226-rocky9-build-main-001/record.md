# 20261226-rocky9-build-main-001：v2 在 Rocky Linux 9 上编译和测试

2026-12-26，v2 会话（Claude）。状态：**完成，全部通过。** 用户同意安装编译工具、同意上传源码。

## 问题

SeedArc v2 换到红帽系、较旧的系统库（glibc 2.34）和更新的 Clang 上，能不能编译、测试通过，打出来的包是否仍逐字节相同。这台机器计时波动大，不测速度。

## 环境和输入

- 机器 `rocky9`：Rocky Linux 9.9，Linux 5.14，AMD EPYC 7K62，4 个逻辑处理器，3.6 GiB 内存加 4 GiB 交换空间，ext4，SELinux 关闭。
- GCC 14.2.1（gcc-toolset-14）、Clang 22.1.8（用 GCC 14 的标准库）、CMake 3.31.8、Ninja 1.10.2。
- 源码：`v2` 的 `143d3ac`，`git archive` 导出（LF 换行），只含 `core`、`cli`、`tests`、`fuzz`、`third_party` 和构建文件。
- zstd 1.5.7、liblzma 5.8.4、libsodium 1.0.22 都在这台机器上从源码编，静态库，没有打 vcpkg 的补丁。
- 比对用的脚本和输入，与印度任务 `20261225T084118Z-7a0e3841` 相同；那次测的核心和命令行代码就是后来的 `b29bbf7`，到 `143d3ac` 没有再改。

## 结果

| 轮次 | 测试 | 编译警告 |
| --- | --- | --- |
| GCC 14 Release（带 LTO） | 55 项全过 | 1 条，在测试代码 |
| Clang 22 Release | 55 项全过 | 0 |
| GCC 14，ASan + UBSan | 55 项全过，没有报错 | 2 条 |

- **打包结果**：`pack_bytes.py` 的 125 行输出（五档，格式版本 1 和 2，追加、小块、分卷、恢复数据，加密后再解开）与印度那次**逐行相同**。
- Release 的警告：`tests/solid_archive_tests.cpp:269`，`-Wstringop-overflow`。GCC 担心 `crc_twin` 收到空数据；ASan 那轮实跑没有越界。没有改。
- ASan 的两条：GCC 14 标准库里的 `-Warray-bounds`，和 `third_party/unrarun` 的 `-Wsign-conversion`。印度那次也有这两处。

## 在 XFS 上再跑一遍

同一天，用户同意后，在这台机器上用一个 4 GiB 的文件做成临时 XFS 盘（`mkfs.xfs` 默认选项，loop 挂载），源码、构建目录和 `TMPDIR` 都放在上面，GCC 14 Release 重新编译。

- 55 项测试全过；`seedarc` 与 ext4 上编出的逐字节相同。
- `pack_bytes.py` 的 125 行输出与 ext4 上相同。同一批输入文件，两个文件系统列目录的顺序不同（逐目录 `ls -U` 的 SHA-256 不同），所以这次比对确实换了枚举顺序。
- 跑完已卸载并删除。没有测真实磁盘上的 XFS、断电和写满。

## 没有做的

TSan、模糊测试、打开 SELinux、界面。只证明在这台机器上重新编译后结果相同；没有把别的系统编好的程序拿来运行。原始日志留在服务器上，没有取回。
