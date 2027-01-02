# SeedArc

<img src="installer/images/icon-250.png" width="72" align="right" alt="">

**压得快，还是压得小？拖一下就行。** SeedArc 是免费开源的压缩软件。它把“要等多久”和“压缩包多大”做成连在一起的两条滑杆：你拖一条，另一条跟着动，停在你觉得划算的地方就好。

[官网](https://icelolly.org/zh/seedarc/) · [下载 Windows 安装包](https://github.com/vusiif/SeedArc/releases/latest) · [反馈问题](https://github.com/vusiif/SeedArc/issues) · [English](#english)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/window-dark.webp">
  <img src="docs/images/window-light.webp" alt="SeedArc 打开一个压缩包，用缩略图显示里面的照片，右侧预览选中的一张">
</picture>

> **软件还在 Alpha 阶段。** 现在做的 `.sarc` 以后的版本都能打开，但界面和命令行还会变。重要的数据请另外留一份备份。

## 能做什么

- **自己选快慢和大小**：11 个位置，其中五个有名字（极速、较快、均衡、较小、最小）。开始之前先试压一小部分，估出大约压到多大。
- **不解压就能看**：列表、缩略图、空间图随时切换，图片和文字直接预览。
- **直接修改 `.sarc`**：拖进来就是添加，也能删除和撤销，还能回头看每次添加之后的样子。
- **打开常见格式**：见下表。没标明编码的中文、日文、韩文文件名会自动猜。
- **不联网**：不收集也不上传任何信息。

| 格式 | 打开和解压 | 制作 | 加密码 | 直接修改 |
| --- | --- | --- | --- | --- |
| .sarc | 能 | 能 | 不能 | 能 |
| zip、7z | 能 | 能 | AES-256 | 不能 |
| tar、tar.gz、tar.bz2、tar.xz、tar.zst | 能 | 能 | 不能 | 不能 |
| gz、bz2、xz、zst | 能 | 只能放一个文件 | 不能 | 不能 |
| RAR 1.5–7 | 能，包括分卷和加密的 | 不能 | 不能 | 不能 |

## 安装

- **Windows 10 1809 或更新，64 位**：到[官网](https://icelolly.org/zh/seedarc/#download)或[发布页](https://github.com/vusiif/SeedArc/releases/latest)下载安装包。安装包没有数字签名，Windows 可能会拦一下：点“更多信息”，再点“仍要运行”。发布页上有 SHA256 可以核对。
- **Linux**：只有命令行，没有现成的程序，要[自己编译](#从源码编译)。

界面目前只有中文。每一版改了什么，见[发布说明](docs/release-notes/)。

## 命令行

```powershell
seedarc compress 照片 -o 照片.sarc --tier smaller
seedarc list 照片.sarc
seedarc verify 照片.sarc
seedarc extract 照片.sarc -o 解出来的照片
```

档位从快到小是 `fastest`、`faster`、`medium`、`smaller`、`smallest`，不写就是 `medium`。已有的文件不会被覆盖。Windows 上要在任意位置使用，安装时勾选“把命令行程序 seedarc 加入 PATH”（默认不勾）。全部命令和选项见[命令行用法](docs/cli.md)。

## Seed 是什么

Seed 是一个数字，写在 `.sarc` 里，决定这批文件怎么压：用哪种算法（Zstandard 或 LZMA2）、压多狠、怎么分组。在滑杆上选位置，其实就是在选 Seed。

文件（连同名字和修改时间）和 Seed 都相同，同一版 SeedArc 压出来的包就一模一样，在 Windows 和 Linux 上也是如此。Seed 不是密码，也不能凭它变出文件。

格式版本 1 已于 2026-12-10 [冻结](docs/decisions/0017-freeze-format-version-1.md)：这种包以后永远能解，要改格式只会出新版本。

## 从源码编译

需要支持 C++23 的编译器、CMake 和 [vcpkg](https://github.com/microsoft/vcpkg)。Windows 用 Visual Studio 2026 时，CMake 要 4.2 或更新：

```powershell
$env:VCPKG_ROOT = '<vcpkg 所在文件夹>'
cmake --preset msvc-vs2026-release
cmake --build --preset msvc-vs2026-release --parallel
ctest --preset msvc-vs2026-release
./build/msvc-vs2026-release/cli/Release/seedarc.exe --help
```

这样编出的是命令行。图形界面见 [gui/README](gui/README.md)，Linux、Clang 和加固选项见[开发环境](docs/development.md)。

## 更多文档

- 使用：[命令行用法](docs/cli.md)、[发布说明](docs/release-notes/)
- 格式与设计：[归档格式](docs/archive-format.md)、[确定性](docs/reproducibility.md)、[架构](docs/architecture.md)、[设计决定](docs/decisions/)
- 安全与测试：[内存与路径安全](docs/memory-safety.md)、[测试](docs/testing.md)
- 开发：[当前进度](STATUS.md)、[开发计划](docs/development-plan.md)、[研究记录](research/README.md)、[第三方源码](third_party/README.md)、[Agent 约定](AGENTS.md)

## English

SeedArc is a free, open-source file archiver for Windows with linked time and size sliders: drag one, the other moves, and you stop where the trade looks right. It previews and edits its own `.sarc` archives, and opens zip, 7z, tar, RAR and more. The same files with the same Seed give the same archive, byte for byte, on Windows and Linux.

It is alpha software, so keep another copy of anything important. The app's interface is in Chinese; the command line is in English and also builds on Linux.

[Website](https://icelolly.org/en/seedarc/) · [Download](https://github.com/vusiif/SeedArc/releases/latest)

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
