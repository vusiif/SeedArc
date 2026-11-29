# KindProbe `seedarc` 分支任务书（kindprobe-requirements-r0）

2026-11-29，SeedArc 主 Agent（Claude）编写，交给**在 KindProbe 仓库中独立工作的 Agent**。状态：任务书，尚未开工。

本文自成一体：执行者不需要读 SeedArc 的任何文件。文中的"必须 / 不得"是硬性要求；"应当"是默认做法，偏离时要在报告里说明理由。凡是本文没有覆盖、又会影响第 5 节接口契约的决定，**先问用户，不要自行决定**。

---

## 0. 背景

### 0.1 两个项目

- **KindProbe**：用户自己的 Rust 项目（GPL-3.0-or-later），离线、只读、按内容识别文件格式。主线已冻结在 `v0.2.1`（提交 `9c2d858`），继续服务它原来所属的项目。
- **SeedArc**：用户的另一个项目，一个 C++23 的压缩归档工具。它需要在压缩之前判断"这个文件值不值得压"：已经压缩过的 JPEG、FLAC、ZIP、7z 等直接原样存储，其余的才压缩。

### 0.2 用户的决定（2026-11-29，原话）

- "这是一个通用项目，你到时候可以给出我们seedarc的需求，我来进行针对性优化。"
- "建新的分支吧，kindprobe我基本已经冻结了，因为这个项目本身也是其他项目的一部分，它已经基本完成它的使命了。所以可以直接建一个分支，然后开始大胆地改动。"
- "kindprobe我打算让其他agent来做，独立于我们这个项目。"

### 0.3 已有的测量（SeedArc DEV-056）

测量对象是用户的一个真实下载目录：19 198 个文件，102 GiB。

- 57% 的字节用 LZMA 压缩省不到 2%，主要是 FLAC、7z、RAR、ZIP、MP3、PNG、OGG、MP4、tar.gz。
- 只按 KindProbe 识别出的**格式**决定存储，就能以 83 MiB 的体积损失跳过 49 GiB 的无效压缩。
- 还漏掉、误判的主要几类：
  - **安装程序**：PE 可执行文件后面附加了压缩数据，共 8.8 GiB，KindProbe 只报告 `pe`；
  - **ZIP / APK 里的存储条目**：例如一个 530 MB 的 APK 还能再压 9%；
  - **"类别"太粗**：Rust 的 `.rlib` 被识别为 `ar`，类别是 archive，但它没压缩过，能压到 23%；
  - **混合型文件**：光盘镜像、安装包里，压缩过和没压缩的区域混在一起。

这份任务书就是为了补上这些缺口，并让 SeedArc 能在 C++ 里**逐字节可复现地**重现 KindProbe 的判断。

---

## 1. 目标与非目标

### 1.1 目标

1. 在 `seedarc` 分支上，把 KindProbe 改造成 SeedArc 的"文件事实"参照实现：判断格式，并给出载荷压缩状态以及少量容器事实（第 4 节）。
2. 导出一份**冻结、可哈希的规则表**和一批**测试向量**（第 5 节），让 SeedArc 用一个很小的 C++ 匹配器复现同样的结果。
3. 每个交付版本都有稳定的标识，可以被 SeedArc 锁定（第 6 节）。

### 1.2 非目标（不得做）

- **不得做"存储还是压缩"的决定**，也不得加入任何阈值或偏好：这属于 SeedArc。KindProbe 只报告事实。
- 不得追求识别更多格式；覆盖面不是本任务的指标（第 4.5 节除外）。
- 不得改动 SeedArc 仓库，也不得假设能读到它。

---

## 2. 工作规则（硬性）

### 2.1 Git

- **只在 `seedarc` 分支上工作。** 它已在用户本地仓库从 `v0.2.1` 建好，未推送。
- **不得**在 `main` 上提交，不得改写 `main` 或任何标签的历史，不得删除或移动已有标签（包括 `v0.2.1`）。
- **不得**推送到任何远端，除非用户在聊天中明确同意那一次推送。
- 不得改写 `seedarc` 分支上已经交给用户的提交；如需修正，就追加新提交。
- 每个提交只做一件事，提交信息写清改了什么、为什么。不得提交生成的大文件、本机路径、凭据或个人数据。
- 开工前检查 `git status`。如果工作树里有用户未提交的改动，**停下来问用户**，不得覆盖、丢弃或暂存（stash）它们。

### 2.2 安全（KindProbe 处理的是不可信文件）

- 所有读取都必须有上限：保留 `BudgetReader` 的思路，任何新增的检查都不得无界读取、无界分配或无界递归。
- 解析代码对任意输入都不得 panic。偏移和长度的计算一律用检查过的运算（`checked_*` / `saturating_*` 等），越界就判为"不符合"，不得回绕。
- 不得新增 `unsafe`。如确有必要，先问用户，并写明理由和不变式。
- 保留并维护 fuzz 目标（`fuzz/fuzz_targets/`），新增的结构检查都要被 fuzz 覆盖。
- 主线若有安全修复，也要进入本分支（目前主线已冻结）。

### 2.3 确定性

- 识别结果和导出文件必须是输入字节的纯函数，不得依赖时间、环境变量、语言区域、线程数、文件路径或文件名（扩展名诊断已移除，见 3.2 节）、`HashMap` 的遍历顺序或浮点运算。
- 规则的匹配顺序必须是明确定义的全序（第 5.2 节）。
- 同一提交、同一输入，在 Windows 与 Linux、Debug 与 Release 构建下，结果必须相同。

### 2.4 依赖与许可

- 默认**只减不增**依赖。确需新增时，先问用户，并说明用途、许可和替代方案。
- 许可保持 GPL-3.0-or-later。从外部来源取得的签名或数据（例如 `tools/data/tika-mimetypes.xml`，Apache-2.0），必须在 `research/signature_sources.md` 中记录来源和许可；导出的规则表若含这类数据，要在 `seedarc/PROVENANCE.md` 中列明。
- 不得联网下载数据、样本或工具，除非用户为那一次下载明确同意。
- 导出 `ruleset_id` 要用的 SHA-256（2026-11-29 补充）：
  - 在 `seedarc-export` 里手写，纯 safe Rust，不引入 `sha2`。
  - 必须通过 FIPS 180-4 的标准向量：空串、`"abc"`、448 位那条、100 万个 `'a'`。
  - 至少一次用系统工具（`sha256sum` 或 `certutil`）对规范化后的字节做交叉核对，并写进报告。

### 2.5 诚实报告

- 只报告实际运行过的命令和实际得到的结果。测试、clippy、fuzz、跨平台核对没有运行的，要写"未运行"和原因。
- 不得为了让测试通过而删测试、放宽断言或关掉警告。确需改测试的，要说明它为什么本来就错了。
- 遇到本文与现实冲突（比如某个需求做不到、做了会不安全），停下来报告，不要悄悄绕开。

---

## 3. 第一步：裁剪

### 3.1 必须保留的能力

- **所有现有格式的识别都要保留**，包括格式 ID 和类别。裁掉的只是"更细的严格判别"，不是格式本身。
- `BudgetReader`、句柄级的普通文件核验，以及 fuzz 目标。
- 容器级识别：ZIP、CFB、RIFF、ISO-BMFF、Matroska、Ogg、tar、ar、ISO 9660 等。

### 3.2 可以删去的（删去，不必保留开关）

- OOXML / ODF / EPUB / APK / IPA / JAR 的严格判别（`[Content_Types].xml`、关系、根元素、清单）。这些文件统一报告为 ZIP 容器加第 4.3 节的条目统计。
  - 2026-11-29 已定：APK、JAR、DOCX 一律报告为 `zip`，不按内部条目名区分。SeedArc 只看条目统计。
- CFB 里 DOC / XLS / PPT 的严格判别（FIB、BIFF、流联动）。统一报告为 CFB 容器加第 4.4 节的事实。
- 文本子类型（JSON / YAML / TOML / CSV / TSV / XML / HTML / 各种源码语言、带 BOM 的 UTF-16）。统一报告为单一格式 `text`，`payload = none`。
  - `generated/` 里的纯文本格式规则（nmea、sp3、ihex、srec、xbm、gbr、kml、php、har、bib、sql、proto 等）也并入 `text`，原格式 ID 在报告里列出（2026-11-29 补充）。
- gzip 内部的嵌套判别（`archives/nested.rs`：`tar.gz`、`svgz`）以及 `flate2` 依赖。`tar.gz`、`svgz` 统一报告为 `gzip`，`payload = compressed`；删掉的格式 ID 要在报告和 `CHANGELOG.md` 里列出（2026-11-29 补充）。
- 扩展名诊断、推荐扩展名、扩展名映射表（`src/extension/`）。
- CLI 的多语言输出和人读的文本报告；CLI 只保留第 5 节导出工具需要的部分。
- 随之可能删去的依赖：`quick-xml`、`cfb`，以及 `zip` 中只为严格判别服务的部分。`serde` 和 `serde_json` 可以保留，用于导出。

### 3.3 验收

- `cargo fmt --check`、`cargo clippy --all-targets --all-features -- -D warnings`、`cargo test --all-targets` 全部通过。
- 每个 fuzz 目标都能编译，并各跑至少 10 分钟，没有崩溃。
  - 工具链（2026-11-29 补充）：本机和 WSL 都没有 nightly / `cargo-fuzz`。是否允许联网安装，**由用户决定**。
  - 用户同意的话：只装在用户级的 rustup 里（nightly、`cargo-fuzz`，`libfuzzer-sys` 从 crates.io 获取）；不用 sudo，不装系统包，不改 stable 默认工具链；把版本记进报告。
  - 用户不同意的话：可以做确定性变异测试，但必须写明"`cargo-fuzz` 未运行"及原因，**这一项验收算作未达成**。
- **不退化**：在 `fixtures/` 的全部样本上，以裁剪前（`v0.2.1`）为参照，逐文件比较"格式 ID 或其归并后的容器 ID"。凡是因为第 3.2 节的归并而改变的，要在报告里列出映射（例如 `docx → zip`）。其余任何变化都算退化，必须修复，或者报告给用户。

---

## 4. 第二步：要报告的事实

### 4.1 统一输出

每次识别都返回以下内容，字段名可以调整，但含义必须一致：

| 字段 | 含义 |
| --- | --- |
| `format` | 格式 ID，或 null（未识别） |
| `container` | 容器 ID，或 null |
| `payload` | `compressed` / `none` / `mixed` / `unknown`（4.2 节） |
| `limited` | 判断是否因读取额度不够而不完整（布尔值） |
| `facts` | 容器事实（4.3–4.4 节），没有就是空对象 |

### 4.2 载荷压缩状态

为**每一个**保留的格式给出 `payload`，并在 `seedarc/PAYLOAD.md` 中逐个列出理由（一行即可）。

- `compressed`：载荷整体已压缩或已编码到熵接近上限。例如 JPEG、PNG、GIF、WebP、MP3、AAC、Ogg/Vorbis/Opus、FLAC、MP4/MOV/MKV/WebM 的音视频流、ZIP（条目全部压缩时）、7z、RAR、gzip、xz、zstd、bzip2、lzip、cab、WOFF/WOFF2。
- `none`：载荷基本未压缩。例如 WAV（PCM）、AIFF、BMP、Netpbm、未压缩 TIFF、ar、tar、cpio、ISO 9660 本身的目录结构、ELF/Mach-O 的代码段。
- `mixed`：已知会混合两类区域。例如带附加数据的 PE（4.3 节）、ZIP 中既有存储条目又有压缩条目、ISO 镜像、MSI。
- `unknown`：无法判断，例如 PDF（取决于流过滤器）、SQLite、未识别。

一个格式的 `payload` 可以依赖它的事实，例如 ZIP 的条目统计。这时要写明判定规则，而且规则要在第 5 节的导出中可以复现。

已定的几个大户格式（2026-11-29 补充）：
- **PE**：
  - 没有附加数据：`none`。
  - 有附加数据：`mixed`，同时报告附加数据的事实。`payload` 不随 `overlay_format` 改变，怎么组合由 SeedArc 决定。
- **ZIP**：按字节判定，不按条目数判定，依次检查：
  1. `limited` 为真：`unknown`；
  2. 0 个条目：`none`；
  3. `stored_bytes == 0` 且有压缩条目：`compressed`；
  4. `compressed_bytes == 0`：`none`；
  5. 其余情况：`mixed`。
- **ISO 9660 镜像**：一律 `mixed`。

### 4.3 必须报告的容器事实

1. **ZIP 类**（ZIP、APK、JAR、DOCX 等所有以 ZIP 为容器的格式）：从中央目录读出
   - `entries`；
   - `stored_entries` 和 `stored_bytes`：method 0，按未压缩大小计；
   - `compressed_entries` 和 `compressed_bytes`：method ≠ 0，按压缩后大小计。

   中央目录必须完全落在 `tail` 内，或者落在第 5.3 节那一次专用的中央目录读取之内（上限 `budget.zip_directory_bytes`）；否则 `limited = true`，统计字段为 null，`payload = unknown`，不得估算。条目数、目录大小都要有上限（沿用 `max_entries`）。
2. **PE 附加数据（overlay）**：用节表算出最后一个节的结束位置。如果文件更长，报告
   - `overlay_offset`、`overlay_size`；
   - `overlay_format`：在 `overlay_offset` 处按本规则集识别出的格式（7z、zip、cab、NSIS、Inno Setup 等），或 null。

   节表必须完全落在头部额度内。识别附加数据需要的那一次额外读取，按第 5.3 节的"额外读取"规则进行。

### 4.4 应当报告的容器事实

3. **CFB / MSI**：根目录中名字或内容表明是 CAB 的流，报告它们的个数和总字节数。目录读取沿用现有的上限。
   具体做法（检查名 `cfb_cab_streams`，2026-11-29 补充，以这一段为准）：
   - **读取范围**：只读 `head` 内能访问到的 FAT 扇区和目录扇区。扇区大小只接受 512 和 4096。
   - **候选流**：在根目录的流中取最大的 2 个，大小相同时按目录项序号从小到大；mini stream 里的流不作候选。
   - **确认方式**：起始偏移 = (起始扇区 + 1) × 扇区大小，用第 5.3 节的额外读取探测流起点的 `MSCF` 头。**只认内容，不按流名判断。**
   - **事实**：`cab_streams` 和 `cab_bytes`（经 `MSCF` 确认的个数和字节数），`unprobed_candidates`（因额度不够而没有探测的候选数）。
   - **受限**：FAT 或目录链超出 `head`，或者 `unprobed_candidates > 0` 时，`limited = true`。
   - **payload**：`cfb` 的 `payload` 一律为 `unknown`。不另设 `msi` 格式；是否存储，由 SeedArc 根据 `cab_bytes` 决定。
4. **PDF**：可选。在额度之内数一下 `/FlateDecode`、`/DCTDecode` 等过滤器出现的次数，并标明"只看了头尾"。做不到可靠就不做，在报告里说明。

### 4.5 可以报告的（有余力再做）

5. ID3v2 / FLAC 元数据块（含封面图）的总长度。
6. 已压缩区域的偏移列表，有条目上限：PE 附加数据的区间、ZIP 各条目数据区的区间。

### 4.6 验收

- 每个事实字段都有正面、反面和边界测试：截断、偏移溢出、目录不在额度内、条目数超限、空 ZIP、只有附加数据没有节等。
- 新增的检查纳入 fuzz，各跑至少 10 分钟，没有崩溃。
- `seedarc/PAYLOAD.md` 覆盖每一个保留的格式。

---

## 5. 第三步：导出规则表和测试向量（接口契约）

这是 SeedArc 唯一依赖的东西，**改动契约要经用户同意**。导出物放在仓库的 `seedarc/` 目录下，提交进分支。

### 5.1 输入模型

识别必须只依赖下面三样（加上 5.3 节的额外读取）：

- `head`：文件的前 `min(size, H)` 字节；
- `tail`：文件的最后 `min(size, T)` 字节，文件很短时它和 `head` 可以重叠；
- `size`：文件长度。

`H` 和 `T` 写在规则表的 `budget` 里，**默认都是 65536**。如果某条现有规则必须看更远的位置（例如 ISO 9660 在偏移 0x8000 处），只要它仍在 `H` 以内就可以；超出的，要么改写成额外读取，要么在报告里列出并问用户。

### 5.2 `seedarc/rules.json`

- **序列化**：严格按 RFC 8785（JSON Canonicalization Scheme）写出，UTF-8，结尾不加换行，只用整数，不得出现浮点数。
- **规则集标识**：`ruleset_id = "sha256:" + 十六进制小写`，对**去掉 `ruleset_id` 和 `source` 两个字段之后**的对象做 RFC 8785 序列化，再取 SHA-256。同样的规则，不论在哪次提交、哪台机器上导出，标识都必须相同。
- **结构**（字段名可以细化，结构和含义不得变）：

```json
{
  "schema": "kindprobe-seedarc-rules/1",
  "source": {"kindprobe": "<版本>", "commit": "<提交号>"},
  "ruleset_id": "sha256:…",
  "budget": {"head": 65536, "tail": 65536, "extra_reads": 2, "extra_read_bytes": 4096,
             "zip_directory_bytes": 1048576},
  "formats": [{"id": "jpeg", "container": null, "payload": "compressed", "payload_from": null}],
  "rules": [
    {"order": 0, "id": "<稳定的规则 ID>", "format": "jpeg",
     "match": [{"at": "head", "offset": 0, "hex": "ffd8ff", "mask": null}],
     "check": null}
  ],
  "checks": [{"name": "zip_central_directory", "version": 1}]
}
```

- **匹配语义**：
  - 按 `order` 从小到大逐条尝试；
  - 一条规则的全部 `match` 项都成立，并且 `check`（如果有）通过，就命中；
  - **第一条命中的规则决定结果**，`order` 不得重复；
  - 一个 `match` 项成立的条件是：在 `head` 的 `offset` 处（或 `tail` 中从末尾倒数的 `offset` 处），有 `len(hex)/2` 个字节，按 `mask`（为 null 时视为全 `ff`）逐字节与 `hex` 相等。所需字节超出 `head` 或 `tail` 范围时，这一项不成立。
- **结构检查**（`check`）：只允许使用 `checks` 列表中的名字，而这个集合必须是封闭的。每个检查在 `seedarc/CHECKS.md` 中写出**精确到字节的算法**：
  - 读哪些字节、怎样做边界检查；
  - 什么情况下通过；
  - 它产生哪些事实（4.3–4.4 节）；
  - 它有哪些上限。

  写到的程度，要让一个只看这份文档的 C++ 程序员能写出结果完全相同的实现。检查的算法一旦改变，就要升 `version`。
- **现有的非掩码检测器**（2026-11-29 补充），按下面的顺序处理：
  1. 能改写成纯 `match` 的，就改写。例如 DMG 的 `koly` 在倒数第 512 字节处，用一条尾部规则即可。
  2. 改写不了的，做成命名检查。例如 `mp3_frame_sync`（MP3 必须保留）、`tar_header_checksum`、`text_utf8`。
  3. 启发式检查只能用整数规则，不得用浮点打分。两样都做不到的，就删掉，并在报告里列出删了什么。
- **`binary_not_ascii`**（2026-11-29 补充）：
  - 用整数规则精确定义：看哪一段字节、哪些字节值算"文本字节"、超过多少个非文本字节就判为二进制。
  - 用到短 ASCII 魔数的二进制规则（如 `"Cr"`、`"BD"`、`"850"`、`"ORC"`）都挂上这个检查，`order` 排在 `text` 规则之前。
  - 测试向量要包含"魔数相同但内容是纯文本"的反例。
- **由检查决定的 `payload`**（2026-11-29 补充，属于契约的结构细化，要写进 `CHANGELOG.md`）：
  - `formats[]` 增加字段 `payload_from`：取值是检查名（如 `"zip_central_directory"`、`"pe_overlay"`），没有就填 null。
  - 这类格式的 `formats[].payload` 填 `"unknown"`，作为检查没有执行或结果受限时的回退值。检查执行完、结果不受限时，由该检查按第 4.2 节给出 `payload`。
  - 不新增 `"dynamic"` 取值，输出里的 `payload` 仍然只有 4 种。
- `formats` 按 `id` 排序，`rules` 按 `order` 排序，`checks` 按 `name` 排序。

### 5.3 额外读取

有的检查需要读头尾以外的少量字节，例如 PE 附加数据起始处的魔数。规则如下：

- 一次识别最多 `budget.extra_reads` 次，每次最多 `budget.extra_read_bytes` 字节；
- 偏移必须只由 `head`、`tail`、`size` 确定性地算出，并在 `CHECKS.md` 中写明算法；
- 测试向量中要包含这些额外读到的字节（5.4 节）。
- **ZIP 中央目录的专用读取**（2026-11-29 补充）：
  - 每次识别最多读一次，最多 `budget.zip_directory_bytes` 字节，默认 1 MiB；它**不计入** `extra_reads`。
  - 偏移和长度只取自 `tail` 里的 EOCD；有 ZIP64 时取 ZIP64 EOCD。
  - 中央目录已经完全在 `tail` 内时，不做这次读取。
  - 超过上限，或者偏移、长度越界、不自洽时：`limited = true`。
  - 向量至少要覆盖三种情况：中央目录在 64 KiB 以内、在 64 KiB 到 1 MiB 之间、超过 1 MiB。

### 5.4 `seedarc/vectors.jsonl`

- 每行一个 JSON 对象，同样按 RFC 8785 写出，行与行之间用 `\n` 分隔，按 `name` 排序：

```json
{"name": "jpeg-baseline-1", "size": 1234,
 "head_hex": "…", "tail_hex": "…",
 "extra": [{"offset": 4096, "hex": "…"}],
 "expect": {"format": "jpeg", "container": null, "payload": "compressed", "limited": false, "facts": {}}}
```

- **覆盖面要求**：
  - 每个保留的格式至少 2 条：一条正面，一条"差一点就命中"的反面（例如魔数差一个字节、被截断）；
  - 每个结构检查至少 5 条：正面、截断、偏移溢出、超出额度、条目数超限；
  - 至少包含：文件长度为 0、1、3、`H − 1`、`H`、`H + T`、`H + T + 1` 的情形；两条规则都可能命中、需要靠 `order` 决定的情形。
- **来源**：`fixtures/` 中的样本，加上导出工具确定性生成的合成样本。不得放进来源不明或可能有版权问题的真实文件内容，样本应当是自己生成的，或者是已有的 fixtures。
- **期望值**由 Rust 参照实现算出。

### 5.5 导出工具

- `cargo run --release --bin seedarc-export -- <输出目录>` 生成 `rules.json` 和 `vectors.jsonl`。
- 同一提交运行两次，输出逐字节相同；Windows 与 Linux 上也逐字节相同（至少在其中一个平台实际验证，另一个没跑的要写明）。

### 5.6 独立核对（必须）

在 Rust 测试中写一个**独立的最小求值器**：
- 只依据 `rules.json`、`CHECKS.md` 和第 5 节的文字来实现；
- **不得调用**检测器代码；
- 把它跑在 `vectors.jsonl` 全部条目上，结果必须与 `expect` 完全相同；
- 同时把 Rust 参照实现跑在同样的头尾字节上，结果也必须相同。

这是 SeedArc 将来写 C++ 实现时的预演：如果它在 Rust 里都对不上，文档就还不够精确。

### 5.7 验收

- 5.5 和 5.6 的要求全部满足。
- `rules.json` 的规则数、格式数、检查数，以及 `vectors.jsonl` 的条目数，写进报告。

---

## 6. 版本与交付

- 每个交付点在 `seedarc` 分支上打一个**附注标签** `seedarc-rN`（N 从 1 开始），**打标签前要经用户同意**。标签一旦打出就不得移动或重用；有错误就打 `seedarc-r(N+1)`。
- 每次交付在 `seedarc/CHANGELOG.md` 中追加一节，写明：
  - 标签；
  - 提交号；
  - `ruleset_id`；
  - 与上一版相比，规则、格式、检查和契约有哪些变化；
  - 这些变化是否会改变已有测试向量的期望结果。会改变的，要逐条列出。
- `schema` 的版本号只在第 5 节的结构或语义改变时才升。改动规则或检查，只会改变 `ruleset_id` 和检查的 `version`。

---

## 7. 工作顺序与汇报

1. **S0 开工**：读本文；确认处在 `seedarc` 分支、工作树干净；运行一次 3.3 节的测试命令，记下基线结果。
2. **S1 裁剪**：第 3 节。
3. **S2 事实**：第 4 节。
4. **S3 导出**：第 5 节。
5. **S4 交付**：第 6 节。打标签之前，向用户提交报告并请求同意。

每完成一步，向用户报告：
- 做了什么；
- 实际运行的命令和结果，没运行的写原因；
- 偏离本文的地方和理由；
- 还没解决的问题；
- 下一步。

报告的可信度比进度重要。

---

## 8. 需要先问用户的情况（不得自行决定）

- 新增依赖、新增 `unsafe`、联网下载、推送、打标签。
- 某条现有规则在 `H = T = 64 KiB` 的输入模型下做不到。
- 某个格式的 `payload` 归类拿不准，而它在 0.3 节列出的数据里占比很大（FLAC、PE、ISO、ZIP、MP3、PNG）。
- 想改动第 5 节的接口契约。
- 发现本文要求之间互相矛盾，或者照做会降低安全性。

---

## 附：SeedArc 一侧的计划（供参考，执行者不必实现）

- SeedArc 按自己的 third_party 规范，记录所用的 `seedarc-rN` 标签、提交号和 `ruleset_id`，并把 `rules.json`、`CHECKS.md`、`vectors.jsonl` 随仓库保存。
- 它用一个 C++23 的小匹配器读取 `rules.json`，实现 `CHECKS.md` 中的检查，并用 `vectors.jsonl` 做测试。
- "存储还是压缩"由 SeedArc 的分类器修订和策略种子的偏好档决定，例如"省不到多少才存储"的阈值，不在 KindProbe 中。
