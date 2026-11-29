# SeedArc 对 KindProbe 的需求（kindprobe-requirements-r0）

2026-11-29，主 Agent（Claude）整理。状态：**需求清单，供用户在 KindProbe 中针对性优化**；SeedArc 尚未接入 KindProbe。

背景：用户说"这是一个通用项目，你到时候可以给出我们seedarc的需求，我来进行针对性优化"。依据是 [DEV-056](../experiments/20261129-store-class-main-001/record.md) 在用户 `Downloads`（102 GiB）上的测量。

**分工原则**：KindProbe 报告**事实**（是什么格式、里面有没有已压缩的数据、在哪里）；SeedArc 根据这些事实和策略种子的偏好档**决定**存储还是压缩。"格式 → 存储 / 压缩"的映射表放在 SeedArc 的分类器修订里，不放进 KindProbe。

## 必需（接入前要有）

1. **冻结、可标识的规则集**
   - 每个发布版本带一个稳定的规则集标识，例如版本号加规则表哈希，可以通过 API 读出。
   - 同一规则集、同一输入，结果必须完全相同。
   - 原因：分类结果会改变 SeedArc 的归档字节，严格版种子要能锁定"分类器修订"（policy-layers §0、§3.1）。KindProbe 继续加规则没有问题，只要旧规则集能被精确复现或被固定为快照。
2. **给 C / C++ 用的接口**，二选一：
   - 一个小而稳定的 C ABI，例如 `kp_detect_slices(head, head_len, tail, tail_len, file_size, &result)`：不分配内存，线程安全，读取量由调用方给定；
   - 或者一个便于移植成 C++ 的子集：只包含压缩相关的格式签名和少量结构检查，不需要 OOXML / CFB 的严格判别。
   - SeedArc 打包时已经在读文件，所以最好能直接传入调用方已有的头尾字节，不必再由 KindProbe 打开文件。
3. **读取上限可以由调用方设定**：保持现有的 `BudgetReader` 思路。SeedArc 会给每个文件一个很小的固定读取额度，例如头部 64 KiB 加尾部 64 KiB。

## 重要（直接改善 DEV-056 中的误判）

4. **已压缩内容的提示**：在 `format_id` 之外，增加一个"载荷压缩状态"：`compressed`（JPEG、MP3、FLAC、7z 等）、`none`（WAV/PCM、BMP、未压缩 TIFF、ar、tar 等）、`mixed`、`unknown`。
5. **可执行文件的附加数据（overlay）**：报告 PE 节区之后附加数据的大小和起始魔数，例如 7z / zip / cab / NSIS / Inno 的签名。DEV-056 中有 8.8 GiB 的安装程序因为看不出这一层而被白白压缩。
6. **ZIP 类容器的条目统计**：已经在读中央目录，可以顺便报告存储（method 0）和压缩条目各自的个数和字节数。APK、JAR、DOCX、EPUB 同理。DEV-056 中，一个 530 MB 的 APK 和 26 个 ZIP 带有存储条目，压缩还能省 3–9%。
7. **CFB / MSI 内的 CAB 流、PDF 的流过滤器**（FlateDecode 与无过滤）：报告大致比例即可。

## 有用（以后做得更细时）

8. **已压缩区域的偏移列表**（有上限）：例如 PE 附加数据的 `(偏移, 长度, 种类)`、ZIP 各条目的数据区。将来如果 SeedArc 支持"一个文件跨帧、按区域存储或压缩"（属于格式变化，C 级，尚未决定），就能直接用上。
9. **音频标签区的大小**：ID3 / FLAC 元数据块（含封面图）的长度，用来避开抽样时的元数据。
10. **未识别格式的覆盖面**：DEV-056 中有 3 667 个文件（7.9 GiB）未识别，多为游戏资源。优先级低，SeedArc 会对未识别格式照常压缩。

## 不需要

- 扩展名诊断、OOXML / DOC 的严格判别、文本子类型（JSON / YAML / CSV）：对存储或压缩的决定没有影响，可以不进 SeedArc 用的子集。
