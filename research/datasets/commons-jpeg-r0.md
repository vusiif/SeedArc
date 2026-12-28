# commons-jpeg-r0

- 用途：F6 丙段，测 JPEG 重压。清单见 [commons-jpeg-r0.json](commons-jpeg-r0.json)，由 `research/scripts/repack_photos.py list` 于 2026-12-28 选出。
- 来源：Wikimedia Commons 的“Quality images”，标签为 CC0（131 张）或公有领域（3 张）。
- 照片组 34 张原图，300 MiB，最小 1.2 MiB、中位 6.5 MiB、最大 23 MiB；网页组 100 张 1280 像素的图，按头 12 张估约 38 MiB，实际取得 33.8 MiB。
- 挑法：每个大小段（3 MB 以下、3–8 MB、8–24 MB）取最近上传的约 1000 张，按标题哈希排序，每位上传者最多 3 张。
- 图片不进仓库，只存清单。照片组有大小和 SHA-1 可核对，网页组下载时才记哈希，取得的 SHA-256 在[丙段记录](../experiments/20261228-repack-timing-in1-001/record.md)旁的 `fetched.json`。
