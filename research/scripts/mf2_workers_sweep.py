# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-061: frame-worker sweep for one machine (Linux; wait4 for CPU time and max RSS).

  python3 -I -B mf2_workers_sweep.py --tool SEEDARC_APPEND4_STUDY --tree DIR --work EMPTY_DIR \
      --out RESULT_DIR --recipe R [--recipe R ...] --jobs 1,2,4,... [--rounds 2]

DEV-060 measured SDK mf2 workers on India (4 vCPU): three workers were fastest. Whether the
`--jobs auto` cap for SDK recipes should be cores - 1 or round(cores / 1.4) only shows on a machine
with more cores. Rules (fixed before the run):
  * Each recipe first packs once with `--jobs auto` (records the tool's choice and frame count).
  * Then, per round, every recipe x every jobs value from the list, one run each. Odd rounds go
    up the jobs list, even rounds down it, so slow drift of the machine does not favour one end.
  * Per run: wall clock, user and system CPU, max RSS (wait4), archive size and SHA256. Every
    archive of a recipe must be byte-identical (auto included); the first one is read back with
    `verify`. Archives are deleted after hashing.
  * Results: runs.jsonl (one row per run) and environment.json in RESULT_DIR.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import subprocess
import time


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main():
    a = argparse.ArgumentParser()
    for opt in ('--tool', '--tree', '--work', '--out'):
        a.add_argument(opt, required=True, type=Path)
    a.add_argument('--recipe', action='append', required=True)
    a.add_argument('--jobs', required=True)
    a.add_argument('--rounds', type=int, default=2)
    args = a.parse_args()
    jobs_list = [int(j) for j in args.jobs.split(',')]
    if not jobs_list or min(jobs_list) < 1:
        raise SystemExit('bad --jobs')
    args.work.mkdir(parents=True, exist_ok=False)
    args.out.mkdir(parents=True, exist_ok=True)
    tool = args.tool.resolve(strict=True)
    tree = args.tree.resolve(strict=True)
    rows_path = args.out / 'runs.jsonl'
    cpuinfo = Path('/proc/cpuinfo').read_text().splitlines()
    (args.out / 'environment.json').write_text(json.dumps(dict(
        platform=platform.platform(), python=platform.python_version(), cpu_count=os.cpu_count(),
        affinity=sorted(os.sched_getaffinity(0)), tool_sha256=sha(tool),
        cpu_model=next((l.split(':', 1)[1].strip() for l in cpuinfo if l.startswith('model name')), None),
        mem_total=next(l for l in Path('/proc/meminfo').read_text().splitlines() if l.startswith('MemTotal')),
        jobs=jobs_list, rounds=args.rounds, recipes=args.recipe), indent=1) + '\n')
    digests = {}

    def pack(recipe, jobs, round_no):
        arc = args.work / 'cell.sadx'
        out_log, err_log = args.work / 'pack.out', args.work / 'pack.err'
        argv = [str(tool), '--jobs', str(jobs), 'recipe-pack', 'seed', recipe, str(tree), str(arc)]
        t0 = time.monotonic()
        with out_log.open('wb') as o, err_log.open('wb') as e:
            p = subprocess.Popen(argv, stdout=o, stderr=e)
            _, status, usage = os.wait4(p.pid, 0)
        wall = time.monotonic() - t0
        p.returncode = code = os.waitstatus_to_exitcode(status)
        err = err_log.read_text(errors='replace')
        if code:
            raise SystemExit(f'{recipe} jobs {jobs}: exit {code}\n{err}')
        auto = None
        for line in err.splitlines():
            if line.startswith('{"jobs_auto"'):
                auto = json.loads(line)['jobs_auto']
        digest = sha(arc)
        row = dict(round=round_no, recipe=recipe, jobs=jobs, wall_s=round(wall, 3),
                   user_s=round(usage.ru_utime, 3), sys_s=round(usage.ru_stime, 3),
                   cpu_per_wall=round((usage.ru_utime + usage.ru_stime) / wall, 3),
                   max_rss_kib=usage.ru_maxrss, size=arc.stat().st_size, sha256=digest, jobs_auto=auto)
        with rows_path.open('a', encoding='utf-8') as f:
            f.write(json.dumps(row) + '\n')
        print(json.dumps({k: row[k] for k in ('round', 'recipe', 'jobs', 'wall_s', 'cpu_per_wall')}), flush=True)
        if recipe not in digests:
            digests[recipe] = digest
            v = subprocess.run([str(tool), 'verify', str(arc), str(tree)], capture_output=True, text=True)
            if v.returncode:
                raise SystemExit(f'verify failed for {recipe}\n{v.stdout}\n{v.stderr}')
        elif digests[recipe] != digest:
            raise SystemExit(f'{recipe} jobs {jobs}: bytes differ from the first archive')
        arc.unlink()

    for recipe in args.recipe:
        pack(recipe, 'auto', 0)
    for round_no in range(1, args.rounds + 1):
        order = jobs_list if round_no % 2 else list(reversed(jobs_list))
        for recipe in args.recipe:
            for jobs in order:
                pack(recipe, jobs, round_no)
    (args.out / 'recipe-hashes.json').write_text(json.dumps(digests, indent=1) + '\n')
    for p in ('pack.out', 'pack.err'):
        (args.work / p).unlink(missing_ok=True)
    args.work.rmdir()
    print('done', flush=True)


if __name__ == '__main__':
    main()
