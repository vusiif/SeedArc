# SPDX-License-Identifier: GPL-3.0-or-later
"""Analyze research/experiments/20261215-ops-codec-probe-neon-001 raw.jsonl.

    python -I -B analyze.py RAW_JSONL [--json-out OUT_JSON] [--md-out OUT_MD] [--quiet]

Implements the pre-registered decision rules in record.md section 3 without modification:
- Integrity: build_core/build_probe 0 exit & 0 warnings (when present), self_check exit 0 with
  3 ok cases, end.failures empty, every eval exit 0 with probe.ok == True, and repeat runs
  produce identical compressed_frame_bytes and frames_crc32c.
- Part A (lc, lp, pb): G_lcpb = (base_bytes - cand_bytes) / base_bytes >= 0.5% (exact integer)
  on >= 1 tree (also checks wall <= 1.05x base).
- Part B / C (fb x mc):
  * strict dominance over level-9 (fb64_mc48) or 9e (fb273_mc512): bytes -0.5% at wall <= 1.05x
    OR wall -10% at bytes <= baseline;
  * cross-tree knee: same (fb, mc) achieves wall <= 0.75x 9e (-25% faster) AND bytes <= 1.005x 9e
    (+0.5% max size cost) on >= 3 trees (Part B) or >= 2 trees (Part C).
  * hc5 vs hc4: dominance on >= 2 trees.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import statistics
import sys


def wall_ms(wall_s):
    return round(float(wall_s) * 1000)


def fmt_pct(ratio, signed=False):
    if ratio is None:
        return 'N/A'
    return f'{ratio * 100:+.2f}%' if signed else f'{ratio * 100:.2f}%'


def fmt_bytes(n):
    return 'N/A' if n is None else f'{n:,}'


def analyze(raw_path):
    raw_path = Path(raw_path)
    rows = [json.loads(line) for line in raw_path.read_text(encoding='utf-8').splitlines() if line.strip()]

    inputs_row = next((r for r in rows if r.get('kind') == 'inputs'), None)
    start_row = next((r for r in rows if r.get('kind') == 'start'), None)
    build_core = next((r for r in rows if r.get('kind') == 'build_core'), None)
    build_probe = next((r for r in rows if r.get('kind') == 'build_probe'), None)
    self_check = next((r for r in rows if r.get('kind') == 'self_check'), None)
    end_rows = [r for r in rows if r.get('kind') == 'end']
    end_row = end_rows[-1] if end_rows else None
    quick = bool(inputs_row.get('quick')) if inputs_row else False

    issues = []
    if len(end_rows) != 1:
        issues.append(f'expected 1 end row, got {len(end_rows)}')
    if end_row and end_row.get('failures'):
        issues.append(f"end.failures non-empty: {end_row['failures']}")
    for tag, row in (('build_core', build_core), ('build_probe', build_probe)):
        if row is not None and (row.get('exit') != 0 or row.get('warnings') != 0):
            issues.append(f'{tag} not clean: {row}')
    if self_check is None or self_check.get('exit') != 0 or len(self_check.get('cases') or []) != 3:
        issues.append(f'self_check missing or failed: {self_check}')

    tree_meta = {}
    tree_order = []
    for r in rows:
        if r.get('kind') == 'tree':
            tree_meta[r['tree']] = {'files': r['files'], 'bytes': r['bytes']}
            if r['tree'] not in tree_order:
                tree_order.append(r['tree'])

    eval_rows = [r for r in rows if r.get('kind') == 'eval']
    failed_evals = []
    grouped = defaultdict(lambda: defaultdict(lambda: defaultdict(list)))  # part -> tree -> config -> rows

    for idx, r in enumerate(eval_rows):
        proc = r.get('proc') or {}
        probe = r.get('probe') or {}
        if proc.get('exit') != 0 or probe.get('ok') is not True:
            failed_evals.append({'index': idx, 'part': r.get('part'), 'tree': r.get('tree'),
                                 'config': r.get('config'), 'rep': r.get('rep'), 'exit': proc.get('exit')})
            continue
        grouped[r['part']][r['tree']][r['config']].append(r)

    if failed_evals:
        issues.append(f'{len(failed_evals)} evals failed')

    # Aggregate repeats (min encode_wall_s; exact byte & crc determinism check).
    agg = defaultdict(lambda: defaultdict(dict))
    noise_ratios = []
    for part, by_tree in grouped.items():
        for tree, by_cfg in by_tree.items():
            for cfg, rs in by_cfg.items():
                bset = {int(x['probe']['compressed_frame_bytes']) for x in rs}
                cset = {x['probe']['frames_crc32c'] for x in rs}
                if len(bset) != 1 or len(cset) != 1:
                    issues.append(f'non-deterministic bytes/crc on {part} {tree} {cfg}')
                if part in ('B', 'C') and len(rs) != 2:
                    issues.append(f'expected 2 reps on {part} {tree} {cfg}, got {len(rs)}')
                enc_walls = [float(x['probe']['encode_wall_s']) for x in rs]
                if len(enc_walls) >= 2 and min(enc_walls) > 0:
                    noise_ratios.append(max(enc_walls) / min(enc_walls))
                agg[part][tree][cfg] = {
                    'config': cfg,
                    'params': rs[0]['params'],
                    'bytes': int(rs[0]['probe']['compressed_frame_bytes']),
                    'raw_bytes': int(rs[0]['probe']['raw_bytes']),
                    'frames': int(rs[0]['probe']['frames']),
                    'frames_crc32c': rs[0]['probe']['frames_crc32c'],
                    'encode_wall_s': min(enc_walls),
                    'encode_wall_ms': wall_ms(min(enc_walls)),
                    'rep_encode_walls_s': enc_walls,
                    'decode_wall_s': min(float(x['probe']['decode_wall_s']) for x in rs),
                    'maxrss_bytes': max(int(x['proc']['maxrss_bytes']) for x in rs),
                    'reps': len(rs),
                }

    # --- Part A evaluation: (lc, lp, pb) ---
    part_a_out = {}
    part_a_hits = []
    for tree in tree_order:
        cmap = agg['A'].get(tree, {})
        base = cmap.get('lc3_lp0_pb2')
        if not base:
            continue
        b_bytes = base['bytes']
        b_ms = base['encode_wall_ms']
        best = min(cmap.values(), key=lambda c: (c['bytes'], c['encode_wall_ms'], c['config'] != 'lc3_lp0_pb2', c['config']))
        diff = b_bytes - best['bytes']
        gain = diff / b_bytes
        meets_bytes = diff * 200 >= b_bytes  # >= 0.5%
        wall_ok = (b_ms == 0) or (best['encode_wall_ms'] * 100 <= b_ms * 105)
        if meets_bytes:
            part_a_hits.append({'tree': tree, 'config': best['config'], 'gain': round(gain, 6), 'wall_ok': wall_ok})
        part_a_out[tree] = {
            'base_bytes': b_bytes,
            'base_wall_s': base['encode_wall_s'],
            'best_config': best['config'],
            'best_bytes': best['bytes'],
            'best_wall_s': best['encode_wall_s'],
            'saved_bytes': diff,
            'gain': round(gain, 6),
            'meets_0_5pct': meets_bytes,
            'wall_within_5pct': wall_ok,
            'all': {k: {'bytes': v['bytes'], 'delta_ratio': round((v['bytes'] - b_bytes) / b_bytes, 6),
                        'encode_wall_s': v['encode_wall_s']}
                    for k, v in sorted(cmap.items())},
        }

    # Helper for Part B / C fb x mc evaluation
    def eval_fb_mc(part, base9_name, base9e_name, knee_min_trees):
        trees_here = [t for t in tree_order if t in agg[part]]
        per_tree = {}
        knee_counts = defaultdict(list)
        dom_hits = []
        hc5_hits = []

        for tree in trees_here:
            cmap = agg[part][tree]
            b9 = cmap.get(base9_name)
            b9e = cmap.get(base9e_name)
            if not b9 or not b9e:
                issues.append(f'{part} missing baseline on {tree}')
                continue

            bt_cands = {k: v for k, v in cmap.items() if 'bt4_' in k}
            rows_tree = {}
            for name, c in sorted(bt_cands.items()):
                # Relative to 9e
                size_vs_9e = (c['bytes'] - b9e['bytes']) / b9e['bytes']
                time_vs_9e = (1.0 - c['encode_wall_ms'] / b9e['encode_wall_ms']) if b9e['encode_wall_ms'] > 0 else 0.0
                # Knee check: wall <= 0.75 * wall(9e)  AND  bytes <= 1.005 * bytes(9e)
                is_knee = (
                    name not in (base9_name, base9e_name)
                    and b9e['encode_wall_ms'] > 0
                    and c['encode_wall_ms'] * 4 <= b9e['encode_wall_ms'] * 3
                    and c['bytes'] * 200 <= b9e['bytes'] * 201
                )
                if is_knee:
                    knee_counts[name].append(tree)

                # Strict dominance over 9 or 9e (out-of-space only)
                dom = []
                if name not in (base9_name, base9e_name):
                    for btag, brow in (('9', b9), ('9e', b9e)):
                        if (c['encode_wall_ms'] * 100 <= brow['encode_wall_ms'] * 105
                                and (brow['bytes'] - c['bytes']) * 200 >= brow['bytes']):
                            dom.append(f'size_over_{btag}')
                        if (c['bytes'] <= brow['bytes']
                                and brow['encode_wall_ms'] > 0
                                and c['encode_wall_ms'] * 10 <= brow['encode_wall_ms'] * 9):
                            dom.append(f'time_over_{btag}')
                if dom:
                    dom_hits.append({'tree': tree, 'config': name, 'reasons': dom,
                                     'size_vs_9e': round(size_vs_9e, 6), 'time_vs_9e': round(time_vs_9e, 6)})

                rows_tree[name] = {
                    'bytes': c['bytes'],
                    'encode_wall_s': c['encode_wall_s'],
                    'decode_wall_s': c['decode_wall_s'],
                    'size_vs_9e': round(size_vs_9e, 6),
                    'time_saved_vs_9e': round(time_vs_9e, 6),
                    'is_knee': is_knee,
                    'dominates': dom,
                }

            # Optional hc5 vs hc4 check (Part B)
            hc_cmp = None
            if 'hc4_fb64_mc32' in cmap and 'hc5_fb64_mc32' in cmap:
                h4, h5 = cmap['hc4_fb64_mc32'], cmap['hc5_fb64_mc32']
                sz_gain = (h4['bytes'] - h5['bytes']) / h4['bytes']
                tm_gain = (1.0 - h5['encode_wall_ms'] / h4['encode_wall_ms']) if h4['encode_wall_ms'] > 0 else 0.0
                h5_dom = (
                    (h5['encode_wall_ms'] * 100 <= h4['encode_wall_ms'] * 105 and (h4['bytes'] - h5['bytes']) * 200 >= h4['bytes'])
                    or (h5['bytes'] <= h4['bytes'] and h4['encode_wall_ms'] > 0 and h5['encode_wall_ms'] * 10 <= h4['encode_wall_ms'] * 9)
                )
                if h5_dom:
                    hc5_hits.append(tree)
                hc_cmp = {
                    'hc4_bytes': h4['bytes'], 'hc4_wall_s': h4['encode_wall_s'],
                    'hc5_bytes': h5['bytes'], 'hc5_wall_s': h5['encode_wall_s'],
                    'size_gain': round(sz_gain, 6), 'time_gain': round(tm_gain, 6), 'hc5_dominates': h5_dom,
                }

            per_tree[tree] = {'configs': rows_tree, 'hc5_vs_hc4': hc_cmp}

        knee_winners = {k: v for k, v in sorted(knee_counts.items()) if len(v) >= knee_min_trees}
        return {
            'trees': trees_here,
            'per_tree': per_tree,
            'knee_by_config': {k: v for k, v in sorted(knee_counts.items())},
            'knee_winners': knee_winners,
            'dominance_hits': dom_hits,
            'hc5_dominates_trees': hc5_hits,
            'worth_candidate': bool(knee_winners or dom_hits),
            'hc5_notable': len(hc5_hits) >= 2,
        }

    part_b_out = eval_fb_mc('B', 'bt4_fb64_mc48', 'bt4_fb273_mc512', knee_min_trees=3)
    part_c_out = eval_fb_mc('C', 's_bt4_fb64_mc48', 's_bt4_fb273_mc512', knee_min_trees=2)

    return {
        'raw_path': raw_path.name,
        'quick': quick,
        'host': start_row.get('host') if start_row else None,
        'cpu_model': start_row.get('cpu_model') if start_row else None,
        'cpu_count': start_row.get('cpu_count') if start_row else None,
        'probe_sha256': start_row.get('probe_sha256') if start_row else None,
        'elapsed_s': end_row.get('elapsed_s') if end_row else None,
        'eval_count': len(eval_rows),
        'integrity': {'ok': len(issues) == 0, 'issues': issues, 'failed_evals': failed_evals},
        'repeat_noise': {
            'pairs': len(noise_ratios),
            'median_ratio': round(statistics.median(noise_ratios), 4) if noise_ratios else None,
            'max_ratio': round(max(noise_ratios), 4) if noise_ratios else None,
        },
        'trees_order': tree_order,
        'part_a': {'trees': part_a_out, 'hits': part_a_hits, 'worth_candidate': bool(part_a_hits)},
        'part_b': part_b_out,
        'part_c': part_c_out,
    }


def render_markdown(rep):
    lines = ['# ops-codec-probe-r0（路线 B）分析汇总', '']
    integ = rep['integrity']
    lines.append(f"- 完整性核对：**{'通过' if integ['ok'] else '异常'}**（eval {rep['eval_count']} 次，失败 {len(integ['failed_evals'])}，总耗时 {rep['elapsed_s']} s）")
    if rep['repeat_noise']['pairs']:
        rn = rep['repeat_noise']
        lines.append(f"- 重复编码噪声（max/min，{rn['pairs']} 对）：中位 {rn['median_ratio']:.4f}×，最大 {rn['max_ratio']:.4f}×")
    if not integ['ok']:
        for item in integ['issues']:
            lines.append(f'  - 异常：{item}')

    lines += ['', '## 1. 子实验 A：`(lc, lp, pb)` 零时间开销体积移位（`medium` 32 MiB）', '',
              '| 树 | 基线 `(3,0,2)` 字节 | 最优组合 | 最优字节 | 节省比例 | 墙钟 ≤1.05× | 达标 (≥0.5%) |',
              '| --- | ---: | --- | ---: | ---: | --- | --- |']
    for t in rep['trees_order']:
        a = rep['part_a']['trees'].get(t)
        if not a:
            continue
        lines.append(f"| {t} | {fmt_bytes(a['base_bytes'])} | `{a['best_config']}` | {fmt_bytes(a['best_bytes'])} | "
                     f"{fmt_pct(a['gain'])} | {'是' if a['wall_within_5pct'] else '否'} | "
                     f"{'**是**' if a['meets_0_5pct'] else '否'} |")
    lines.append(f"\n- **子实验 A 判定**：{'**值得纳入映射候选**' if rep['part_a']['worth_candidate'] else '未达 0.5% 门槛，不扩映射'}。")

    for label, key in (('2. 子实验 B：`medium`（32 MiB）`fb × mc` 前沿', 'part_b'),
                       ('3. 子实验 C：`smaller`（256 MiB / dict128）`fb × mc` 前沿', 'part_c')):
        sec = rep[key]
        lines += ['', f'## {label}', '']
        lines.append(f"- **判定**：{'**值得纳入映射候选**' if sec['worth_candidate'] else '未达预登记门槛'}")
        lines.append(f"- 达标跨树拐点（墙钟省 ≥25% 且字节增 ≤+0.5%）：`{sec['knee_winners']}`")
        lines.append(f"- 严格支配命中数：{len(sec['dominance_hits'])}")
        if key == 'part_b':
            lines.append(f"- `hc5` 相对 `hc4` 支配树：{sec['hc5_dominates_trees']}（{'值得关注' if sec['hc5_notable'] else '未达门槛'}）")
        lines += ['', '| 树 | 配置 | 帧字节 | 相对 `9e` 体积 | 编码墙钟(s) | 相对 `9e` 提速 | 拐点 |',
                  '| --- | --- | ---: | ---: | ---: | ---: | --- |']
        for t in sec['trees']:
            for cname, row in sec['per_tree'][t]['configs'].items():
                lines.append(f"| {t} | `{cname}` | {fmt_bytes(row['bytes'])} | {fmt_pct(row['size_vs_9e'], True)} | "
                             f"{row['encode_wall_s']:.3f} | {fmt_pct(row['time_saved_vs_9e'], True)} | "
                             f"{'**是**' if row['is_knee'] else '-'} |")
    return '\n'.join(lines) + '\n'


def main(argv=None):
    p = argparse.ArgumentParser(description='Analyze ops-codec-probe-r0 raw.jsonl.')
    p.add_argument('raw_jsonl')
    p.add_argument('--json-out')
    p.add_argument('--md-out')
    p.add_argument('--quiet', action='store_true')
    args = p.parse_args(argv)
    rep = analyze(args.raw_jsonl)
    md = render_markdown(rep)
    if args.json_out:
        out = Path(args.json_out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(rep, indent=2, sort_keys=True, ensure_ascii=False) + '\n', encoding='utf-8')
    if args.md_out:
        out = Path(args.md_out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(md, encoding='utf-8')
    if not args.quiet:
        sys.stdout.write(md)
    return 0 if rep['integrity']['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
