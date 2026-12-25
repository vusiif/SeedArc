# SPDX-License-Identifier: GPL-3.0-or-later
"""Time and peak memory of packing with recovery data, protect, verify and repair (ADR-0033).

Usage: python recovery_product.py SEEDARC WORK_DIR MIB  > results.tsv
Windows only (peak working set from the process handle). WORK_DIR must not exist; it is removed.
"""
import ctypes
import hashlib
import random
import shutil
import statistics
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path


class Counters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
        (n, ctypes.c_size_t)
        for n in ("peak", "now", "a", "b", "c", "d", "pagefile", "peak_pagefile")
    ]


get_memory = ctypes.WinDLL("psapi").GetProcessMemoryInfo
get_memory.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]


def run(*command, expect=0):
    start = time.perf_counter()
    p = subprocess.Popen([str(c) for c in command], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out, err = p.communicate()
    seconds = time.perf_counter() - start
    c = Counters()
    c.cb = ctypes.sizeof(c)
    get_memory(int(p._handle), ctypes.byref(c), c.cb)
    if p.returncode != expect:
        raise SystemExit(f"{command}: exit {p.returncode}\n{err.decode('utf-8', 'replace')}")
    return seconds, c.peak / 2**20


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def main():
    tool, work, mib = Path(sys.argv[1]), Path(sys.argv[2]), int(sys.argv[3])
    work.mkdir(parents=True)
    try:
        rng = random.Random(20261225)
        (work / "in").mkdir()
        with open(work / "in" / "data.bin", "wb") as f:
            for _ in range(mib):
                f.write(rng.randbytes(2**20))
        print("step\tseconds\tpeak_mib\toutput_bytes")

        def step(name, output, *command):
            times, peaks, size = [], [], 0
            for i in range(3):
                if output.is_dir():
                    shutil.rmtree(output)
                output.unlink(missing_ok=True)
                seconds, peak = run(tool, *command)
                times.append(seconds)
                peaks.append(peak)
                if output.is_file():
                    size = output.stat().st_size
            print(f"{name}\t{statistics.median(times):.2f}\t{max(peaks):.0f}\t{size}", flush=True)

        jobs = ("--jobs", "4")
        pack = ("compress", work / "in", "--format", "sarc2", "--tier", "fastest", *jobs)
        plain, five, ten = work / "plain.sarc", work / "five.sarc", work / "ten.sarc"
        step("pack", plain, *pack, "-o", plain)
        step("pack 5%", five, *pack, "-o", five, "--recovery", "5%")
        step("protect off", work / "off.sarc", "protect", plain, "-o", work / "off.sarc", "--recovery", "off", *jobs)
        for name, value in (("5%", five), ("10%", ten), ("100%", work / "all.sarc")):
            out = value if name != "5%" else work / "p5.sarc"
            step(f"protect {name}", out, "protect", plain, "-o", out, "--recovery", name, *jobs)
        assert digest(work / "p5.sarc") == digest(five)
        assert digest(work / "off.sarc") == digest(plain)
        none = work / "none"
        step("verify plain", none, "verify", plain, *jobs)
        step("verify 5%", none, "verify", five, *jobs)

        bad, fixed = work / "bad.sarc", work / "fixed.sarc"
        shutil.copyfile(five, bad)
        lost = int((five.stat().st_size - plain.stat().st_size) * 0.9)
        with open(bad, "r+b") as f:
            f.seek(five.stat().st_size // 3)
            f.write(rng.randbytes(lost))
        step(f"repair --check, {lost} bytes damaged", none, "repair", bad, "--check", *jobs)
        step("repair", fixed, "repair", bad, "-o", fixed, *jobs)
        assert digest(fixed) == digest(five)

        volumes = work / "set"
        volumes.mkdir()
        size = f"{max(mib // 10, 1)}M"
        run(tool, *pack, "-o", volumes / "v.sarc", "--volume-size", size, "--recovery", "1v")
        parts = sorted(volumes.iterdir())
        for part in parts:
            away = work / "away"
            part.rename(away)
            left = next(p for p in parts if p != part)
            out = work / "out"
            if part == parts[4]:
                step(f"repair volume 5 of {len(parts)}", out, "repair", left, "-o", out, *jobs)
            else:
                run(tool, "repair", left, "-o", out, *jobs)
            assert [p.name for p in out.iterdir()] == [part.name]
            assert digest(out / part.name) == digest(away)
            shutil.rmtree(out)
            away.rename(part)
        print(f"# any one of {len(parts)} volumes lost: the same bytes")
    finally:
        shutil.rmtree(work)


main()
