# hk1：小内存机器上的五档，以及读取端长时间 fuzz（hk1-lowmem-fuzz）

状态：**第 1 次发现缺陷（较小档被 OOM 杀掉），代码已修（未提交）；第 2 次通过**（任务 `20261208T051347Z-710cd9b5`，2026-12-08 19:09 UTC 结束，退出码 0）。计划在运行前已登记。
负责人：主 Agent（Claude）。来由：用户 2026-12-08 问"还有 hk 服务器呢？"，并同意"可以 wsl 先编译"（本机测试暂停期间，只在 WSL 里编译，不跑测试）。

## 问题

1. 在约 1 GB 内存的机器上，五档用自动 worker 数打包时，结果是什么：照常完成、明确拒绝，还是被系统杀掉？AGENTS 要求资源上限受控，这一点还没在真正的小机器上验证过。
2. 格式版本 1 加多代以后，读取端只做过冒烟 fuzz，最长一次是 us2 上的 600 s。上一次长时间 fuzz 是 hk1 上的 10 h（DEV-051），测的还是旧格式。

## 方法

- 机器：hk1（1 vCPU，约 961 MB 内存）。用派生客户端的共享模式运行，cgroup 上限为内存 600 MiB、swap 512 MiB、CPU 90%。真实上限以任务里读到的 cgroup 值为准，记在 `lowmem.jsonl` 的 start 行。
- 二进制在本机 WSL 上编译（`~/SeedArc-tune`，`3420fbb`），hk1 上没有编译器：
  - CLI：GCC 15 Release；
  - `seedarc_fuzz_solid`、`seedarc_fuzz_path`：Clang 21 libFuzzer 加 ASan + UBSan。
  - 都用 `-static-libstdc++ -static-libgcc` 链接，0 警告。依赖的 glibc 符号最新是 2.38，hk1 是 2.39。
  - 种子：仓库里的 `fuzz/corpus/solid`（19 个）和 `fuzz/corpus/path`（7 个）。
- 小内存测试（[lowmem.py](lowmem.py)）：
  - 数据：合成树，一个 160 MiB 的文件加 32 个 1 MiB 的文件，用 [gen_mixed.py](../20261208-tier-fix-main-001/gen_mixed.py) 生成，种子 11 和 100–131；
  - 步骤：每档 `--jobs auto` 打包，然后 `verify`，再全量 `extract` 逐文件核对 SHA256；
  - 记录：峰值 RSS、CPU 时间和退出码。
- fuzz（[task.sh](task.sh)）：`solid` 跑 43 200 s，`path` 跑 3 600 s，然后合并语料。单个输入 30 s、RSS 800 MB、malloc 600 MB、输入最长 16 KiB，都与 DEV-051 相同，都是硬限制。

## 预先登记的判定

- 小内存：每一档必须二选一：
  - 打包成功，`verify` 通过，解出的树逐字节相同；
  - 或者以明确的错误退出，退出码 5，并说明内存不够。
  
  被信号杀掉（OOM）或出现其他退出码，都算缺陷。用时只作记录，不做判定。
- fuzz：没有崩溃、超时或内存超限的产物。
- 限制：只有一台机器、一份合成数据。cgroup 上限比整机内存更紧，所以测的是"600 MiB 加 swap"这个条件。

## 运行经过

- 第 1 次：hk1 任务 `20261207T175212Z-5dd1a231`，2026-12-07 17:53 UTC 启动，二进制来自 `3420fbb`（[task.sh](task.sh)）。约 5 分钟后，任务在较小档打包时被 cgroup 的 OOM 杀掉，fuzz 没有开始。结果已取回并清理（本机 `research/local/hk1-task/lowmem-fuzz/`，不进 Git）。
- 第 2 次：[task2.sh](task2.sh)，步骤与第 1 次相同。二进制在 WSL 上从 stash 提交 `b45f487` 编译（`3420fbb` 加 tier-fix 改动），0 警告，glibc 符号最新 2.38。SHA256 前缀：`seedarc` 9f9619a8…，`seedarc_fuzz_solid` 4f2994c1…，`seedarc_fuzz_path` 23a5813f…；包 `hk1-pkg.tgz` 6 275 022 B。用户 2026-12-08"Upload all three"后上传并启动。

## 结果

### 第 1 次（判定：**缺陷**）

- 实际上限：cgroup `memory.max` 629 145 600（600 MiB），`memory.swap.max` 512 MiB，CPU 90%；整机 984 536 kB，swap 1.45 GB；1 个 CPU。树：33 个文件，201 326 592 B。

| 档 | 退出码 | 峰值 RSS | 打包墙钟 | 逐字节相同 |
| --- | ---: | ---: | ---: | --- |
| fastest | 0 | 106.0 MB | 3.9 s | 是 |
| faster（zstd-17） | 0 | 123.0 MB | 127.1 s | 是 |
| medium | 0 | 414.0 MB | 150.6 s | 是 |
| smaller | 被 OOM 杀掉 | — | — | — |
| smallest | 未运行 | — | — | — |

- **原因**：`--jobs auto` 只按整机物理内存算 worker 数，不读 cgroup 上限。而且一个 worker 的估计已经超过可用内存时，它照样开跑。较小档在这棵树上一个 worker 就要 1 GB 以上（128 MiB 字典），远超 600 MiB。
- **修改**（tier-fix-r1，与 ADR-0013 修订 3 一起）：可用内存取物理内存与 cgroup v2 `memory.max`（沿路径向上取最小）中的小者。`--jobs auto` 下一个 worker 都放不下时，以退出码 5 拒绝，并提示换更快的档或给 `--max-pack-memory`。第 2 次的预期是较小档、最小档以退出码 5 结束，按预先登记的判定算通过。

### 第 2 次（判定：**通过**）

- 任务从 06:03:58 跑到 19:09:43 UTC，退出码 0，日志 615 B，没有截断。2026-12-09 取回（190 894 B，14.4 s，用户 "Fetch them"），本机放在 `research/local/hk1-task/lowmem-fuzz2/fetched/`，不进 Git。2026-12-09 远端已清理（用户 "Clean it"；客户端报告 `cleaned: true`，任务目录里只保留结果、日志和元数据）。
- 实际上限与第 1 次相同：cgroup `memory.max` 600 MiB，swap 512 MiB，CPU 90%，1 个 CPU。树与第 1 次相同：33 个文件，201 326 592 B。
- **小内存测试**：`lowmem.jsonl` 里有两遍完整的结果，结论一致，下表列第二遍（第一遍的数在括号里）。

| 档 | 退出码 | 打包峰值 RSS | 打包墙钟 | 包大小 | 逐字节相同 |
| --- | ---: | ---: | ---: | ---: | --- |
| fastest | 0 | 106.1 MB | 3.3 s（3.9） | 124 284 499 | 是 |
| faster（zstd-15） | 0 | 139.8 MB | 82.3 s（72.5） | 123 529 007 | 是 |
| medium | 0 | 414.1 MB | 184.2 s（162.7） | 120 897 421 | 是 |
| smaller | **5** | 19.6 MB | 0.2 s | — | 拒绝 |
| smallest | **5** | 19.6 MB | 0.1 s | — | 拒绝 |

  - 较小档和最小档的错误信息原文："one packing worker needs about 1730 MiB（最小档 2466 MiB）for this recipe's largest frame, more than the 600 MiB of memory here; choose a faster tier or --max-pack-memory, or give --jobs 1 to try anyway"。这说明 core 读到的是 cgroup 上限（600 MiB），而不是整机内存，正是第 1 次缺陷要修的地方。
  - 常规档的 worker 数按内存限制为 1（`limited by memory_over_budget`），峰值 414 MB，在 600 MiB 以内。
  - 两遍的包大小完全相同，用时相差约 10–15%（单核小机器上的正常波动）。
  - **按预先登记的判定：通过。** 三档成功且往返逐字节相同；两档以退出码 5 拒绝，并说明了内存不够；没有被信号杀掉，也没有其他退出码。
- **fuzz**（ASan + UBSan）：
  - `solid`：43 200 s，执行 4 049 620 次，退出码 0，峰值 348 MB；语料 74 个，合并后 47 个。
  - `path`：3 600 s，执行 2 414 717 次，退出码 0，峰值 422 MB；语料 1 021 个，合并后 836 个。
  - 崩溃、超时、内存超限的产物：0 个。**按预先登记的判定：通过。**
- **一处异常，如实记录**：
  - `combined.log` 开头有两行 "mkdir: cannot create directory 'pkg' / 'art': File exists"，`lowmem.jsonl` 里也有两遍结果。说明任务脚本在同一个工作目录里启动过两次：第一次约在 05:14 提交以后，第二次在 06:03:58（status 里的 `started_at`）。
  - 第一遍的小内存结果完整写进了 jsonl，日志被第二次覆盖。两遍结论一致，fuzz 只完整跑了一次（06:09 开始）。对判定没有影响。
  - **原因（2026-12-10 查明，只读查看 hk1 的 systemd 日志和 apt 记录）**：不是客户端重复提交。`submitted.json` 只有一次（05:14:00），托管脚本有提交锁，也没有设 `Restart=`。经过如下：
    - 06:02:05，`apt-daily-upgrade` 开始自动升级；
    - 06:02–06:03，依次升级了 6 批包，最后一批是 `libexpat1`，06:03:55 结束；
    - 06:03:57，systemd 先停掉 `injob-20261208T051347Z-710cd9b5`，又立刻重新启动它；同一秒被重启的还有 ModemManager、polkit；
    - 第一遍共用了 43 min 41 s 的 CPU 时间。

    这是 needrestart 在自动升级后的典型做法：`/usr/bin/python3` 动态链接 `libexpat.so.1`，跑着 `runner.py` 的单元因此被当成"用旧库的服务"重启。transient 单元重启时，会按原来的参数再跑一次 `runner.py`，所以 `task.sh` 在同一个工作目录里从头开始，`combined.log` 和 `result.json` 的 `started_at` 也被覆盖了。
  - **影响范围**：印度上装的 needrestart、unattended-upgrades 版本与 hk1 相同，都开着每日自动升级（`apt-daily-upgrade.timer` 每天 06:00 UTC，随机延迟最多 1 h），也都没有为 `injob-*` 加例外。所以任何跨过这个时间窗的长任务，都可能被从头重跑。补救办法（服务器系统改动，要用户同意）：在 `/etc/needrestart/conf.d/` 里把 `^injob-` 单元加进 `override_rc` 并设为不重启。安全更新照常安装，只是正在跑的任务要等结束后才会用上新库。
- **限制**：只有一台机器、一份合成数据。fuzz 只覆盖读取端的两个目标。合并后的语料还没有放回仓库的 `fuzz/corpus/`；要不要放回，等提交 tier-fix 时再定。
