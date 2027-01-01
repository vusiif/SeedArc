# SeedArc

Seed-Driven Adaptive Compression：使用 C++23 开发的实验性文件与目录混合压缩项目。

基于成熟压缩库，通过版本化种子映射生成策略，研究在有限预算内能否缩小**完整归档**。种子不是文件内容或加密密钥。五个档位的体积和时间已经实测过；按预算自动搜索种子还没有做。

## 状态与文档

**当前进度以 [STATUS.md](STATUS.md) 为准**，本节只做简述。项目处于 Alpha。早期的分块归档容器（M1–M3）已于 2026-12-02 删除；种子驱动的固实配方格式已按[搬进 core 的计划](docs/core-port-plan.md)移入 `libseedarc`（P2），CLI 的 `compress`、`describe`、`verify`、`extract` 在这个格式上可用（P3）。格式版本 1 已于 2026-12-10 冻结（[ADR-0017](docs/decisions/0017-freeze-format-version-1.md)）：v1 包承诺永远能解，以后改格式只出新版本。2026-12-19 标记版本 **v1.0.0**（[发布说明](docs/release-notes/v1.0.0.md)）：格式 v1 与五档配方定型，软件本身仍是 Alpha，C++ 接口和 CLI 输出还会变，**重要数据请另留备份**。2026-12-24 发布 **v1.1.0**（[发布说明](docs/release-notes/v1.1.0.md)）：归档格式不变，Windows 界面重做，新增[安装包](https://github.com/vusiif/SeedArc/releases/tag/v1.1.0)和右键菜单，能解压和制作 zip、7z、tar 等格式（RAR 只能解压）。同日发布 **v1.1.1**（[发布说明](docs/release-notes/v1.1.1.md)、[安装包](https://github.com/vusiif/SeedArc/releases/tag/v1.1.1)）和 **v1.1.2**（[发布说明](docs/release-notes/v1.1.2.md)、[安装包](https://github.com/vusiif/SeedArc/releases/tag/v1.1.2)），只修问题。2026-12-27 发布 **v1.1.3**（[发布说明](docs/release-notes/v1.1.3.md)、[安装包](https://github.com/vusiif/SeedArc/releases/tag/v1.1.3)）：修问题，换了安装向导。2026-12-31 发布 **v1.1.4**（[发布说明](docs/release-notes/v1.1.4.md)）：修问题。2027-01-01 发布 **v1.1.5**（[发布说明](docs/release-notes/v1.1.5.md)、[安装包](https://github.com/vusiif/SeedArc/releases/tag/v1.1.5)）：修问题。

在项目根目录使用 MSVC / VS 2026 构建。这套预设要用 CMake 4.2 或更新的版本（VS 2026 的生成器从 4.2 起才有），并先把 `VCPKG_ROOT` 指向本机的 vcpkg：

```powershell
$env:VCPKG_ROOT = '<vcpkg 所在文件夹>'
cmake --preset msvc-vs2026-debug
cmake --build --preset msvc-vs2026-debug --parallel
ctest --preset msvc-vs2026-debug
./build/msvc-vs2026-debug/cli/Debug/seedarc.exe --help
```

```text
seedarc compress <输入>... -o out.sarc [--tier smallest|smaller|medium|faster|fastest [约束] | --recipe <配方>]
                 [--jobs N|auto] [--memory-budget <字节>] [--max-files N] [--exact-times]
seedarc compress <输入>... -o out.zip [--format zip|7z|tar|tar.gz|tar.bz2|tar.xz|tar.zst|gz|bz2|xz|zst] [--tier ...] [--jobs N|auto] [--max-files N]
                 [--encrypt [--encrypt-names] [--password-stdin]]
seedarc append out.sarc <输入>... -o new.sarc [--into <包内文件夹>] [同上的 --tier / --recipe 与选项]
seedarc consolidate out.sarc -o new.sarc [--tier ... | --recipe ...] [--jobs N|auto] [--memory-budget <字节>] [--max-files N]
seedarc splice a.sarc b.sarc... -o new.sarc [--check] [--json] [--jobs N|auto] [--memory-budget <字节>]
seedarc split out.sarc --generations <i,j,...> -o new.sarc [--check] [--json] [--jobs N|auto] [--memory-budget <字节>]
seedarc remove out.sarc <路径>... -o new.sarc [--check] [--json] [--jobs N|auto] [--memory-budget <字节>]
seedarc describe out.sarc
seedarc list <归档> [--name-encoding <编码>] [--password-stdin]
seedarc verify out.sarc [--jobs N|auto] [--memory-budget <字节>]
seedarc extract out.sarc -o <新目录> [--max-output <字节>] [--no-recheck] [--jobs N|auto] [--memory-budget <字节>]
                [--name-encoding <编码>] [--password-stdin] [<路径>...]
```

以 `-` 开头的路径写在 `--` 之后，例如 `seedarc extract out.sarc -o dir -- -name.txt`。

- 输入可以是文件或目录，可以给多个。只给一个目录时，包里存的是目录里面的内容（路径从目录下一层算起）；只给一个文件，或给多个输入时，每个输入以自己的名字放在包的顶层（目录的内容在 `名字/` 下面，空目录也保留）。两个输入同名或只差大小写时拒绝；输入的先后顺序不影响归档字节。
- 不写 `--tier` / `--recipe` 时用 `medium`。约束 `--fast-decode`、`--max-extract`、`--max-decode-memory`、`--max-pack-memory` 按固定规则改档位的配方，满足不了就不打包。
- `--jobs`、`--memory-budget` 只影响速度和内存，不改变归档字节。extract / verify 默认 `--jobs auto`。
- `extract` 默认在新目录启用前把写出的每个文件重新读一遍、和归档的校验和比对；`--no-recheck` 跳过这次重读（印度 Linux 上重读占解压时间的 22–36%；Windows 本机写文件本身更慢，三轮粗测看不出差别）。解码出的数据在写出前照样校验，写出的文件名、大小、链接数照样检查。
- `--max-files` 限制打包的文件与空目录数（默认 200 万，最多 400 万）。
- 修改时间默认取整到 100 ns，这样 Windows 和 Linux 打出的字节相同；`--exact-times` 保留文件系统给出的全部纳秒。
- `append` 写出新包：旧包原样保留，再加一代新文件，路径重复会被拒绝。`consolidate` 把所有代重新打成一代。`splice` 把几个包的代按顺序原样拼进一个新包，`split` 把选中的代原样拆进一个新包；两者都不重新压缩。`remove` 写出去掉给定路径的新包。这三个命令的 `--check` 只检查、不写出。
- `list` 只读索引，列出每个文件的大小、修改时间、所在的代和帧，以及单独取出它要解压多少字节。`extract` 后面给出路径时只取这些文件或目录。
- 输出不覆盖已有文件或目录，失败不留半成品；空目录会记录，符号链接 / 重解析点拒绝。
- 其他程序的归档（[ADR-0023](docs/decisions/0023-foreign-archive-formats.md)、[ADR-0024](docs/decisions/0024-rar-extraction-unrarun.md)）：`list` / `extract` 按内容识别 zip、7z、tar、gz、bz2、xz、zst 和 RAR 1.5–7，可以整包解压，也可以只解指定的路径，规则与 .sarc 相同（不覆盖、路径与资源上限）。`compress` 按输出名（`.zip`、`.7z`、`.tar.gz` / `.tgz` 等）或 `--format` 写这些格式，档位决定级别，权限记为 0644 / 0755；gz / bz2 / xz / zst 只放一个文件。RAR 永远只解压。图形界面也有同样的功能。`--format sarc` 可以让任何名字的输出都是 .sarc。
- 加密只用于其他程序的格式，`.sarc` 不加密。zip 和 7z 可以用 `--encrypt` 加密（AES-256），7z 还可以用 `--encrypt-names` 连文件名一起加密；zip 的文件名和大小仍看得见。密码在终端里输入，不显示；`--password-stdin` 改从标准输入的第一行读。密码不能写在命令行参数里。
- 外来 zip 里没标明编码的文件名会自动猜；猜错时用 `--name-encoding` 指定 `utf-8`、`gbk`、`big5`、`shift_jis`、`euc-kr` 或 `cp437`。
- 完整说明见 `seedarc --help`。

Release 将上述 preset 名替换为 `msvc-vs2026-release`，可执行文件位于对应目录的 `cli/Release/`。GCC / Clang 用法及检查命令见[开发环境](docs/development.md)，各里程碑验证记录由 STATUS 链接。

**加固编译选项（自己编译、尤其要解压来路不明的归档时建议确认）**：这些选项不修正 bug，而是让潜在的内存错误更难被利用（多半变成程序直接退出）。Linux 上项目的 CMake 不显式添加它们，因为常见工具链大多已默认开启；MSVC 的 `/guard:cf` 从 v1.0 起由 CMake 默认加上（见下）。
- Ubuntu 的 GCC（实测 24.04 的 GCC 14）：默认已开 `_FORTIFY_SOURCE=3`、`-fstack-protector-strong`、`-fstack-clash-protection`、`-fcf-protection`、PIE、`-z relro -z now`。显式写出后编出的程序逐字节相同，无需再加。
- 其他发行版的 GCC 或自己安装的 Clang 未必默认开启，可以在配置时补上：

  ```sh
  cmake --preset gcc-linux-release \
    -DCMAKE_C_FLAGS="-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -fcf-protection=full -fPIE" \
    -DCMAKE_CXX_FLAGS="-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -fcf-protection=full -fPIE" \
    -DCMAKE_EXE_LINKER_FLAGS="-pie -Wl,-z,relro -Wl,-z,now"
  ```

  用 `readelf -h -l -d` 可以核对：类型应为 `DYN`，并有 `GNU_RELRO` 和 `BIND_NOW`。
- MSVC 默认已开 ASLR（`/DYNAMICBASE`）、DEP（`/NXCOMPAT`）和 `/GS` 栈保护。从 v1.0 起，本项目在 MSVC 下默认开启控制流防护 `/guard:cf`（选项 `SEEDARC_MSVC_GUARD_CF`，默认 `ON`；`msvc-fuzz` 预设关闭）：本机粗测打包慢约 1–2%，解压和 verify 无差别。vcpkg 的 zstd、liblzma 没有用它重编。用 `dumpbin /headers /loadconfig seedarc.exe` 核对：DLL characteristics 里应有 `Control Flow Guard`，load config 的 Guard Flags 里有 `CF instrumented`。
- 依据：[review-followup 实验记录](research/experiments/20261214-review-followup-main-001/record.md)。

- [开发计划](docs/development-plan.md)
- [当前进度与协作交接](STATUS.md)
- [研究归档](research/README.md)：探索思路、配置、数据集清单、实验记录、基准和分析脚本。
- [第三方源码](third_party/README.md)：来源、版本、许可与本地修改约定。
- [架构](docs/architecture.md)与[开发环境](docs/development.md)
- [归档要求](docs/archive-format.md)与[确定性](docs/reproducibility.md)
- [安全](docs/memory-safety.md)与[测试](docs/testing.md)
- [Agent 约定](AGENTS.md)与[执行流程](docs/agent-workflow.md)
- [用户想法](docs/users_idea/)：开发时检查更新并评估，包含[历史构想](docs/users_idea/SeedPack_项目设计方案_v2.md)和[结构化种子草案](docs/users_idea/SeedArc_结构化种子设计草案.md)。当前统一命名为 SeedArc。

远程仓库：<https://github.com/vusiif/SeedArc>。

## 许可证

SPDX-License-Identifier: GPL-3.0-or-later

SeedArc is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version.

SeedArc is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
SeedArc. If not, see <https://www.gnu.org/licenses/>.

完整正文见 [LICENSE](LICENSE)。第三方依赖保留各自许可证与版权声明，引入时单独核对。
