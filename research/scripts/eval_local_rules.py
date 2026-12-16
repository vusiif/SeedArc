# SPDX-License-Identifier: GPL-3.0-or-later
"""Zero-upload local evaluator for frozen SeedArc learned recipe decision rules.

Evaluates a frozen rule-bundle JSON (matching analyze_and_fit.py tree schema)
against one or more local directory trees using extract_tree_features.py and
a local Release seedarc_cli binary. Produces privacy-safe JSON/Markdown reports
containing only aggregate features, routing decisions, archive bytes, wall time,
and roundtrip verification status (never individual file paths).

Examples:
    # Fast routing & feature drift check (no compression):
    python -I -B research/scripts/eval_local_rules.py --rules rules.json \
        --trees-dir /path/to/holdout-r3/files --plan-only --md-out plan.md

    # Full local byte + wall + verify + extract SHA256 roundtrip evaluation:
    python -I -B research/scripts/eval_local_rules.py --rules rules.json \
        --seedarc build/Release/seedarc_cli.exe \
        --tree r3-text=/path/to/holdout-r3/files/text \
        --jobs 4 --reps 2 --extract-check --json-out eval.json --md-out eval.md
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import extract_tree_features as etf  # noqa: E402

MiB = 1 << 20

DEFAULT_BASELINES = {
    'smaller': 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86',
    'medium': 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',
    'faster': 'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',
    'fastest': 'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86',
}


def flatten_features(fdict: dict) -> dict[str, float]:
    flat: dict[str, float] = {}
    for sec in ('tier0', 'tier1a', 'tier1b'):
        sub = fdict.get(sec) or {}
        for k, v in sub.items():
            if isinstance(v, (int, float)) and not isinstance(v, bool):
                flat[f'{sec}.{k}'] = float(v)
    return flat


def validate_tree_node(node: dict, depth: int = 0) -> None:
    if not isinstance(node, dict):
        raise ValueError(f'Decision tree node must be dict, got {type(node).__name__}')
    if 'leaf' in node:
        if not isinstance(node['leaf'], str) or not node['leaf'].startswith('solid/'):
            raise ValueError(f"Invalid leaf recipe: {node['leaf']!r}")
        return
    if depth > 8:
        raise ValueError('Decision tree exceeds safety depth limit (>8)')
    for req in ('feature', 'threshold', 'le', 'gt'):
        if req not in node:
            raise ValueError(f'Decision node missing key {req!r}')
    if not isinstance(node['threshold'], (int, float)) or isinstance(node['threshold'], bool):
        raise ValueError(f"Non-numeric threshold: {node['threshold']!r}")
    validate_tree_node(node['le'], depth + 1)
    validate_tree_node(node['gt'], depth + 1)


def predict_tree(node: dict, feat_map: dict[str, float]) -> tuple[str, list[str]]:
    """Deterministic decision-tree evaluation returning (recipe, human-readable trace)."""
    trace: list[str] = []
    cur = node
    while 'leaf' not in cur:
        fk = cur['feature']
        thr = float(cur['threshold'])
        val = float(feat_map.get(fk, 0.0))
        if val <= thr:
            trace.append(f'{fk}={val:.4g}<={thr:.4g}')
            cur = cur['le']
        else:
            trace.append(f'{fk}={val:.4g}>{thr:.4g}')
            cur = cur['gt']
    return cur['leaf'], trace


def load_rules(path: Path) -> dict:
    data = json.loads(path.read_text(encoding='utf-8'))
    if not isinstance(data, dict) or 'tiers' not in data:
        raise ValueError("Rules JSON must be an object containing a 'tiers' mapping")
    feat_tier = str(data.get('feature_tier', '1b'))
    if feat_tier not in ('0', '1a', '1b'):
        raise ValueError(f'Invalid feature_tier: {feat_tier!r}')
    max_probe = int(data.get('max_probe_files', 512))
    tiers_norm = {}
    for tname, spec in data['tiers'].items():
        if not isinstance(spec, dict) or 'tree' not in spec:
            raise ValueError(f"Tier {tname!r} must contain a 'tree' object")
        baseline = spec.get('baseline') or DEFAULT_BASELINES.get(tname)
        if not baseline:
            raise ValueError(f'Tier {tname!r} has no baseline recipe')
        validate_tree_node(spec['tree'])
        tiers_norm[tname] = {'baseline': baseline, 'tree': spec['tree']}
    return {
        'schema_version': int(data.get('schema_version', 1)),
        'rule_id': str(data.get('rule_id', path.stem)),
        'feature_tier': feat_tier,
        'max_probe_files': max_probe,
        'tiers': tiers_norm,
    }


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with etf.open_path(path).open('rb') as f:
        for blk in iter(lambda: f.read(MiB), b''):
            h.update(blk)
    return h.hexdigest()


def hash_tree_files(root: Path) -> dict[str, tuple[int, str]]:
    """Return {posix_rel_path: (size, sha256)} for all regular files under root."""
    out: dict[str, tuple[int, str]] = {}
    root = root.resolve()
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dirnames.sort()
        filenames.sort()
        dp = Path(dirpath)
        for fn in filenames:
            fp = dp / fn
            op = etf.open_path(fp)
            st = os.lstat(op)
            if not os.path.isfile(op):
                continue
            rel = fp.relative_to(root).as_posix()
            out[rel] = (int(st.st_size), sha256_file(fp))
    return out


def run_seedarc_recipe(
    seedarc: Path,
    tree_dir: Path,
    recipe: str,
    jobs: int,
    reps: int,
    verify: bool,
    extract_check: bool,
    expected_hashes: dict[str, tuple[int, str]] | None,
) -> dict:
    """Compress tree_dir with recipe (reps times), verify, and optionally extract-compare."""
    rep_walls: list[float] = []
    bytes_seen: set[int] = set()
    sha_seen: set[str] = set()
    verify_ok = True
    extract_ok: bool | None = True if extract_check else None
    error: str | None = None

    with tempfile.TemporaryDirectory(prefix='seedarc_local_eval_') as tmp:
        tmp_p = Path(tmp)
        for rep in range(1, reps + 1):
            arc = tmp_p / f'out_r{rep}.sarc'
            cmd = [
                str(seedarc), 'compress',
                str(tree_dir), '-o', str(arc),
                '--recipe', recipe,
                '--jobs', str(jobs),
            ]
            t0 = time.monotonic()
            proc = subprocess.run(cmd, capture_output=True, text=True)
            wall = round(time.monotonic() - t0, 5)
            if proc.returncode != 0 or not arc.is_file():
                return {
                    'ok': False,
                    'recipe': recipe,
                    'error': f'compress exit={proc.returncode}: {(proc.stderr or proc.stdout).strip()[:300]}',
                }
            rep_walls.append(wall)
            bytes_seen.add(arc.stat().st_size)
            sha_seen.add(sha256_file(arc))

            if verify:
                vproc = subprocess.run(
                    [str(seedarc), 'verify', str(arc), '--jobs', str(jobs)],
                    capture_output=True, text=True,
                )
                if vproc.returncode != 0:
                    verify_ok = False
                    error = f'verify exit={vproc.returncode}: {(vproc.stderr or vproc.stdout).strip()[:300]}'
                    break

            if extract_check and rep == 1:
                ext_dir = tmp_p / f'extracted_r{rep}'
                eproc = subprocess.run(
                    [str(seedarc), 'extract', str(arc), '-o', str(ext_dir), '--jobs', str(jobs)],
                    capture_output=True, text=True,
                )
                if eproc.returncode != 0:
                    extract_ok = False
                    error = f'extract exit={eproc.returncode}: {(eproc.stderr or eproc.stdout).strip()[:300]}'
                    break
                actual = hash_tree_files(ext_dir)
                # seedarc extract may wrap root dir name or extract directly depending on CLI flags;
                # normalize if single top-level folder matches tree_dir.name.
                if expected_hashes is not None and actual != expected_hashes:
                    prefix = f'{tree_dir.name}/'
                    stripped = {k[len(prefix):]: v for k, v in actual.items() if k.startswith(prefix)}
                    if len(stripped) == len(actual) and stripped == expected_hashes:
                        actual = stripped
                    else:
                        extract_ok = False
                        error = f'extract mismatch: expected {len(expected_hashes)} files, got {len(actual)}'
                        break
            arc.unlink(missing_ok=True)

    deterministic = (len(bytes_seen) == 1 and len(sha_seen) == 1)
    ok = (error is None and verify_ok and deterministic and (extract_ok is not False))
    if not deterministic and error is None:
        error = f'non-deterministic archive across {reps} reps'
    return {
        'ok': ok,
        'recipe': recipe,
        'bytes': next(iter(bytes_seen)) if len(bytes_seen) == 1 else None,
        'archive_sha256': next(iter(sha_seen)) if len(sha_seen) == 1 else None,
        'deterministic': deterministic,
        'wall_s': min(rep_walls) if rep_walls else None,
        'rep_walls_s': rep_walls,
        'verify_ok': verify_ok,
        'extract_ok': extract_ok,
        'error': error,
    }


def short_rec(r: str) -> str:
    return r.removeprefix('solid/').replace('/g1-r0', '')


def render_md(report: dict) -> str:
    lines = [
        f"# 本地零上传规则评估报告（`{report['rule_id']}`）",
        '',
        f"- 模式：`{'plan-only（仅特征与路由）' if report['plan_only'] else '实测打包+校验'}`",
        f"- 特征层：`tier {report['feature_tier']}`（`max_probe_files={report['max_probe_files']}`）",
        f"- 树数量：{len(report['trees'])}；全部通过：**{'是' if report['all_ok'] else '否'}**",
        '',
        '## 1. 树特征摘要',
        '',
        '| 树 | 文件数 | MiB | dedup | cov | x86 | magicC | text | cjk | ent | he75 | 特征耗时(ms) |',
        '| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |',
    ]
    for t in report['trees']:
        f = t['features_flat']
        lines.append(
            f"| `{t['tree']}` | {int(f.get('tier0.file_count', 0))} | {f.get('tier0.total_bytes', 0)/MiB:.1f} | "
            f"{f.get('tier1a.dedup_ratio', 0):.3f} | {f.get('tier1b.coverage_ratio', 0):.2f} | "
            f"{f.get('tier1b.probe_x86_ratio', 0):.2f} | {f.get('tier1b.probe_magic_compressed_ratio', 0):.2f} | "
            f"{f.get('tier1b.probe_text_ratio', 0):.2f} | {f.get('tier1b.probe_utf8_cjk_ratio', 0):.3f} | "
            f"{f.get('tier1b.probe_weighted_entropy', 0):.2f} | {f.get('tier1b.probe_high_entropy_75_ratio', 0):.2f} | "
            f"{t['feature_wall_s']*1000:.1f} |"
        )

    lines += ['', '## 2. 分档路由与对比结果', '']
    if report['plan_only']:
        lines += [
            '| 树 | 档位 | 基线配方 | 规则配方 | 是否切换 | 决策路径 |',
            '| --- | --- | --- | --- | --- | --- |',
        ]
        for t in report['trees']:
            for tname, ev in t['tiers'].items():
                lines.append(
                    f"| `{t['tree']}` | `{tname}` | `{short_rec(ev['baseline_recipe'])}` | "
                    f"`{short_rec(ev['rule_recipe'])}` | {'否' if ev['same_as_baseline'] else '**是**'} | "
                    f"{' → '.join(ev['trace']) or '(root)'} |"
                )
    else:
        lines += [
            '| 树 | 档位 | 基线 → 规则 | Δ体积 | 墙钟比(规则/基线) | 校验 |',
            '| --- | --- | --- | ---: | ---: | --- |',
        ]
        for t in report['trees']:
            for tname, ev in t['tiers'].items():
                db = ev.get('delta_bytes_pct')
                wr = ev.get('wall_ratio')
                db_s = f'{db:+.2f}%' if db is not None else 'N/A'
                wr_s = f'{wr:.2f}×' if wr is not None else 'N/A'
                arrow = (f"`{short_rec(ev['baseline_recipe'])}` (不变)"
                         if ev['same_as_baseline']
                         else f"`{short_rec(ev['baseline_recipe'])}` → `{short_rec(ev['rule_recipe'])}`")
                lines.append(
                    f"| `{t['tree']}` | `{tname}` | {arrow} | {db_s} | {wr_s} | {'OK' if ev['ok'] else 'FAIL'} |"
                )
    return '\n'.join(lines) + '\n'


def parse_tree_args(tree_specs: list[str], trees_dir: Path | None) -> list[tuple[str, Path]]:
    out: list[tuple[str, Path]] = []
    seen: set[str] = set()
    if trees_dir:
        for sub in sorted(p for p in trees_dir.iterdir() if p.is_dir()):
            out.append((sub.name, sub.resolve()))
            seen.add(sub.name)
    for spec in tree_specs:
        if '=' in spec:
            name, raw_p = spec.split('=', 1)
        else:
            p = Path(spec)
            name, raw_p = p.name, spec
        if name in seen:
            raise ValueError(f'Duplicate tree label: {name!r}')
        p = Path(raw_p).resolve()
        if not p.is_dir():
            raise ValueError(f'Tree directory does not exist: {p}')
        out.append((name, p))
        seen.add(name)
    if not out:
        raise ValueError('No input trees specified (use --tree NAME=DIR or --trees-dir DIR)')
    return out


def evaluate_trees(
    rules: dict,
    trees: list[tuple[str, Path]],
    seedarc: Path | None,
    jobs: int = 4,
    reps: int = 1,
    verify: bool = True,
    extract_check: bool = False,
    plan_only: bool = False,
) -> dict:
    all_ok = True
    tree_reports = []
    for label, tdir in trees:
        t0 = time.monotonic()
        feat_raw = etf.extract_features(tdir, tier=rules['feature_tier'], max_probe_files=rules['max_probe_files'])
        feat_wall = round(time.monotonic() - t0, 5)
        flat = flatten_features(feat_raw)

        expected_hashes = hash_tree_files(tdir) if (not plan_only and extract_check) else None
        cache: dict[str, dict] = {}
        tier_out = {}
        for tname, tspec in rules['tiers'].items():
            base_rec = tspec['baseline']
            rule_rec, trace = predict_tree(tspec['tree'], flat)
            same = (rule_rec == base_rec)
            entry: dict = {
                'baseline_recipe': base_rec,
                'rule_recipe': rule_rec,
                'same_as_baseline': same,
                'trace': trace,
                'ok': True,
            }
            if not plan_only:
                assert seedarc is not None
                for rec in (base_rec, rule_rec):
                    if rec not in cache:
                        cache[rec] = run_seedarc_recipe(
                            seedarc, tdir, rec, jobs=jobs, reps=reps,
                            verify=verify, extract_check=extract_check,
                            expected_hashes=expected_hashes,
                        )
                br = cache[base_rec]
                rr = cache[rule_rec]
                entry['baseline'] = br
                entry['rule'] = rr
                entry['ok'] = bool(br['ok'] and rr['ok'])
                if entry['ok'] and br['bytes'] and rr['bytes'] is not None:
                    entry['delta_bytes'] = rr['bytes'] - br['bytes']
                    entry['delta_bytes_pct'] = round((rr['bytes'] - br['bytes']) / br['bytes'] * 100.0, 4)
                if entry['ok'] and br['wall_s'] and br['wall_s'] > 0 and rr['wall_s'] is not None:
                    entry['wall_ratio'] = round(rr['wall_s'] / br['wall_s'], 4)
                if not entry['ok']:
                    all_ok = False
            tier_out[tname] = entry

        tree_reports.append({
            'tree': label,
            'feature_wall_s': feat_wall,
            'features_flat': flat,
            'tiers': tier_out,
        })

    return {
        'schema_version': rules['schema_version'],
        'rule_id': rules['rule_id'],
        'feature_tier': rules['feature_tier'],
        'max_probe_files': rules['max_probe_files'],
        'plan_only': plan_only,
        'jobs': jobs,
        'reps': reps,
        'all_ok': all_ok,
        'trees': tree_reports,
    }


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description='Zero-upload local evaluator for frozen SeedArc recipe decision rules.')
    p.add_argument('--rules', type=Path, required=True, help='Path to frozen rule bundle JSON')
    p.add_argument('--seedarc', type=Path, help='Path to Release seedarc_cli binary (required unless --plan-only)')
    p.add_argument('--tree', action='append', default=[], help='Tree spec NAME=DIR or DIR (repeatable)')
    p.add_argument('--trees-dir', type=Path, help='Directory whose immediate subdirs are evaluated as trees')
    p.add_argument('--jobs', type=int, default=4)
    p.add_argument('--reps', type=int, default=1)
    p.add_argument('--no-verify', action='store_true')
    p.add_argument('--extract-check', action='store_true', help='Verify extracted files byte-for-byte via SHA256')
    p.add_argument('--plan-only', action='store_true', help='Only extract features and evaluate rule routing')
    p.add_argument('--json-out', type=Path)
    p.add_argument('--md-out', type=Path)
    args = p.parse_args(argv)

    if not args.plan_only and (args.seedarc is None or not args.seedarc.is_file()):
        p.error('--seedarc must point to an existing binary unless --plan-only is set')

    rules = load_rules(args.rules)
    trees = parse_tree_args(args.tree, args.trees_dir)
    rep = evaluate_trees(
        rules,
        trees,
        seedarc=args.seedarc.resolve() if args.seedarc else None,
        jobs=args.jobs,
        reps=args.reps,
        verify=not args.no_verify,
        extract_check=args.extract_check,
        plan_only=args.plan_only,
    )
    md = render_md(rep)
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(rep, indent=2, sort_keys=True, ensure_ascii=False) + '\n', encoding='utf-8')
    if args.md_out:
        args.md_out.parent.mkdir(parents=True, exist_ok=True)
        args.md_out.write_text(md, encoding='utf-8')
    sys.stdout.write(md)
    return 0 if rep['all_ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
