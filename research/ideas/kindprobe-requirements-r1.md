# KindProbe 分大类任务书：先在 `main` 做，再搬到 `seedarc-r2.1`（kindprobe-requirements-r1）

2026-12-25，SeedArc v2 会话（Claude）编写，交给**在 KindProbe 仓库中独立工作的 Agent**。状态：任务书，尚未开工。

本文自成一体，执行者不需要读 SeedArc 的文件。“必须 / 不得”是硬性要求，“应当”是默认做法，偏离时在报告里说明。本文没有覆盖、又会影响第 4 节契约的事，**先问用户**。

## 0. 背景

- **KindProbe**：用户的 Rust 项目，离线、只读、按内容识别文件格式。`main` 自 `v0.2.1` 起冻结；`seedarc` 分支从它分出，已交付标签 `seedarc-r2`。
- **SeedArc**：用户的压缩工具（C++23）。它用 `seedarc-r2` 的 `rules.json` 判断哪些文件已经压缩过，直接存放。**旧包能不能重现，靠的就是这份规则不变。**
- **现在要什么**：打包窗口想在用户动手前，按文件构成推算“每一档大约多大、多快”。做法是事先把每一类文件测好，再按各类占的字节数相加。所以需要一个又快又稳的**分大类**。

用户 2026-12-25：“这些功能应该现在它的主分支上做完，然后再迁移到新的分支，叫 seedarc-r2.1 这种更好”。这一条**解除了 `main` 的冻结，但只限本任务**。

## 1. 要做的

| 编号 | 功能 | 必须吗 |
| --- | --- | --- |
| **A** | 每个文件归入一个大类 | 必须 |
| **B** | 容器里有多少字节是已经压缩过的 | 必须 |
| **C** | JPEG、ZIP 的编码细节 | 可选。A、B 交付后**先问用户**再做，不进 r2.1 |

**不做**：不判断“该存还是该压”，不估压缩率，不加阈值，不为了多认格式而加规则，不用机器学习。这些属于 SeedArc。

## 2. 工作规则

### Git

- 开工前看 `git status`。有用户没提交的改动，**停下来问**，不得覆盖、丢弃或暂存。
- 已有的标签和 `seedarc` 分支不得移动、改写或追加提交。
- 先在 `main` 上做（可以从 `main` 开功能分支，合并前问用户）。
- `main` 验收后，**从标签 `seedarc-r2` 指向的提交**建分支 `seedarc-r2.1`，不是从 `main` 建。
- **不得把 `main` 合并进 `seedarc-r2.1`。** 两边早已分家：分支删掉了主线的很多判别，又多了 `payload`、容器事实和导出工具。只搬本任务的代码，手工移植或挑拣提交，并在报告里写明搬了哪些。
- 交付标签叫 `seedarc-r2.1.0`，不与分支同名，免得 Git 分不清。有错就打 `seedarc-r2.1.1`，旧标签不动。
- 提交、推送、打标签都要用户同意。提交里不得有本机路径、凭据和个人数据。

### 安全和确定性

- 输入是不可信文件。所有读取有上限，长度和偏移用检查过的运算，任意输入不得 panic，不新增 `unsafe`。
- 结果只取决于文件内容、大小和文件名，不取决于时间、环境、语言区域、线程数、哈希表顺序和浮点运算。Windows 与 Linux、Debug 与 Release 必须相同。
- 不新增依赖，不联网下载，除非用户为那一次明确同意。
- 新增的解析进 fuzz，各跑至少 10 分钟；没法跑就写明原因，算未达成。

### 报告

只报告真正跑过的命令和结果。没跑的写“未运行”和原因。不得为了通过而删测试、放宽断言或关警告。

## 3. 功能的定义

### A. 大类

六个值，拼写固定：

| 值 | 含义 |
| --- | --- |
| `source_text` | 源码、脚本、文档、日志等文本 |
| `executable_lib` | 程序、库、目标文件、调试信息、字节码 |
| `structured` | JSON、XML、YAML、CSV、数据库等结构化数据 |
| `other_compressible` | 其他没有压缩过的，例如 WAV、BMP、未压缩的字体、磁盘镜像 |
| `compressed` | 主要内容已经压缩过，或已加密 |
| `unknown` | 只在中间步骤出现，最后结果里不得有 |

前五类与 SeedArc 正在进行的测量一致，**名字和附录里的归类都不得自行改动**；觉得哪一项归错了，写进报告问用户。

**大类与 `payload` 是两回事**：大类说“是哪种文件”，`payload` 说“里面压没压”。例如 PDF 的大类是 `compressed`，`payload` 仍是 `unknown`。不得为了让两者一致去改 `payload`。

要提供两种问法：

1. **只看文件名**（快）：不打开文件，只查附录的表。
2. **看内容**（准）：在现有识别的结果上得出，按下面的顺序：
   1. 认出了格式，并且不是文本：用该格式的大类。
   2. 是文本：文件名查到 `source_text` 或 `structured`，就用它；否则看内容，像 JSON 或 XML 就是 `structured`，其余是 `source_text`。
   3. 没认出格式：用文件名查到的类；查不到，就是 `other_compressible`。

看文件名的规则：

- 只取路径最后一段，只把 ASCII 的 `A`–`Z` 变小写。
- 先查复合后缀（例如 `.tar.gz`），再查最后一个点之后的扩展名。
- 没有点，或只有开头一个点（例如 `.gitignore`）：拿整个名字去查 `source_text` 的扩展名表和文件名表。
- 都查不到：`unknown`，交给上面的第 3 步；只看文件名的问法直接给 `other_compressible`。

文本里认 JSON 和 XML：只用 `head`，跳过 UTF-8 BOM 和空白。

- XML：以 `<?xml` 开头。
- JSON：以 `{` 或 `[` 开头，而且 `head` 是一段合法 JSON 的开头，其中至少有一个逗号或冒号。用有深度上限（64）的整数状态机，不建树，不递归。超过深度就当不是。
- YAML、TOML、CSV **不看内容猜**，太容易误认，只靠扩展名。

### B. 已压缩的字节数

每个文件给一个 `packed_bytes`：整数，或 null（不知道）。**不知道就给 null，不得估。**

| 情形 | `packed_bytes` |
| --- | --- |
| `limited` 为真 | null |
| `payload` 是 `compressed` | 文件大小 |
| `payload` 是 `none` | 0 |
| ZIP，`payload` 是 `mixed` | 已有的事实 `compressed_bytes` |
| PE 有附加数据 | `overlay_format` 的 `payload` 是 `compressed` 时为 `overlay_size`，否则 null |
| CFB / MSI | `cab_streams` 大于 0 时为 `cab_bytes`，否则 null |
| 其他 | null |

- 结果不得超过文件大小；超过说明数据不自洽，给 null。
- 这些事实 `seedarc-r2` 已经有了，B 在分支上主要是换算，不需要新的读取。
- `main` 上可能没有这些事实。缺的可以从 `seedarc` 分支移植过去；**如果移植量比 A、B 本身还大，停下来问用户**，B 可以只在分支上做。

### C. 编码细节（可选，先问）

供以后研究重压 JPEG 和 ZIP。只作事实，不影响 A、B。

- JPEG：基线、渐进还是其他编码；分量数；是不是算术编码。帧头不在 `head` 里就报受限。
- ZIP：用 Deflate 的条目数和字节数，与其他方法分开。

## 4. `seedarc-r2.1` 的契约

### r2 的三份文件一个字节都不许变

`seedarc/rules.json`、`seedarc/CHECKS.md`、`seedarc/vectors.jsonl` 必须与标签 `seedarc-r2` 里的**完全相同**，连 `rules.json` 的 `source` 字段也不更新。验收命令必须没有输出：

```text
git diff seedarc-r2 -- seedarc/rules.json seedarc/CHECKS.md seedarc/vectors.jsonl
```

这样 SeedArc 换用 r2.1 之后，打出的包保证与以前相同。若发现 r2 的规则有错，**写进报告，不要在这里改**。

### 新增的文件

| 文件 | 内容 |
| --- | --- |
| `seedarc/classes.json` | 大类表 |
| `seedarc/CLASSES.md` | 精确到字节的算法：A 的两种问法、JSON 状态机、B 的换算 |
| `seedarc/class-vectors.jsonl` | 测试向量 |

`classes.json` 按 RFC 8785 序列化，UTF-8，结尾不换行，只用整数：

```json
{
  "schema": "kindprobe-seedarc-classes/1",
  "classes_id": "sha256:…",
  "ruleset_id": "sha256:4331dcae7434bc3c15b2adaa871f3eccb0d25f516fd868c484cd975381d0b72c",
  "source": {"kindprobe": "<版本>", "commit": "<提交号>"},
  "classes": ["source_text", "executable_lib", "structured", "other_compressible", "compressed"],
  "formats": [{"id": "jpeg", "class": "compressed"}],
  "names": {
    "suffixes": [{"suffix": ".tar.gz", "class": "compressed"}],
    "extensions": [{"ext": ".rs", "class": "source_text"}],
    "exact": [{"name": "makefile", "class": "source_text"}]
  }
}
```

- `classes_id` 的算法与 `ruleset_id` 相同：去掉 `classes_id` 和 `source`，按 RFC 8785 序列化，取 SHA-256。
- `formats` 必须恰好覆盖 `rules.json` 的全部 563 个格式，按 `id` 排序。`text` 也要有一项，类为 `source_text`，但实际按 A 的第 2 步决定。
- `names` 的三个表各自排序，不得有重复。
- `CLASSES.md` 要写到：一个只看这份文档的 C++ 程序员，能写出结果完全相同的实现。

`class-vectors.jsonl` 每行一条，按 `name` 排序，字段沿用 r2 的向量，另加 `file_name`，`expect` 加 `class`、`class_by_name` 和 `packed_bytes`。至少覆盖：

- 附录的每一项各一条，只看文件名；
- 大小写、没有扩展名、只有开头一个点、多个点、中文文件名、空文件名、结尾是点；
- 名字与内容不符：叫 `.jpg` 的文本，叫 `.txt` 的 PE，没有扩展名的 JPEG；
- JSON 与 XML：正例、有 BOM、被 `head` 截断、嵌套过深、`[package]` 这样的 TOML 开头、只有 `{}`；
- B 的表格每一行，外加受限和不自洽的情形；
- 文件长度为 0、1，以及 `head` 的边界。

### 格式归类

563 个格式逐个归类，在 `CLASSES.md` 里给出表格。原则：

1. `payload` 是 `compressed` 的，类就是 `compressed`。
2. 附录里有对应扩展名的，与附录一致。
3. 程序、库、字节码归 `executable_lib`；数据库和表格数据归 `structured`。
4. 其余归 `other_compressible`。

第 1、2 条互相冲突的，或拿不准的，**单独列出来给用户看**，不要自己悄悄定。

扩展名相同不等于是同一种格式。例如 `.ts` 在附录里是 TypeScript 源码，格式 `ts` 却是 MPEG 视频流；`.dts` 是设备树源码，格式 `dts` 却是音频。这不算冲突：格式按它自己的内容归为 `compressed`，扩展名仍归 `source_text`，由“看内容”来分清。这两例都要有测试向量。

## 5. 验收

### `main`

- `cargo fmt --check`、`cargo clippy --all-targets --all-features -- -D warnings`、`cargo test --all-targets` 全过。
- 新功能只增不改：原有的识别结果、命令行输出和测试都不变。原来的输出格式若不容许加字段，先问用户，不得破坏正在使用它的项目。

### `seedarc-r2.1`

- 上面三条命令全过；r2 三份文件的 `git diff` 没有输出；r2 的 1386 条向量全过。
- 另写一个**独立的最小求值器**，只依据 `rules.json`、`CHECKS.md`、`classes.json` 和 `CLASSES.md`，不调用检测代码，新旧向量全部对得上。
- 导出两次逐字节相同；至少在一个平台实测，另一个没跑的写明。
- `main` 与 `seedarc-r2.1` 对附录每一项的“只看文件名”结果相同。
- **速度**（Release，写明机器）：只看文件名，10 万个名字应当在 0.2 秒内；看内容的问法，不得比 r2 多读任何字节。

### 交付

`seedarc/CHANGELOG.md` 追加一节：标签、提交号、`classes_id`、`ruleset_id`（写明未变）、新增内容、已知的误判。

## 6. 顺序

1. **S0**：读本文，查清 `main` 和 `seedarc-r2` 各有什么、差在哪里，跑一次基线测试，**先交一份短报告**：A、B 在 `main` 上各放在哪里，要移植多少。
2. **S1**：在 `main` 做 A 和 B，验收，交报告。
3. **S2**：用户同意后，建 `seedarc-r2.1`，移植，导出，独立核对。
4. **S3**：交报告，用户同意后打标签 `seedarc-r2.1.0`。
5. 问用户要不要做 C。

## 7. 必须先问用户的

- 提交、推送、合并、打标签，以及给 `main` 定新版本号。
- 新增依赖、`unsafe`、联网下载。
- 想改第 4 节的契约，或附录里的归类。
- r2 的三份文件非改不可。
- 本文前后矛盾，或照做会降低安全性。

## 附录：文件名归类表

取自 SeedArc 正在进行的测量（开跑前已冻结）。没有列出的，一律是查不到。

**复合后缀，一律 `compressed`**（7 个）：`.tar.br` `.tar.bz2` `.tar.gz` `.tar.lz4` `.tar.lzma` `.tar.xz` `.tar.zst`

**`compressed`**（80 个）：`.3gp` `.7z` `.aab` `.aac` `.ace` `.apk` `.appimage` `.arj` `.avi` `.avif` `.br` `.bz2` `.cab` `.cbr` `.cbz` `.crx` `.deb` `.djvu` `.dmg` `.docx` `.ear` `.egg` `.epub` `.flac` `.flv` `.gif` `.gz` `.heic` `.heif` `.ipa` `.jar` `.jfif` `.jpe` `.jpeg` `.jpg` `.jxl` `.lz4` `.lzh` `.lzma` `.lzo` `.m2ts` `.m4a` `.m4v` `.mkv` `.mov` `.mp3` `.mp4` `.nupkg` `.odp` `.ods` `.odt` `.oga` `.ogg` `.opus` `.pdf` `.pkg` `.png` `.pptx` `.rar` `.rpm` `.sarc` `.squashfs` `.tbz2` `.tgz` `.txz` `.tzst` `.vsix` `.war` `.webm` `.webp` `.whl` `.wma` `.wmv` `.woff` `.woff2` `.xlsx` `.xpi` `.xz` `.zip` `.zst`

**`executable_lib`**（36 个）：`.a` `.bc` `.beam` `.class` `.com` `.cpl` `.dbg` `.dex` `.dll` `.drv` `.dwo` `.dwp` `.dylib` `.efi` `.elf` `.exe` `.exp` `.ilk` `.ko` `.lib` `.node` `.o` `.obj` `.ocx` `.odex` `.pdb` `.pyc` `.pyd` `.pyo` `.res` `.rlib` `.rmeta` `.scr` `.so` `.sys` `.wasm`

**`structured`**（56 个）：`.accdb` `.arrow` `.avro` `.bson` `.cbor` `.cdx` `.csproj` `.csv` `.db` `.db3` `.dbf` `.dfa` `.feather` `.fsproj` `.fst` `.geojson` `.har` `.ics` `.json` `.json5` `.jsonc` `.jsonl` `.lock` `.mdb` `.msgpack` `.n3` `.ndjson` `.nt` `.nuspec` `.orc` `.parquet` `.pb` `.plist` `.pom` `.props` `.psv` `.rdf` `.sarif` `.sdb` `.spdx` `.sqlite` `.sqlite3` `.targets` `.toml` `.topojson` `.tsv` `.ttl` `.vbproj` `.vcf` `.vcxproj` `.xml` `.xsd` `.xsl` `.xslt` `.yaml` `.yml`

**`source_text`**（163 个）：`.1` `.2` `.3` `.4` `.5` `.6` `.7` `.8` `.ada` `.adb` `.adoc` `.ads` `.asciidoc` `.asm` `.awk` `.bash` `.bat` `.bazel` `.bib` `.bzl` `.c` `.capnp` `.cc` `.cfg` `.cjs` `.cl` `.clj` `.cljs` `.cls` `.cmake` `.cmd` `.conf` `.cpp` `.cs` `.csh` `.css` `.cts` `.cu` `.cuh` `.cxx` `.d` `.dart` `.def` `.diff` `.dockerignore` `.dts` `.dtsi` `.editorconfig` `.el` `.env` `.erl` `.ex` `.exs` `.f` `.f90` `.f95` `.fbs` `.fish` `.for` `.fs` `.gitattributes` `.gitignore` `.glsl` `.go` `.gql` `.gradle` `.graphql` `.groovy` `.h` `.hcl` `.hh` `.hlsl` `.hpp` `.hrl` `.hs` `.htm` `.html` `.hxx` `.idl` `.inc` `.info` `.ini` `.inl` `.ipp` `.java` `.jl` `.js` `.jsx` `.kconfig` `.ksh` `.kt` `.kts` `.less` `.lisp` `.log` `.lua` `.m` `.mak` `.man` `.map` `.markdown` `.md` `.mjs` `.mk` `.ml` `.mli` `.mm` `.mts` `.nim` `.nix` `.org` `.pas` `.patch` `.php` `.pl` `.pm` `.po` `.pod` `.pot` `.properties` `.proto` `.ps1` `.psd1` `.psm1` `.py` `.pyi` `.r` `.rb` `.rkt` `.rs` `.rst` `.s` `.sass` `.scala` `.scm` `.scss` `.sed` `.sh` `.snap` `.sql` `.stderr` `.stdout` `.sty` `.sv` `.svg` `.swift` `.tex` `.text` `.tf` `.thrift` `.tpp` `.ts` `.tsx` `.txt` `.v` `.vb` `.vhd` `.vhdl` `.vim` `.wgsl` `.xhtml` `.zig` `.zsh`

**整个文件名，`source_text`**（22 个）：`authors` `changelog` `changes` `copying` `credits` `dockerfile` `gemfile` `gnumakefile` `install` `justfile` `kconfig` `license` `maintainers` `makefile` `news` `notice` `patents` `procfile` `rakefile` `readme` `todo` `vagrantfile`

## 附：SeedArc 一侧的打算（执行者不用做）

- 把 r2.1 的新文件与原有的 r2 一起保存。**打包仍只用 `rules.json`**；大类先只用来摆默认位置，不影响包的内容。
- 以后若用大类决定怎么压（混用配方），会把当时的 `classes_id` 与新的映射修订锁在一起。
- 若 r2.1 来不及，SeedArc 先用附录的表，只看文件名。
