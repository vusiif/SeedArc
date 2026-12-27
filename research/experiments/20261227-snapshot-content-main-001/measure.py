"""Times snapshot comparing contents (the default) against --trust-times.

python -I measure.py <seedarc.exe> <new work folder> <result.jsonl> <name>=<folder> ...
Each folder is copied (times kept) and stored; then one small file is changed, or none, and the
second snapshot is timed on a fresh copy of the archive, the two ways taking turns.
"""
import hashlib
import json
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

REPEATS = 3
exe, work = sys.argv[1], Path(sys.argv[2])
work.mkdir()
out = Path(sys.argv[3]).open('x', encoding='utf-8', newline='\n')


def put(**row):
    print(json.dumps(row, ensure_ascii=False), file=out, flush=True)


def run(*args):
    start = time.perf_counter()
    r = subprocess.run([exe, *map(str, args)], capture_output=True)
    seconds = time.perf_counter() - start
    if r.returncode != 0:
        sys.exit(f"{args}: {r.returncode}\n{r.stderr.decode(errors='replace')}")
    return seconds, r.stdout.decode()


put(kind='tool', seedarc_sha256=hashlib.sha256(Path(exe).read_bytes()).hexdigest(), repeats=REPEATS)
for spec in sys.argv[4:]:
    name, source = spec.split('=', 1)
    tree = work / name
    shutil.copytree(source, tree)
    files = [p for p in tree.rglob('*') if p.is_file()]
    base = work / f'{name}.sarc'
    seconds, _ = run('snapshot', base, tree, '--tier', 'medium')
    put(kind='first', data=name, files=len(files), bytes=sum(p.stat().st_size for p in files),
        archive=base.stat().st_size, seconds=round(seconds, 3))
    time.sleep(4)  # out of the 3 s window
    victim = min((p for p in files if p.stat().st_size > 100), key=lambda p: (p.stat().st_size, str(p)))
    for case in ('no change', 'one file changed'):
        if case == 'one file changed':
            victim.write_bytes(victim.read_bytes() + b'!')
        times = {'default': [], 'trust-times': []}
        said = {}
        for i in range(REPEATS + 1):  # the first round only warms the file cache
            for way in ('default', 'trust-times') if i % 2 else ('trust-times', 'default'):
                copy = work / 'try.sarc'
                shutil.copyfile(base, copy)
                flag = ['--trust-times'] if way == 'trust-times' else []
                seconds, text = run('snapshot', copy, tree, *flag)
                said[way] = text.splitlines()[0]
                copy.unlink()
                if i:
                    times[way].append(round(seconds, 3))
        assert said['default'] == said['trust-times'], said
        put(kind='second', data=name, case=case, said=said['default'], seconds=times,
            median={k: statistics.median(v) for k, v in times.items()})
    shutil.rmtree(tree)
out.close()
