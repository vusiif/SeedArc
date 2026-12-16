# SPDX-License-Identifier: GPL-3.0-or-later
# Smoke check for seedarc_kind_scan (DEV-073): synthetic tree with known formats, excludes,
# non-ASCII filename, and deterministic JSONL output.
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED TOOL OR NOT DEFINED WORK)
    message(FATAL_ERROR "TOOL and WORK are required")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(script [=[
import json, pathlib, subprocess, sys, zlib

tool, work = sys.argv[1], pathlib.Path(sys.argv[2])
tree = work / "tree"
(tree / "sub").mkdir(parents=True, exist_ok=True)
(tree / "skip_dir").mkdir(parents=True, exist_ok=True)

# 1. PNG (1x1 minimal valid PNG bytes)
png_bytes = (
    b"\x89PNG\r\n\x1a\n"
    b"\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x02\x00\x00\x00\x90wS\xde"
    b"\x00\x00\x00\x0cIDATx\x9cc```\x00\x00\x00\x04\x00\x01\xf6\x178U"
    b"\x00\x00\x00\x00IEND\xaeB`\x82"
)
(tree / "a_image.png").write_bytes(png_bytes)

# 2. Plain UTF-8 text with non-ASCII filename
(tree / "sub" / "说明.txt").write_text("hello seedarc kind_scan\n", encoding="utf-8")

# 3. Gzip compressed payload
(tree / "data.gz").write_bytes(zlib.compress(b"hello " * 200, 9, wbits=31))

# 4. Excluded directory & excluded suffix
(tree / "skip_dir" / "ignored.txt").write_text("should be skipped\n", encoding="utf-8")
(tree / "secret_skip.bin").write_bytes(b"\x00" * 64)
(tree / "layout.gds").write_bytes(b"\x00" * 64)

exclude_file = work / "excludes.txt"
exclude_file.write_text("# comment\nroot/skip_dir\n", encoding="utf-8")

out1 = work / "out1.jsonl"
out2 = work / "out2.jsonl"
cmd = [
    tool, str(tree),
    "--label", "root",
    "--exclude-file", str(exclude_file),
    "--exclude-substr", "secret_skip",
    "--exclude-suffix", ".gds",
    "--summary",
]

r1 = subprocess.run(cmd + ["--out", str(out1)], capture_output=True, text=True, check=False)
if r1.returncode != 0:
    sys.exit(f"run 1 failed ({r1.returncode}): {r1.stderr}")
r2 = subprocess.run(cmd + ["--out", str(out2)], capture_output=True, text=True, check=False)
if r2.returncode != 0:
    sys.exit(f"run 2 failed ({r2.returncode}): {r2.stderr}")

b1 = out1.read_bytes()
b2 = out2.read_bytes()
if b1 != b2:
    sys.exit("non-deterministic output between two runs")

rows = [json.loads(line) for line in b1.decode("utf-8").splitlines() if line.strip()]
by_path = {r["path"]: r for r in rows}
expected_paths = ["root/a_image.png", "root/data.gz", "root/sub/说明.txt"]
if [r["path"] for r in rows] != expected_paths:
    sys.exit(f"unexpected paths/order: {[r['path'] for r in rows]}")

assert by_path["root/a_image.png"]["format"] == "png", by_path["root/a_image.png"]
assert by_path["root/a_image.png"]["payload"] == "compressed", by_path["root/a_image.png"]
assert by_path["root/a_image.png"]["limited"] is False

assert by_path["root/data.gz"]["format"] == "gzip", by_path["root/data.gz"]
assert by_path["root/data.gz"]["payload"] == "compressed", by_path["root/data.gz"]

assert by_path["root/sub/说明.txt"]["payload"] == "none", by_path["root/sub/说明.txt"]
assert by_path["root/sub/说明.txt"]["limited"] is False

summary = json.loads(r1.stderr.strip().splitlines()[-1])
assert summary["files"] == 3, summary
assert summary["errors"] == 0, summary
assert summary["skipped_excluded"] == 3, summary
print("kind_scan smoke test passed:", summary)
]=])

file(WRITE "${WORK}/run_check.py" "${script}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${WORK}/run_check.py" "${TOOL}" "${WORK}"
    RESULT_VARIABLE rc
)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "seedarc_kind_scan check failed with exit code ${rc}")
endif()
