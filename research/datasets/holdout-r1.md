# holdout-r1

2026-12-06。五档与约束规则的**一次性正式评估集**，不用于任何调参。计划见 [holdout-r1](../ideas/holdout-r1.md)。建库和检查入口是 [holdout_r1.py](../scripts/holdout_r1.py)，机器可读信息在 [metadata.json](holdout-r1/metadata.json)。

来源由用户 2026-12-06 选定（"本机三处 + E 盘"）：本机 Music、Desktop、Downloads 和 E 盘。具体位置和排除的目录写在 git 忽略的 `research/local/holdout-r1/sources.json` 里，仓库只记它的 SHA256（`sources_json_sha256`）。

## 组成

| 池 | 文件 | 字节 | 组 | 不同内容 | 池内重复字节 | 最大文件 | 字节最多的扩展名 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| text | 26 704 | 536 870 891 | 205 | 23 640 | 32 637 153 | 100 683 627 | .svg、.txt、.v、.h、.dat |
| binary | 127 | 536 870 895 | 59 | 123 | 3 675 915 | 133 866 184 | .exe、.wav、.pdf、.msi、.dll |
| media | 179 | 536 869 641 | 40 | 171 | 54 380 226 | 34 659 823 | .flac、.png、.mp3、.7z、.zip |
| redundant | 26 | 536 709 588 | 24 | 24 | 193 544 | 85 233 516 | .ttf、.ttc、.otf |
| large | 1 | 2 147 483 648 | 1 | 1 | 0 | 2 147 483 648 | .vmem |
| 合计 | 27 037 | 4 294 804 663 | | | | | |

- 枚举了 435 263 个文件（约 1.14 TB），13 条排除项全部命中。
- text、binary、media、redundant 四个池各自正好填到 512 MiB 上限附近。每个池有 3 个组因超过 5 万个文件或 64 GiB 而没有读取。
- binary 池字节最多的是安装程序和 PCM 音频（`.wav` 含 NUL，按规则归为 binary）。
- **large 池只有 4 个候选**（1–2 GiB、扩展名不在 MEDIA 中），按哈希顺序取到的是一个 2 GiB 的虚拟机内存快照（`.vmem`），占满 2 GiB 上限。
  - 内存快照可能含有虚拟机里的密码和密钥。用户 2026-12-06 看过这一点后选择保留（"保留 .vmem"），之后会随数据上传到印度。
  - 这个池只代表"一个很大、内容很杂的二进制文件"，不代表磁盘镜像、tar 或 psd 等别的大文件。

## 规则（在任何压缩测量之前固定）

完整规则见脚本的文档字符串，也原样存在 metadata 的 `rules` 里。要点：

- 只收普通文件，不跟随符号链接和目录联接，空文件不收。
- **分类**：
  - 扩展名在 MEDIA 中的归 media（已压缩格式）；
  - 字体（`.ttf`、`.ttc`、`.otf`）归 redundant；
  - 其余文件读前 8 KiB：没有 NUL 且是合法 UTF-8 的归 text，否则归 binary。
- **抽取**：
  - 组是"根目录下的直接子项"。每个池按 `sha256("holdout-r1:<池>:<组>")` 排序，整组取用该类的文件（单文件不超过 128 MiB），池上限 512 MiB。
  - large 池收 1–2 GiB、扩展名不在 MEDIA 中的文件，按 `sha256("holdout-r1:large:<路径>")` 排序，上限 2 GiB。
- **与已有数据不相交**：内容 SHA256 出现在 `research/datasets` 下任何清单中的文件一律排除（全部 dev、留出和测试集，清单列在 metadata 的 `known_manifests`）。结果是排除 0 个。
- **整体不用的来源**（见 sources.json）：
  - 本仓库和它的另一个克隆；
  - 本机的 Rust 目录（dev 数据来自 cargo / rustup）；
  - vcpkg 安装目录（更早的留出集取自 vcpkg 一类安装目录）；
  - 一个环境变量备份目录（可能含凭据）；
  - 人名照片目录、个人文书；
  - 回收站和系统卷信息。
- **路径**：
  - 逐条通过 `seedarc_path_check`（ADR-0005），拒绝 0 条；
  - `casefold()` 冲突过滤，排除 0 条；
  - 整个数据集通过生产清单检查（`--manifest`）。
- 树的布局是 `<池>/<来源标签>/<原相对路径>`。

## 保存与检查

- 文件复制（保留 mtime）到 git 忽略的 `research/local/holdout-r1/files/`，复制后逐个核对 SHA256。
- 本地对照表 `research/local/holdout-r1/local-manifest.tsv` 记 id、树内路径和来源路径，不提交。
- 提交的各池 TSV 每行只有 `id`、大小、SHA256 和 12 位的组别名（组键哈希的前缀），不含路径和文件名。
- 建库用时 1 359 s。`python -I -B research/scripts/holdout_r1.py --check` 已通过（27 037 个文件，与已有数据集没有共享内容）。

## 限制

- 只代表这台电脑上的个人数据分布。text 池的组数多，其余几个池的组数少（redundant 24 组、large 1 个文件），单个组对结果的影响大。
- media 池以 FLAC 为主（约 78%）。
- 文件名和路径不公开，别人无法独立复现内容，只能核对哈希。
- 本数据集只评估一次，见计划 §2。评估之后不能再拿来调参。
