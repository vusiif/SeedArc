# SPDX-License-Identifier: GPL-3.0-or-later
"""T4 plan (20261206-t4-constraint-rules-main-001): for each case (a tier and one constraint), the
recipe the rules pick and its one-field neighbours that still meet the same constraint.

    t4_plan.py SEEDARC ESTIMATE_TOOL OUT.json

SEEDARC is the core CLI (it reports the rule's pick when packing a one-file tree); ESTIMATE_TOOL
is the research tool (`recipe-estimate`, the same estimates the rules use). One-field neighbours:
frame one step up / down; LZMA2 dictionary one step up / down (only within the frame: a larger
one gives the same bytes); level one up / down; LZMA2 extreme on / off. Recipes the mapping does
not have are dropped. Run before the measurement; the plan file is the pre-registered list.
"""
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

MIB = 1 << 20
GIB = 1 << 30
FRAMES = ['16MiB', '32MiB', '64MiB', '128MiB', '256MiB', 'whole']
FRAME_BYTES = {'16MiB': 16 * MIB, '32MiB': 32 * MIB, '64MiB': 64 * MIB, '128MiB': 128 * MIB,
               '256MiB': 256 * MIB, 'whole': GIB}
DICTS = ['', '128MiB', '256MiB', '512MiB', '1024MiB']  # '' = the preset's
DICT_BYTES = {'128MiB': 128 * MIB, '256MiB': 256 * MIB, '512MiB': 512 * MIB, '1024MiB': GIB}
CASES = [
    ('fd-medium', 'medium', ['--fast-decode'], ('codec', None)),
    ('z64-smallest', 'smallest', ['--max-extract', str(64 * MIB)], ('frame', 64 * MIB)),
    ('z128-smaller', 'smaller', ['--max-extract', str(128 * MIB)], ('frame', 128 * MIB)),
    ('d1g-smallest', 'smallest', ['--max-decode-memory', str(GIB)], ('decode', GIB)),
    ('d512-smallest', 'smallest', ['--max-decode-memory', str(512 * MIB)], ('decode', 512 * MIB)),
    ('m4g-smallest', 'smallest', ['--max-pack-memory', str(4 * GIB)], ('pack', 4 * GIB)),
    ('m2g-smallest', 'smallest', ['--max-pack-memory', str(2 * GIB)], ('pack', 2 * GIB)),
    ('m1g-smaller', 'smaller', ['--max-pack-memory', str(GIB)], ('pack', GIB)),
]
PATTERN = re.compile(r'^solid/(zstd|lzma2)-(\d+)(e?)(?:-dict(\d+MiB))?(-sdk)?/(g\d+-r\d+)/frame-(\w+)(/dedup)?$')


def parse(text):
    m = PATTERN.match(text)
    if not m:
        raise ValueError('unexpected recipe ' + text)
    codec, level, e, dict_, sdk, plan, frame, dedup = m.groups()
    return dict(codec=codec, level=int(level), extreme=bool(e), dict=dict_ or '', sdk=bool(sdk),
                plan=plan, frame=frame, dedup=bool(dedup))


def text(r):
    return (f"solid/{r['codec']}-{r['level']}{'e' if r['extreme'] else ''}"
            f"{'-dict' + r['dict'] if r['dict'] else ''}{'-sdk' if r['sdk'] else ''}/{r['plan']}"
            f"/frame-{r['frame']}{'/dedup' if r['dedup'] else ''}")


def neighbours(r):
    out = []

    def add(**change):
        n = dict(r, **change)
        if 'frame' in change:  # as the rules do: the dictionary comes down within a smaller frame
            while n['codec'] == 'lzma2' and n['dict'] and DICT_BYTES[n['dict']] > FRAME_BYTES[n['frame']]:
                n['dict'] = DICTS[DICTS.index(n['dict']) - 1]
        if n['codec'] == 'lzma2' and n['dict'] and DICT_BYTES[n['dict']] > FRAME_BYTES[n['frame']]:
            return  # a dictionary larger than the frame gives the same bytes
        out.append((', '.join(f'{k} {r[k]} -> {v}' for k, v in change.items()), text(n)))

    i = FRAMES.index(r['frame'])
    for j in (i - 1, i + 1):
        if 0 <= j < len(FRAMES):
            add(frame=FRAMES[j])
    if r['codec'] == 'lzma2':
        d = DICTS.index(r['dict'])
        for j in (d - 1, d + 1):
            if 0 <= j < len(DICTS):
                add(dict=DICTS[j])
        add(extreme=not r['extreme'])
    top = 19 if r['codec'] == 'zstd' else 9
    for level in (r['level'] - 1, r['level'] + 1):
        if 1 <= level <= top:
            add(level=level)
    return out


def main():
    seedarc, tool, out = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    cases = []
    with tempfile.TemporaryDirectory() as tmp:
        tree = Path(tmp) / 'in'
        tree.mkdir()
        (tree / 'a.txt').write_text('t4 plan\n')
        for n, (name, tier, args, (kind, bound)) in enumerate(CASES):
            p = subprocess.run([seedarc, 'compress', str(tree), '-o', str(Path(tmp) / f'{n}.sarc'),
                                '--tier', tier, *args], capture_output=True, text=True, check=True)
            pick = re.search(r'^recipe: (\S+)', p.stdout, re.M).group(1)
            changes = re.findall(r'^constraint: (.*)$', p.stdout, re.M)
            cands = neighbours(parse(pick))
            est = subprocess.run([tool, 'recipe-estimate', pick, *[c for _, c in cands]],
                                 capture_output=True, text=True, check=True).stdout.splitlines()
            est = [json.loads(line) for line in est]
            for (_, c), e in zip([('rule', pick)] + cands, est):
                if e['recipe'] != c:
                    raise ValueError('not canonical: ' + c)
            rows = []
            for (change, c), e in zip([('rule', pick)] + cands, est):
                r = parse(c)
                ok = {'codec': r['codec'] == 'zstd',
                      'frame': FRAME_BYTES[r['frame']] <= (bound or 0),
                      'decode': e['decode_memory'] <= (bound or 0),
                      'pack': e['pack_memory'] <= (bound or 0)}[kind]
                rows.append(dict(change=change, recipe=c, decode_memory=e['decode_memory'],
                                 pack_memory=e['pack_memory'], meets=ok))
            if not rows[0]['meets']:
                raise ValueError(f'{name}: the rule pick does not meet its own constraint')
            cases.append(dict(case=name, tier=tier, args=args, rule=pick, rule_changes=changes,
                              neighbours=[r for r in rows[1:] if r['meets']],
                              excluded=[r for r in rows[1:] if not r['meets']]))
    recipes = sorted({c['rule'] for c in cases} | {r['recipe'] for c in cases for r in c['neighbours']})
    out.write_text(json.dumps(dict(cases=cases, recipes=recipes), indent=1) + '\n', encoding='utf-8')
    for c in cases:
        print(c['case'], c['rule'], '| neighbours:', len(c['neighbours']), '| excluded:', len(c['excluded']))
    print('unique recipes:', len(recipes))


if __name__ == '__main__':
    main()
