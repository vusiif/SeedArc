# 命令行用法

`seedarc` 命令行在 Windows 和 Linux 上都有，Windows 安装包里带着它。简短介绍见 [README](../README.md)；以程序自己的 `seedarc --help` 为准。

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
- 其他程序的归档（[ADR-0023](decisions/0023-foreign-archive-formats.md)、[ADR-0024](decisions/0024-rar-extraction-unrarun.md)）：`list` / `extract` 按内容识别 zip、7z、tar、gz、bz2、xz、zst 和 RAR 1.5–7，可以整包解压，也可以只解指定的路径，规则与 .sarc 相同（不覆盖、路径与资源上限）。`compress` 按输出名（`.zip`、`.7z`、`.tar.gz` / `.tgz` 等）或 `--format` 写这些格式，档位决定级别，权限记为 0644 / 0755；gz / bz2 / xz / zst 只放一个文件。RAR 永远只解压。图形界面也有同样的功能。`--format sarc` 可以让任何名字的输出都是 .sarc。
- 加密只用于其他程序的格式，`.sarc` 不加密。zip 和 7z 可以用 `--encrypt` 加密（AES-256），7z 还可以用 `--encrypt-names` 连文件名一起加密；zip 的文件名和大小仍看得见。密码在终端里输入，不显示；`--password-stdin` 改从标准输入的第一行读。密码不能写在命令行参数里。
- 外来 zip 里没标明编码的文件名会自动猜；猜错时用 `--name-encoding` 指定 `utf-8`、`gbk`、`big5`、`shift_jis`、`euc-kr` 或 `cp437`。
- 完整说明见 `seedarc --help`。
