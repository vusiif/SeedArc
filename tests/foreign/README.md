# 外来归档格式的测试样本（ADR-0023，FMT-001）

`foreign_archive_tests.cpp`（CTest `foreign.archives`）、`check_cli.cmake` 的 `cli.foreign` 和 fuzz 目标 `foreign` 的回放都用 `fixtures/` 里的文件。每个样本应得到什么结果写在测试代码里。

## 怎样生成

1. **Python 标准库部分**（除下面四个以外的全部文件）：

   ```powershell
   python -I tests/foreign/make_fixtures.py tests/foreign/fixtures --tree <空的临时目录>
   ```

   内容和时间都是固定的（修改时间 2020-01-02 03:04:05 UTC，gzip 头 MTIME 为 0，tar 的 uid / gid 为 0），用同样的库版本重跑得到相同的字节（2026-12-19 用 Python 3.15.2、zstd 1.5.7 核对过）。`--tree` 同时写出下一步用的源目录。

2. **官方 7-Zip 部分**：`tree.7z`、`enc-zipcrypto.zip`、`enc-aes.zip`、`enc-headers.7z`，在 WSL 里用 7-Zip 26.00（`/usr/bin/7z`）生成，当前目录是第 1 步的 `--tree` 目录，`F` 是 fixtures 目录：

   ```sh
   7z a -bd -t7z -mx=9 -mtc=off -mta=off "$F/tree.7z" a.txt dir e*.txt
   7z a -bd -tzip -mem=ZipCrypto -ppw "$F/enc-zipcrypto.zip" a.txt
   7z a -bd -tzip -mem=AES256 -ppw "$F/enc-aes.zip" a.txt
   7z a -bd -t7z -ppw -mhe=on "$F/enc-headers.7z" a.txt
   ```

   加密的样本里有随机盐和 IV，重新生成会得到不同的字节，测试只依赖解出的内容。密码 `pw` 只用于测试。

## 样本

| 文件 | 大小 (B) | SHA256 |
| --- | ---: | --- |
| `absolute.tar` | 10240 | `9ba303395cec2bd1b89b6055880daf48a76750249180cc77dd3f0fd483cfad99` |
| `case.zip` | 202 | `1a8ab900f426fb47c60a958493c572f06a8066bcdeed8867e650ad13da8789b9` |
| `cp437.zip` | 118 | `242c03ce91022e2b0c5c37612f2ec45e544c1c4e625235448c6cf965f4fea6aa` |
| `crc.txt.gz` | 67 | `eaea5c433a2da54c349bb9fd4c4bb113b464a402fedbf0d13c1e35bf5567a76d` |
| `crc.zip` | 125 | `fdfe0467326be5fdc28468b204168492c85b1e5947fd5556016f3febb25ab6b1` |
| `deep.tar` | 10240 | `e6e64d942f91c0c3a16d09f3de456e2139f2d2ed9b3cc39d42c7b894fbcf5cb9` |
| `dotdot.tar` | 10240 | `6965b4684dd36d013c82afbdcdd7a060ed57ba80e1d8c80eca6189217d6a04f3` |
| `dup.zip` | 214 | `d6a180ba5f77d23874e2eab8e4b79d66efdcae441358d9b101ec9907894f4563` |
| `enc-aes.zip` | 200 | `85b31196dccf1258c241614392a373e9e02f02db9dd10beb64bae9f043116d36` |
| `enc-headers.7z` | 206 | `2a1eeb0a58f481342dec80412f82b43912f9008ada76eb0eb5bd91673afcda17` |
| `enc-zipcrypto.zip` | 162 | `d89cf82d78da1814ddef05998b00ee304fb5505afb50839553511ab585ff2727` |
| `filedir.tar` | 10240 | `9de52e6186837e9833d71ea8e7bae925e8217c0c3e495ed3587f3495021cf0d7` |
| `longname.tar` | 10240 | `bb342efd8004b825f026a7314f0f5ebd7a3082cdb6c70f36f72ba3dc91c21207` |
| `notarchive.bin` | 4096 | `f61516455a012b606404a3fad237dacf503e711e73f46fcd45de0e71dd6dc4b0` |
| `reserved.zip` | 116 | `7a724757fc6d17f7ec7ece630570c5081b484ac68a0acdd576bca2c713f8b97e` |
| `single.txt.bz2` | 95 | `498d508755a7e48c917114c039570a5a008c0f27f580560428a8d040fb19fc39` |
| `single.txt.gz` | 67 | `06493f74c8a1d56e56dda69630835d93a901cfd7d4d1c18d74f8a9549a63cbb9` |
| `single.txt.xz` | 112 | `2369b00a950c861e0c84e4dc807c67e3805fe219d079a071dc729754af6edffb` |
| `single.txt.zst` | 44 | `6464cf9cd8b544582e495cf2178b0d6290aa5146e1761a5dbc79bba2df33c88f` |
| `tree.7z` | 256 | `017099a60710a23ece6e9a756d9a242f467ae1e38530330379b002dbce403132` |
| `tree.tar` | 20480 | `1c6b10b963023a20f0887f63b08721eb734fb49f5428641e13722a22d12690af` |
| `tree.tar.bz2` | 364 | `719edb39ecb3e314222fd6e3c5052d4c4bb7bc7ac0500b3a240fd8a320b2e91c` |
| `tree.tar.gz` | 374 | `6cd5a53371ae49c51ff3317fe1b60284460fbeda48bd72352f5a1dda824c3d5f` |
| `tree.tar.xz` | 412 | `5e319aa06f89db47feda2ec75db485efa71e1dc88f691841127f917a526e22bd` |
| `tree.tar.zst` | 328 | `679f29b42e4ffe50e6d52a7c2d46f91bb978707664df012cb835a7867c607932` |
| `tree.zip` | 623 | `27dee7ac435c599d5a6411b1891c7497e16f4257ab4272cf49d2b93ec995ddac` |
| `trunc.tar.gz` | 187 | `f16b7a6f54ef56846972cdfa9852324bccc95b34a9b32e5b0e5f20712d3bfa85` |