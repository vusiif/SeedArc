# 外来归档格式的测试样本（ADR-0023，FMT-001）

`foreign_archive_tests.cpp`（CTest `foreign.archives`）、`check_cli.cmake` 的 `cli.foreign` 和 fuzz 目标 `foreign` 的回放都用 `fixtures/` 里的文件。每个样本应得到什么结果写在测试代码里。

## 怎样生成

1. **Python 标准库部分**（除第 2、3 步列出的文件以外的全部文件）：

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

3. **WinRAR 部分**（ADR-0024）：`tree.rar`、`vol.part1.rar` … `vol.part5.rar`、`enc.rar`、`enc-headers.rar`、`blake.rar`（BLAKE2sp 校验）、`copy.rar`，在 Windows 上用 WinRAR 7.23 的 `Rar.exe` 生成（用户的正版授权）。前五个的当前目录是第 1 步的 `--tree` 目录，`F` 是 fixtures 目录：

   ```powershell
   Rar a -idq -ma5 -r -s -m5 "$F\tree.rar" a.txt dir 'e*.txt'
   Rar a -idq -ma5 -r -m0 -v1k "$F\vol.rar" a.txt dir 'e*.txt'
   Rar a -idq -ma5 -m3 -ppw "$F\enc.rar" a.txt
   Rar a -idq -ma5 -m3 -hppw "$F\enc-headers.rar" a.txt
   Rar a -idq -ma5 -m3 -htb "$F\blake.rar" a.txt
   ```

   `copy.rar` 的当前目录里有两个相同的文件 `one.txt` 和 `two.txt`：内容都是 `line 0 of the copied file` 到 `line 299 of the copied file` 这 300 行（LF 换行，共 8290 字节），修改时间都是 2020-01-02 03:04:05 UTC。`-oi1:1` 把第二个文件存成对第一个文件的引用：

   ```powershell
   Rar a -idq -ma5 -m5 -oi1:1 "$F\copy.rar" one.txt two.txt
   ```

   WinRAR 7 已经不能写 RAR 4（没有 `-ma4`）。`old4.rar` 和 `old14.rar` 只有 RAR 4 和 RAR 1.4 的签名加上填充字节，由第 1 步的脚本写出：前者按损坏的包拒绝，后者按不支持的版本拒绝。第 1 步的脚本还写出只用存储方式的 RAR 5 样本：`store.rar`（树加一个符号链接）、`dotdot.rar`、`case.rar`、`reserved.rar` 和 `crc.rar`。这些样本 2026-12-19 用 WinRAR 的 `UnRAR t` 核对过：结构有效，`crc.rar` 报校验和错误。`tree.rar`、`vol.part1.rar`、`copy.rar` 和 `store.rar` 用 `UnRAR x` 解出的内容和修改时间，与 SeedArc 解出的逐个相同（符号链接除外：SeedArc 不写链接）。加密的包同样有随机盐，重新生成会得到不同的字节。

4. **RAR 4 及更早**（ADR-0024，2026-12-23）：
   - `store4.rar`、`gbk4.rar`（名字只有 GBK 字节，没有 Unicode 形式）、`dotdot4.rar`、`crc4.rar` 由第 1 步的脚本写出，只用存储方式。
   - `r154.rar`、`r250-*`、`r300-*`、`r420-*` 是当年的 RAR 1.54、2.50、3.00 和 WinRAR 4.20 打的包，取自 `rars` 0.12.3 的测试样本（<https://crates.io/crates/rars>，Apache-2.0，许可全文在 [LICENSE-rars-Apache-2.0.txt](LICENSE-rars-Apache-2.0.txt)；包文件 SHA256 `f8cfe43d4831a02f45c89f11a84fb32b45e818e8914396038cf3494501041f95`，与 crates.io 登记的一致），只改了文件名，内容没动。没有收来自 junrar 的样本和带第三方软件的样本。对应关系（都在它的 `tests/fixtures/rar15_40/` 下）：

     | 这里 | 原名 | 覆盖 |
     | --- | --- | --- |
     | `r154.rar` | `rar154/readme_154_normal.rar` | RAR 1.5 压缩 |
     | `r250-lz.rar`、`r250-solid.rar` | `rar250/BIGLZ.RAR`、`SOLID.RAR` | RAR 2.0 压缩、固实 |
     | `r300-vol.rar`、`.r00`–`.r03` | `rar300/compressed_multivol_prng_rar300.*` | 旧式卷名、跨卷压缩 |
     | `r300-e8e9.rar`、`r300-rgb.rar` | `rar300/rarvm_x86_e8e9_rar300.rar`、`rarvm_rgb_gradient_rar300.rar` | 过滤器 |
     | `r300-ppmd.rar` | `ppmd/ppmd_lz_match_rar300.rar` | PPMd |
     | `r300-enc.rar` | `encrypted/per_file_rar300_password.rar` | 加密，密码 `password` |
     | `r420-enc-headers.rar` | `encrypted/header_rar420_password.rar` | 加密头，密码 `password` |
     | `r420-enc-mixed.rar` | `encrypted/rar4_mixed_visible_names_password.rar` | 部分加密、中文名，密码 `known-pass` |
     | `r420-time.rar` | `rar420/ext_time_rar420.rar` | 扩展时间 |

   测试里的大小和 CRC-32 取自 WinRAR 的 `UnRAR x` 解出的文件，不是包里登记的值。

## 样本

| 文件 | 大小 (B) | SHA256 |
| --- | ---: | --- |
| `absolute.tar` | 10240 | `9ba303395cec2bd1b89b6055880daf48a76750249180cc77dd3f0fd483cfad99` |
| `blake.rar` | 106 | `bb962a0ff78857271db4da210f280e66411f7f3ba7ead4ec5d68c0dc9296d41c` |
| `case.rar` | 86 | `abe90a26eb163199125c4e1d753c28a145ef6c56d45acfe63b6f31658c229a79` |
| `case.zip` | 202 | `1a8ab900f426fb47c60a958493c572f06a8066bcdeed8867e650ad13da8789b9` |
| `copy.rar` | 447 | `d7410d1810864a485f3f25f5fa47a8e87bf41a825f2a5a75e293bfd0452ea38c` |
| `cp437.zip` | 118 | `242c03ce91022e2b0c5c37612f2ec45e544c1c4e625235448c6cf965f4fea6aa` |
| `crc.rar` | 173 | `4d132ebcc802e99698007b465e305c7b17b181b6dfbf131228f8cfe2137c7de8` |
| `crc.txt.gz` | 67 | `eaea5c433a2da54c349bb9fd4c4bb113b464a402fedbf0d13c1e35bf5567a76d` |
| `crc.zip` | 125 | `fdfe0467326be5fdc28468b204168492c85b1e5947fd5556016f3febb25ab6b1` |
| `deep.tar` | 10240 | `e6e64d942f91c0c3a16d09f3de456e2139f2d2ed9b3cc39d42c7b894fbcf5cb9` |
| `dotdot.rar` | 61 | `c871f962cc5cf5c12462d500894e26a5101a54a37b23546024973722b449de9e` |
| `dotdot.tar` | 10240 | `6965b4684dd36d013c82afbdcdd7a060ed57ba80e1d8c80eca6189217d6a04f3` |
| `dup.zip` | 214 | `d6a180ba5f77d23874e2eab8e4b79d66efdcae441358d9b101ec9907894f4563` |
| `enc-aes.zip` | 200 | `85b31196dccf1258c241614392a373e9e02f02db9dd10beb64bae9f043116d36` |
| `enc-headers.7z` | 206 | `2a1eeb0a58f481342dec80412f82b43912f9008ada76eb0eb5bd91673afcda17` |
| `enc-headers.rar` | 254 | `337b7083ac6251326be1739881a99456bab2b30c75fe6992b1c4d8e9f530b774` |
| `enc-zipcrypto.zip` | 162 | `d89cf82d78da1814ddef05998b00ee304fb5505afb50839553511ab585ff2727` |
| `enc.rar` | 150 | `77a17524ab2504215584ebd7c517e09fcf4c1fb842e7aba1f8db367620c0b31e` |
| `filedir.tar` | 10240 | `9de52e6186837e9833d71ea8e7bae925e8217c0c3e495ed3587f3495021cf0d7` |
| `longname.tar` | 10240 | `bb342efd8004b825f026a7314f0f5ebd7a3082cdb6c70f36f72ba3dc91c21207` |
| `notarchive.bin` | 4096 | `f61516455a012b606404a3fad237dacf503e711e73f46fcd45de0e71dd6dc4b0` |
| `old14.rar` | 64 | `e8d589c169d790b710a836ff6c58affab36b6d2c07e05901b588533ec0e3d515` |
| `old4.rar` | 64 | `f1e6efda572c318010e260acabc51944f01259fe4bbe2d8c7c4e425cc329c65b` |
| `reserved.rar` | 57 | `c179db79dd546a7d8fc7ddf8040af75336a633ceddd865690f14690177d228a8` |
| `reserved.zip` | 116 | `7a724757fc6d17f7ec7ece630570c5081b484ac68a0acdd576bca2c713f8b97e` |
| `single.txt.bz2` | 95 | `498d508755a7e48c917114c039570a5a008c0f27f580560428a8d040fb19fc39` |
| `single.txt.gz` | 67 | `06493f74c8a1d56e56dda69630835d93a901cfd7d4d1c18d74f8a9549a63cbb9` |
| `single.txt.xz` | 112 | `2369b00a950c861e0c84e4dc807c67e3805fe219d079a071dc729754af6edffb` |
| `single.txt.zst` | 44 | `6464cf9cd8b544582e495cf2178b0d6290aa5146e1761a5dbc79bba2df33c88f` |
| `store.rar` | 4254 | `a268846633ac6da299055e620b56e571412e00766641f64c3d2488919f9e4d88` |
| `tree.7z` | 256 | `017099a60710a23ece6e9a756d9a242f467ae1e38530330379b002dbce403132` |
| `tree.rar` | 306 | `de7f6f6151cae6f88221e5f5ec21462973ad02fdd46f28988703fbce6db8254a` |
| `tree.tar` | 20480 | `1c6b10b963023a20f0887f63b08721eb734fb49f5428641e13722a22d12690af` |
| `tree.tar.bz2` | 364 | `719edb39ecb3e314222fd6e3c5052d4c4bb7bc7ac0500b3a240fd8a320b2e91c` |
| `tree.tar.gz` | 374 | `6cd5a53371ae49c51ff3317fe1b60284460fbeda48bd72352f5a1dda824c3d5f` |
| `tree.tar.xz` | 412 | `5e319aa06f89db47feda2ec75db485efa71e1dc88f691841127f917a526e22bd` |
| `tree.tar.zst` | 328 | `679f29b42e4ffe50e6d52a7c2d46f91bb978707664df012cb835a7867c607932` |
| `tree.zip` | 623 | `27dee7ac435c599d5a6411b1891c7497e16f4257ab4272cf49d2b93ec995ddac` |
| `trunc.tar.gz` | 187 | `f16b7a6f54ef56846972cdfa9852324bccc95b34a9b32e5b0e5f20712d3bfa85` |
| `vol.part1.rar` | 1024 | `a5ae932cc07e513547c8796ff09fcfe379603fb1f83e3f8094375029ebc9fd5a` |
| `vol.part2.rar` | 1024 | `eba8b66581e38f1dd9e735acd67d86a019af10a3fe904eb8cbc38f44c06280f3` |
| `vol.part3.rar` | 1024 | `dd4be366336da98e52ecc42b72ade2299a75ef441761e8389043ccb2a7a3ce84` |
| `vol.part4.rar` | 1024 | `c6fbcf89a5ce06c05d2af47107fad4f15a15ca1918ced7d0f59b7c8c10336102` |
| `vol.part5.rar` | 809 | `cdaa94dbea0a67e10e384bed4db51497f32de460de77ad999c0c91d8ea16e9f6` |
| `big5.zip` | 135 | `deba42eb618262061bd2efd197d9770559ce6c6ce9f8841a0309ff347d4b613f` |
| `euckr.zip` | 135 | `16e2d25a645d3cda3b40f444c5983ba13133337016eead0f9a4d62c40731e6c9` |
| `gbk.zip` | 491 | `05aee067d8104acfadf39838567d2cc2cadc79c44efc50877657ecfdaf5d17fa` |
| `izunicode.zip` | 167 | `b1b7b91b8709b531f2f0caf4bec751f72cb0ef0f9dbf4ec1488e43bdc7285a92` |
| `sjis.zip` | 143 | `4fdca76981f69a50194f489c39f0d1823fac9cf2b525dffc54c828a3dc010b67` |
| `utf8-noflag.zip` | 138 | `b7f3d692d789e5d6d93c2e85825212896f1c639f809fca1f8e12a46923efcf61` |
| `crc4.rar` | 70 | `825c39b9ef6bfee7bca91edce73fa530c7668ecc64ddda3e36c2ca6c257a01df` |
| `dotdot4.rar` | 75 | `f8ad4bafc55d054c99250b121a15f9a27a26e889331fd7f0b06691d1741582f5` |
| `gbk4.rar` | 226 | `16198abb095f2309a685941881c75ceaa99a5da6abe9f1af8c7dcedbb410cd5f` |
| `r154.rar` | 2129 | `d9d504970d565c784cf9146715f2c68885fd7b4ce825b35e0023ea1cf3c26445` |
| `r250-lz.rar` | 4459 | `0582b2e3dc35959e510391f7708b5953a1ace6b4e436115ffc47fbaf038a8631` |
| `r250-solid.rar` | 281 | `de2a9a528350dbaa33acce814021d860cc750c0defe28c8376ab278dce5e36d7` |
| `r300-e8e9.rar` | 584 | `8458579840e24ade4423e93790088e9ca7887b829c274faf243c29ecb91b2ca2` |
| `r300-enc.rar` | 124 | `8e942f4cf7f6042b92e7a300522c9f47aaff6cf2d99e1db92f2abf1b2680bbfb` |
| `r300-ppmd.rar` | 275 | `8c556e62a0718c7fb12cc76a0cc9ae270d7a123ba0f27ffeda9ba489725adc95` |
| `r300-rgb.rar` | 896 | `4ebe1f4d500f4b2aa092fe2f8718776a01b5afd8c9e001669159dc617988a6d3` |
| `r300-vol.r00` | 1000 | `379b5102bac169f2910107f01b94482fbe3c82d825de4a14c73c1748b6454159` |
| `r300-vol.r01` | 1000 | `32e4f1eb13278872893e2d32f2b2fe4ae93b198679cb53c34a9d14a43f87e854` |
| `r300-vol.r02` | 1000 | `2eae9460f426ef31dd7f444c106ebf385d1b402459deeb1cd623834e00ca7910` |
| `r300-vol.r03` | 502 | `bbabb84d946817623dfa44e097906cf3018957b8bdaad1a05f974725d7730966` |
| `r300-vol.rar` | 1000 | `62f16081bbd164627a274385fe33800b2cac8e0cbb88d760d9c1dbe9a05dd0cc` |
| `r420-enc-headers.rar` | 164 | `2980638102e0e62df257b112d16ee94cc8cdbd82f5bf4e44036c31c31b65c85c` |
| `r420-enc-mixed.rar` | 287 | `623020c4559cac51cd305b1d45736f4844c606fdca2732bb4cd05210a47b87c6` |
| `r420-time.rar` | 103 | `2ee63b6882b5d215ef496dad9d3035bd25251639a1afa7e6c3ff59450cf7a7a2` |
| `store4.rar` | 4357 | `2313e3b56cb55a7bf8afde6253ce45e267e8f4dd50b9adb413e13e1e104b456c` |
| `bigdict.xz` | 112 | `fc1a393827e3030e203e5733eb9f3587d01b9d2f0078b8fdfca3bf172038300b` |
