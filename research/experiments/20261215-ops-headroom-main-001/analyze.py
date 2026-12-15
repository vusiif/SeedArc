# SPDX-License-Identifier: GPL-3.0-or-later
"""Analyze research/experiments/20261215-ops-headroom-main-001 raw.jsonl.

    python -I -B analyze.py RAW_JSONL [--json-out OUT_JSON] [--md-out OUT_MD] [--quiet]

Implements the pre-registered decision rules in record.md section 3 without modification:
- Integrity checks: end row present with empty failures, build exit/warnings 0 (when present),
  every eval row has compress.exit == 0, verify_exit == 0 and non-null bytes, and Part P repeats
  produce identical archive bytes for the same (tree, recipe).
- Part S (bytes, around smallest):
    H_S = (base_bytes - min_S_bytes) / base_bytes
- Part P (bytes and wall time, smaller / medium / faster / fastest; wall_s = min of repeats):
    H_size(T) = (bytes(T) - min{bytes(c) | wall(c) <= 1.05 * wall(T)}) / bytes(T)
    H_time(T) = 1 - min{wall(c) | bytes(c) <= bytes(T)} / wall(T)
- A tree has "learnable headroom" iff H_S >= 0.5%, or any tier has H_size >= 0.5% or H_time >= 10%.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import statistics
import sys

SMALLEST_RECIPE = 'solid/lzma2-9e-dict256MiB-sdk/g1-r0/frame-whole/dedup/x86'
TIER_ORDER = ('smaller', 'medium', 'faster', 'fastest')
TIER_POINTS = {
    'smaller': 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86',
    'medium': 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',
    'faster': 'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',
    'fastest': 'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86',
}
EXPECTED_TREES = (
    'cargo', 'rustup', 'npm', 'linux-src', 'native-bin', 'silesia', 'wiki-text',
    'mix-text', 'mix-bin', 'mix-all',
)


def wall_ms(wall_s):
    """Convert rounded-to-ms wall_s float to integer milliseconds for exact ratio comparisons."""
    return round(float(wall_s) * 1000)


def fmt_pct(ratio):
    if ratio is None:
        return 'N/A'
    return f'{ratio * 100:.2f}%'


def fmt_mib(byte_count):
    if byte_count is None:
        return 'N/A'
    return f'{byte_count / (1 << 20):.2f} MiB'


def fmt_bytes(byte_count):
    if byte_count is None:
        return 'N/A'
    return f'{byte_count:,}'


def short_recipe(recipe):
    return recipe.removeprefix('solid/')


def analyze(raw_path):
    raw_path = Path(raw_path)
    rows = []
    with raw_path.open('r', encoding='utf-8') as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError as exc:
                raise ValueError(f'{raw_path}:{lineno}: invalid JSON: {exc}') from exc

    inputs_row = next((r for r in rows if r.get('kind') == 'inputs'), None)
    build_row = next((r for r in rows if r.get('kind') == 'build'), None)
    start_row = next((r for r in rows if r.get('kind') == 'start'), None)
    end_rows = [r for r in rows if r.get('kind') == 'end']
    end_row = end_rows[-1] if end_rows else None
    quick = bool(inputs_row.get('quick')) if inputs_row else False

    issues = []
    if len(end_rows) == 0:
        issues.append('missing end row (run may be incomplete)')
    elif len(end_rows) > 1:
        issues.append(f'found {len(end_rows)} end rows (expected 1)')
    if end_row is not None and end_row.get('failures'):
        issues.append(f"end.failures non-empty ({len(end_row['failures'])}): {end_row['failures']}")
    if build_row is not None:
        if build_row.get('exit') != 0 or build_row.get('warnings') != 0:
            issues.append(f"build not clean: exit={build_row.get('exit')}, warnings={build_row.get('warnings')}")

    tree_meta = {}
    tree_order = []
    mix_meta = {}
    for r in rows:
        k = r.get('kind')
        if k == 'tree':
            t = r['tree']
            tree_meta[t] = {'files': r['files'], 'bytes': r['bytes']}
            if t not in tree_order:
                tree_order.append(t)
        elif k == 'mix':
            mix_meta[r['tree']] = {'shares': r['shares'], 'taken_bytes': r['taken_bytes']}

    eval_rows = [r for r in rows if r.get('kind') == 'eval']
    failed_evals = []
    part_s = defaultdict(list)
    part_p_raw = defaultdict(lambda: defaultdict(list))

    for idx, r in enumerate(eval_rows):
        tree = r.get('tree')
        part = r.get('part')
        recipe = r.get('recipe')
        comp = r.get('compress') or {}
        c_exit = comp.get('exit')
        v_exit = r.get('verify_exit')
        b = r.get('bytes')
        if tree and tree not in tree_order:
            tree_order.append(tree)
        if c_exit != 0 or v_exit != 0 or b is None or b <= 0:
            failed_evals.append({
                'index': idx,
                'part': part,
                'tree': tree,
                'recipe': recipe,
                'role': r.get('role'),
                'rep': r.get('rep'),
                'compress_exit': c_exit,
                'verify_exit': v_exit,
                'bytes': b,
            })
            continue
        if part == 'S':
            part_s[tree].append(r)
        elif part == 'P':
            part_p_raw[tree][recipe].append(r)
        else:
            issues.append(f'unknown eval part {part!r} on tree {tree!r}')

    if failed_evals:
        issues.append(f'{len(failed_evals)} eval rows failed compress/verify')

    if not quick:
        missing_trees = [t for t in EXPECTED_TREES if t not in tree_meta]
        if missing_trees:
            issues.append(f'missing expected trees: {missing_trees}')

    # Aggregate Part P repeats and check determinism.
    part_p = {}
    noise_ratios = []
    for tree in tree_order:
        recipes_map = {}
        for recipe, reps in sorted(part_p_raw[tree].items()):
            byte_set = {r['bytes'] for r in reps}
            if len(byte_set) != 1:
                issues.append(f'Part P byte mismatch on {tree} {recipe}: {sorted(byte_set)}')
            if len(reps) != 2:
                issues.append(f'Part P expected 2 reps on {tree} {recipe}, got {len(reps)}')
            walls = [float(r['compress']['wall_s']) for r in reps]
            min_wall = min(walls)
            max_wall = max(walls)
            if len(walls) >= 2 and min_wall > 0:
                noise_ratios.append(max_wall / min_wall)
            recipes_map[recipe] = {
                'recipe': recipe,
                'bytes': reps[0]['bytes'],
                'wall_s': min_wall,
                'wall_ms': wall_ms(min_wall),
                'rep_walls_s': walls,
                'maxrss_bytes': max(int(r['compress']['maxrss_bytes']) for r in reps),
                'reps': len(reps),
                'bytes_consistent': len(byte_set) == 1,
            }
        part_p[tree] = recipes_map

    # Per-tree evaluation per record.md section 3.
    trees_out = {}
    for tree in tree_order:
        triggers = []

        # Part S
        s_rows = part_s[tree]
        base_rows = [r for r in s_rows if r.get('role') == 'base']
        s_result = None
        if len(base_rows) != 1:
            issues.append(f'Part S expected 1 base row on {tree}, got {len(base_rows)}')
        else:
            base = base_rows[0]
            if base['recipe'] != SMALLEST_RECIPE:
                issues.append(f'Part S base recipe mismatch on {tree}: {base["recipe"]}')
            base_bytes = int(base['bytes'])
            best_s = min(s_rows, key=lambda r: (int(r['bytes']), r['recipe'] != SMALLEST_RECIPE, r['recipe']))
            best_bytes = int(best_s['bytes'])
            diff_bytes = base_bytes - best_bytes
            h_s = diff_bytes / base_bytes
            h_s_hit = diff_bytes * 200 >= base_bytes  # >= 0.5% exact
            if h_s_hit:
                triggers.append('H_S')

            improving_neighbours = []
            for r in s_rows:
                if r.get('role') == 'neighbour' and int(r['bytes']) < base_bytes:
                    nb_diff = base_bytes - int(r['bytes'])
                    improving_neighbours.append({
                        'factor': r.get('factor'),
                        'value': r.get('value'),
                        'recipe': r['recipe'],
                        'bytes': int(r['bytes']),
                        'saved_bytes': nb_diff,
                        'saved_ratio': round(nb_diff / base_bytes, 6),
                        'wall_s': float(r['compress']['wall_s']),
                    })
            improving_neighbours.sort(key=lambda x: (-x['saved_bytes'], x['recipe']))

            combo_rows = [r for r in s_rows if r.get('role') == 'combo']
            loo_rows = [r for r in s_rows if r.get('role') == 'leave-one-out']

            s_result = {
                'candidates': len(s_rows),
                'base_recipe': base['recipe'],
                'base_bytes': base_bytes,
                'base_wall_s': float(base['compress']['wall_s']),
                'base_maxrss_bytes': int(base['compress']['maxrss_bytes']),
                'best_recipe': best_s['recipe'],
                'best_role': best_s.get('role'),
                'best_bytes': best_bytes,
                'best_wall_s': float(best_s['compress']['wall_s']),
                'best_maxrss_bytes': int(best_s['compress']['maxrss_bytes']),
                'saved_bytes': diff_bytes,
                'h_s': round(h_s, 6),
                'meets_threshold': h_s_hit,
                'improving_neighbours': improving_neighbours,
                'combo': [{
                    'recipe': r['recipe'],
                    'factors': r.get('factors'),
                    'bytes': int(r['bytes']),
                    'saved_bytes': base_bytes - int(r['bytes']),
                    'saved_ratio': round((base_bytes - int(r['bytes'])) / base_bytes, 6),
                } for r in combo_rows],
                'leave_one_out': [{
                    'left_out': r.get('left_out'),
                    'recipe': r['recipe'],
                    'bytes': int(r['bytes']),
                    'saved_bytes': base_bytes - int(r['bytes']),
                    'saved_ratio': round((base_bytes - int(r['bytes'])) / base_bytes, 6),
                } for r in loo_rows],
            }

        # Part P
        p_map = part_p[tree]
        p_candidates = list(p_map.values())
        tiers_out = {}
        for tier_name in TIER_ORDER:
            tier_recipe = TIER_POINTS[tier_name]
            t_entry = p_map.get(tier_recipe)
            if t_entry is None:
                if not quick:
                    issues.append(f'Part P missing tier {tier_name} ({tier_recipe}) on {tree}')
                tiers_out[tier_name] = None
                continue

            t_bytes = int(t_entry['bytes'])
            t_wall_s = float(t_entry['wall_s'])
            t_wall_ms = int(t_entry['wall_ms'])

            # H_size: wall(c) <= 1.05 * wall(T)  <=>  wall_ms(c) * 100 <= wall_ms(T) * 105
            size_eligible = [c for c in p_candidates if c['wall_ms'] * 100 <= t_wall_ms * 105]
            best_size = min(
                size_eligible,
                key=lambda c: (c['bytes'], c['wall_ms'], c['recipe'] != tier_recipe, c['recipe']),
            )
            size_diff = t_bytes - best_size['bytes']
            h_size = size_diff / t_bytes
            h_size_hit = size_diff * 200 >= t_bytes  # >= 0.5% exact
            if h_size_hit:
                triggers.append(f'{tier_name}:H_size')

            # H_time: bytes(c) <= bytes(T)
            time_eligible = [c for c in p_candidates if c['bytes'] <= t_bytes]
            best_time = min(
                time_eligible,
                key=lambda c: (c['wall_ms'], c['bytes'], c['recipe'] != tier_recipe, c['recipe']),
            )
            if t_wall_ms > 0:
                h_time = 1.0 - (best_time['wall_ms'] / t_wall_ms)
                h_time_hit = best_time['wall_ms'] * 10 <= t_wall_ms * 9  # >= 10% exact
            else:
                h_time = None
                h_time_hit = False
            if h_time_hit:
                triggers.append(f'{tier_name}:H_time')

            tiers_out[tier_name] = {
                'tier_recipe': tier_recipe,
                'bytes': t_bytes,
                'wall_s': t_wall_s,
                'rep_walls_s': t_entry['rep_walls_s'],
                'maxrss_bytes': t_entry['maxrss_bytes'],
                'h_size': round(h_size, 6),
                'h_size_meets': h_size_hit,
                'best_size_recipe': best_size['recipe'],
                'best_size_bytes': best_size['bytes'],
                'best_size_wall_s': best_size['wall_s'],
                'best_size_saved_bytes': size_diff,
                'h_time': round(h_time, 6) if h_time is not None else None,
                'h_time_meets': h_time_hit,
                'best_time_recipe': best_time['recipe'],
                'best_time_bytes': best_time['bytes'],
                'best_time_wall_s': best_time['wall_s'],
            }

        trees_out[tree] = {
            'meta': tree_meta.get(tree),
            'mix': mix_meta.get(tree),
            'part_s': s_result,
            'part_p_candidates': len(p_candidates),
            'tiers': tiers_out,
            'has_headroom': bool(triggers),
            'triggers': triggers,
        }

    trees_with_headroom = [t for t in tree_order if trees_out[t]['has_headroom']]
    trees_without_headroom = [t for t in tree_order if not trees_out[t]['has_headroom']]

    noise_summary = {
        'pairs': len(noise_ratios),
        'median_ratio': round(statistics.median(noise_ratios), 4) if noise_ratios else None,
        'max_ratio': round(max(noise_ratios), 4) if noise_ratios else None,
        'over_5pct': sum(1 for r in noise_ratios if r > 1.05),
        'over_10pct': sum(1 for r in noise_ratios if r > 1.10),
    }

    return {
        'raw_path': str(raw_path.name),
        'quick': quick,
        'host': start_row.get('host') if start_row else None,
        'platform': start_row.get('platform') if start_row else None,
        'cpu_count': start_row.get('cpu_count') if start_row else None,
        'cpu_model': start_row.get('cpu_model') if start_row else None,
        'cli_sha256': start_row.get('cli_sha256') if start_row else None,
        'inputs': inputs_row,
        'build': build_row,
        'elapsed_s': end_row.get('elapsed_s') if end_row else None,
        'eval_count': len(eval_rows),
        'integrity': {
            'ok': len(issues) == 0,
            'issues': issues,
            'failed_evals': failed_evals,
        },
        'thresholds': {
            'h_s_min': 0.005,
            'h_size_min': 0.005,
            'h_time_min': 0.10,
            'wall_slack': 1.05,
        },
        'repeat_noise': noise_summary,
        'trees_order': tree_order,
        'trees': trees_out,
        'summary': {
            'total_trees': len(tree_order),
            'trees_with_headroom': trees_with_headroom,
            'trees_without_headroom': trees_without_headroom,
            'decision': 'continue_round2' if trees_with_headroom else 'stop_learned_selection',
        },
    }


def render_markdown(report):
    lines = []
    integ = report['integrity']
    summ = report['summary']
    lines.append('# ops-headroom 第一轮分析汇总')
    lines.append('')
    lines.append(f"- 完整性核对：**{'通过' if integ['ok'] else '存在异常'}**（eval 行数 {report['eval_count']}，"
                 f"失败 {len(integ['failed_evals'])}，总耗时 {report['elapsed_s']} s）")
    if report['host']:
        lines.append(f"- 运行环境：{report['host']} / {report['cpu_model']}（{report['cpu_count']} vCPU），"
                     f"CLI SHA256 `{str(report['cli_sha256'])[:12]}...`")
    if not integ['ok']:
        lines.append('- **异常清单**：')
        for item in integ['issues']:
            lines.append(f'  - {item}')
    noise = report['repeat_noise']
    if noise['pairs']:
        lines.append(f"- Part P 重复测量噪声（max/min，共 {noise['pairs']} 对）："
                     f"中位 {noise['median_ratio']:.4f}×，最大 {noise['max_ratio']:.4f}×，"
                     f"超 5% 计 {noise['over_5pct']} 对，超 10% 计 {noise['over_10pct']} 对。")

    lines.append('')
    lines.append('## 1. 预登记判定总表（record.md §3）')
    lines.append('')
    lines.append('| 树 | 原始大小 | smallest H_S | smaller (H_size / H_time) | medium (H_size / H_time) | '
                 'faster (H_size / H_time) | fastest (H_size / H_time) | 判定 | 触发项 |')
    lines.append('| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- | --- |')

    for tree in report['trees_order']:
        td = report['trees'][tree]
        meta = td['meta'] or {}
        s = td['part_s']
        h_s_str = fmt_pct(s['h_s']) if s else 'N/A'
        if s and s['meets_threshold']:
            h_s_str = f'**{h_s_str}**'

        tier_cells = []
        for tn in TIER_ORDER:
            t = td['tiers'].get(tn)
            if t is None:
                tier_cells.append('N/A')
                continue
            hs = fmt_pct(t['h_size'])
            ht = fmt_pct(t['h_time'])
            if t['h_size_meets']:
                hs = f'**{hs}**'
            if t['h_time_meets']:
                ht = f'**{ht}**'
            tier_cells.append(f'{hs} / {ht}')

        verdict = '**有余量**' if td['has_headroom'] else '无余量'
        trig = ', '.join(td['triggers']) if td['triggers'] else '-'
        lines.append(f"| {tree} | {fmt_mib(meta.get('bytes'))} | {h_s_str} | "
                     f"{' | '.join(tier_cells)} | {verdict} | {trig} |")

    lines.append('')
    if summ['trees_with_headroom']:
        lines.append(f"**总体结论**：{len(summ['trees_with_headroom'])}/{summ['total_trees']} 棵树达到预登记门槛"
                     f"（{', '.join(summ['trees_with_headroom'])}），判定为**存在可学余量**，可进入第二轮设计。")
    else:
        lines.append(f"**总体结论**：0/{summ['total_trees']} 棵树达到预登记门槛，"
                     f"按 record.md §3.4，学习式选种本轮到此为止。")

    lines.append('')
    lines.append('## 2. Part S（smallest 邻域）明细')
    lines.append('')
    lines.append('| 树 | 基线字节 | 最优字节 | 节省 | H_S | 最优角色 | 最优配方 | 优于基线的单因素邻居 |')
    lines.append('| --- | ---: | ---: | ---: | ---: | --- | --- | --- |')
    for tree in report['trees_order']:
        s = report['trees'][tree]['part_s']
        if not s:
            lines.append(f'| {tree} | N/A | N/A | N/A | N/A | N/A | N/A | N/A |')
            continue
        nbs = ', '.join(
            f"{n['factor']}={n['value']} ({fmt_pct(n['saved_ratio'])})"
            for n in s['improving_neighbours'][:5]
        ) or '-'
        lines.append(
            f"| {tree} | {fmt_bytes(s['base_bytes'])} | {fmt_bytes(s['best_bytes'])} | "
            f"{fmt_bytes(s['saved_bytes'])} | {fmt_pct(s['h_s'])} | {s['best_role']} | "
            f"`{short_recipe(s['best_recipe'])}` | {nbs} |"
        )

    lines.append('')
    lines.append('## 3. Part P（其余四档）达标与替代配方明细')
    lines.append('')
    lines.append('| 树 | 档位 | 现行字节 | 现行墙钟(s) | H_size | H_size 最优配方 | H_time | H_time 最优配方 |')
    lines.append('| --- | --- | ---: | ---: | ---: | --- | ---: | --- |')
    for tree in report['trees_order']:
        td = report['trees'][tree]
        for tn in TIER_ORDER:
            t = td['tiers'].get(tn)
            if not t:
                continue
            hs_rec = short_recipe(t['best_size_recipe'])
            ht_rec = short_recipe(t['best_time_recipe'])
            hs_str = f"**{fmt_pct(t['h_size'])}**" if t['h_size_meets'] else fmt_pct(t['h_size'])
            ht_str = f"**{fmt_pct(t['h_time'])}**" if t['h_time_meets'] else fmt_pct(t['h_time'])
            lines.append(
                f"| {tree} | {tn} | {fmt_bytes(t['bytes'])} | {t['wall_s']:.3f} | "
                f"{hs_str} | `{hs_rec}` ({t['best_size_wall_s']:.3f}s) | "
                f"{ht_str} | `{ht_rec}` ({t['best_time_wall_s']:.3f}s) |"
            )

    return '\n'.join(lines) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description='Analyze ops-headroom raw.jsonl per record.md §3.')
    parser.add_argument('raw_jsonl', help='Path to raw.jsonl from ops_task.py')
    parser.add_argument('--json-out', help='Write machine-readable summary JSON to this path')
    parser.add_argument('--md-out', help='Write Markdown report to this path')
    parser.add_argument('--quiet', action='store_true', help='Do not print Markdown report to stdout')
    args = parser.parse_args(argv)

    report = analyze(args.raw_jsonl)
    md = render_markdown(report)

    if args.json_out:
        out_p = Path(args.json_out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False) + '\n', encoding='utf-8')
    if args.md_out:
        md_p = Path(args.md_out)
        md_p.parent.mkdir(parents=True, exist_ok=True)
        md_p.write_text(md, encoding='utf-8')
    if not args.quiet:
        sys.stdout.write(md)

    return 0 if report['integrity']['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
