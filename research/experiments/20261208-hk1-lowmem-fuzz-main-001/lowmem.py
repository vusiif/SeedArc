# SPDX-License-Identifier: GPL-3.0-or-later
"""hk1 small-machine run (20261208-hk1-lowmem-fuzz-main-001): every tier on a ~192 MiB synthetic tree.

    lowmem.py SEEDARC GEN_MIXED WORK OUT.jsonl

Tree: one 160 MiB file (gen_mixed.py seed 11, split over frames) and 32 files of 1 MiB (seeds
100..131). For each tier, fastest to smallest: compress with --jobs auto, then
verify, then a full extract compared file by file (SHA-256). Peak RSS and CPU from wait4.
A failure is recorded and the next tier still runs; nothing is retried.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

seedarc, gen, work, out = sys.argv[1], sys.argv[2], Path(sys.argv[3]), Path(sys.argv[4])
TIERS = ['fastest', 'faster', 'medium', 'smaller', 'smallest']


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def timed(argv):
    t0 = time.monotonic()
    proc = subprocess.Popen([str(a) for a in argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    _, status, usage = os.wait4(proc.pid, 0)
    text = proc.stdout.read().decode(errors='replace').replace(str(work), '<work>')
    return dict(wall_s=round(time.monotonic() - t0, 2), user_s=round(usage.ru_utime, 2),
                sys_s=round(usage.ru_stime, 2), maxrss_bytes=usage.ru_maxrss * 1024,
                exit=os.waitstatus_to_exitcode(status), output=text[-3000:])


tree = work / 'tree'
(tree / 'small').mkdir(parents=True)
subprocess.run([sys.executable, '-I', '-B', gen, str(tree / 'big.bin'), '160', '11'], check=True)
for i in range(32):
    subprocess.run([sys.executable, '-I', '-B', gen, str(tree / 'small' / f's{i:02d}.bin'), '1', str(100 + i)],
                   check=True)
want = {p.relative_to(tree).as_posix(): sha(p) for p in tree.rglob('*') if p.is_file()}
mem = {l.split(':')[0]: l.split(':')[1].strip() for l in Path('/proc/meminfo').read_text().splitlines()
       if l.startswith(('MemTotal', 'SwapTotal'))}
cgroup = Path('/proc/self/cgroup').read_text().strip().split('::')[-1]
limits = {}
for name in ('memory.max', 'memory.swap.max', 'cpu.max'):
    p = Path('/sys/fs/cgroup' + cgroup) / name
    limits[name] = p.read_text().strip() if p.exists() else None
with out.open('a') as log:
    log.write(json.dumps(dict(kind='start', files=len(want), bytes=sum(p.stat().st_size for p in tree.rglob('*')
                                                                       if p.is_file()),
                              meminfo=mem, cgroup_limits=limits, cpus=os.cpu_count())) + '\n')
    for tier in TIERS:
        archive = work / f'{tier}.sarc'
        dest = work / f'x-{tier}'
        row = dict(kind='tier', tier=tier, pack=timed([seedarc, 'compress', tree, '-o', archive, '--tier', tier, '--jobs', 'auto']))
        if row['pack']['exit'] == 0:
            row['archive_bytes'] = archive.stat().st_size
            row['verify'] = timed([seedarc, 'verify', archive])
            row['extract'] = timed([seedarc, 'extract', archive, '-o', dest])
            if row['extract']['exit'] == 0:
                got = {p.relative_to(dest).as_posix(): sha(p) for p in dest.rglob('*') if p.is_file()}
                row['tree_equal'] = got == want
        for p in (archive, dest):
            if p.is_dir():
                shutil.rmtree(p)
            elif p.exists():
                p.unlink()
        log.write(json.dumps(row, sort_keys=True) + '\n')
        log.flush()
        print(tier, row['pack']['exit'], row['pack']['maxrss_bytes'], row.get('tree_equal'), flush=True)
shutil.rmtree(tree)
