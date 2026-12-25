# SPDX-License-Identifier: GPL-3.0-or-later
"""Time and peak memory of the commands on encrypted archives next to plain ones (ADR-0034).

Usage: python encryption_product.py SEEDARC WORK_DIR MIB  > results.tsv
Peak memory: the working set on Windows, the resident set on Linux. WORK_DIR must not exist; it is removed.
"""
import ctypes
import hashlib
import os
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROUNDS = 3
PASSWORD = b"measure\n"


if os.name == "nt":
    from ctypes import wintypes

    class Counters(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
            (n, ctypes.c_size_t)
            for n in ("peak", "now", "a", "b", "c", "d", "pagefile", "peak_pagefile")
        ]

    get_memory = ctypes.WinDLL("psapi").GetProcessMemoryInfo
    get_memory.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]


def finish(p):
    """Waits for the process; its peak memory in bytes."""
    if os.name != "nt":
        _, status, usage = os.wait4(p.pid, 0)
        p.returncode = os.waitstatus_to_exitcode(status)
        return usage.ru_maxrss * 1024
    p.wait()
    c = Counters()
    c.cb = ctypes.sizeof(c)
    get_memory(int(p._handle), ctypes.byref(c), c.cb)
    return c.peak


def run(*command):
    with tempfile.TemporaryFile() as password, tempfile.TemporaryFile() as err:
        password.write(PASSWORD)
        password.seek(0)
        start = time.perf_counter()
        p = subprocess.Popen([str(c) for c in command], stdin=password,
                             stdout=subprocess.DEVNULL, stderr=err)
        peak = finish(p)
        seconds = time.perf_counter() - start
        if p.returncode != 0:
            err.seek(0)
            text = err.read().decode("utf-8", "replace")
            raise SystemExit(f"{command}: exit {p.returncode}\n{text}")
    return seconds, peak / 2**20


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def main():
    tool, work, mib = Path(sys.argv[1]).resolve(), Path(sys.argv[2]), int(sys.argv[3])
    work.mkdir(parents=True)
    try:
        rng = random.Random(20261225)
        for folder in ("in", "small", "more"):
            (work / folder).mkdir()
        with open(work / "in" / "data.bin", "wb") as f:
            for _ in range(mib):
                f.write(rng.randbytes(2**20))
        (work / "small" / "s.txt").write_bytes(b"small\n" * 100)
        (work / "more" / "m.bin").write_bytes(rng.randbytes(2**20))
        print("step\tseconds\tpeak_mib\toutput_bytes")
        secret = "--password-stdin"
        jobs = ("--jobs", "4")

        def step(name, output, *command, before=None):
            times, peaks = [], []
            for _ in range(ROUNDS):
                if output is not None:
                    if output.is_dir():
                        shutil.rmtree(output)
                    output.unlink(missing_ok=True)
                if before is not None:
                    before()
                seconds, peak = run(tool, *command)
                times.append(seconds)
                peaks.append(peak)
            size = output.stat().st_size if output is not None and output.is_file() else 0
            print(f"{name}\t{statistics.median(times):.2f}\t{max(peaks):.0f}\t{size}", flush=True)

        pack = ("--format", "sarc2", "--tier", "fastest")
        plain, locked = work / "plain.sarc", work / "locked.sarc"
        step("pack", plain, "compress", work / "in", *pack, *jobs, "-o", plain)
        step("pack encrypted", locked, "compress", work / "in", *pack, *jobs, "-o", locked,
             "--encrypt", secret)
        step("pack 5%", work / "p5.sarc", "compress", work / "in", *pack, *jobs, "-o",
             work / "p5.sarc", "--recovery", "5%")
        five = work / "l5.sarc"
        step("pack encrypted 5%", five, "compress", work / "in", *pack, *jobs, "-o", five,
             "--encrypt", "--recovery", "5%", secret)
        back = work / "back.sarc"
        step("encrypt", work / "e.sarc", "encrypt", plain, "-o", work / "e.sarc", secret)
        step("decrypt", back, "decrypt", locked, "-o", back, secret)
        assert digest(back) == digest(plain)
        step("verify", None, "verify", plain, *jobs)
        step("verify encrypted", None, "verify", locked, *jobs, secret)
        out = work / "out"
        step("extract", out, "extract", plain, "-o", out, *jobs)
        step("extract encrypted", out, "extract", locked, "-o", out, *jobs, secret)
        assert digest(out / "data.bin") == digest(work / "in" / "data.bin")
        shutil.rmtree(out)
        step("consolidate", back, "consolidate", plain, "-o", back)
        step("consolidate encrypted", back, "consolidate", locked, "-o", back, secret)
        back.unlink()

        for name, archive, extra in (("", plain, ()), (" encrypted", locked, (secret,))):
            copy = work / "grow.sarc"
            step("append in place" + name, copy, "append", copy, work / "more", "--in-place",
                 *extra, before=lambda a=archive, c=copy: shutil.copyfile(a, c))
        copy.unlink()
        tiny, tiny_locked = work / "t.sarc", work / "tl.sarc"
        run(tool, "compress", work / "small", *pack, "-o", tiny)
        run(tool, "encrypt", tiny, "-o", tiny_locked, secret)
        step("list a tiny one", None, "list", tiny)
        step("list a tiny encrypted one", None, "list", tiny_locked, secret)

        bad, fixed = work / "bad.sarc", work / "fixed.sarc"
        shutil.copyfile(five, bad)
        with open(bad, "r+b") as f:
            f.seek(five.stat().st_size // 3)
            f.write(rng.randbytes(int(five.stat().st_size * 0.04)))
        step("repair without the password", fixed, "repair", bad, "-o", fixed, *jobs)
        assert digest(fixed) == digest(five)
        step("repair with it", fixed, "repair", bad, "-o", fixed, *jobs, secret)
        step("salvage", out, "extract", locked, "-o", out, "--salvage", *jobs, secret)
        assert digest(out / "data.bin") == digest(work / "in" / "data.bin")
        print("# decrypted, extracted, repaired and salvaged: the same bytes")
    finally:
        shutil.rmtree(work)


main()
