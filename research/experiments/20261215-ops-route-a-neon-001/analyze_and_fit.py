# SPDX-License-Identifier: GPL-3.0-or-later
"""Analyze Route A (in1 + optional us2 raw.jsonl), report incompressible crossover p*,
and evaluate depth<=3 deterministic decision trees via Group K-Fold + Tier 0/1a/1b ablation.

    python -I -B analyze_and_fit.py IN1_RAW_JSONL [--us2 US2_RAW_JSONL]
        [--json-out OUT_JSON] [--md-out OUT_MD] [--quiet]
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import statistics
import sys

TIER_ORDER = ('smaller', 'medium', 'faster', 'fastest')
TIER_RECIPES = {
    'smaller': 'solid/lzma2-9e-dict128MiB-sdk/g1-r0/frame-256MiB/dedup/x86',
    'medium': 'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',
    'faster': 'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',
    'fastest': 'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86',
}
CROSSOVER_RECIPES = (
    'solid/zstd-3/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-9/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-12/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-15/g1-r0/frame-32MiB/dedup/x86',
    'solid/zstd-17/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-1-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-3-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-5-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-9-sdk/g1-r0/frame-32MiB/dedup/x86',
    'solid/lzma2-9e-sdk/g1-r0/frame-32MiB/dedup/x86',
)

FEATURE_SETS = {
    'tier0': [
        'tier0.total_bytes', 'tier0.file_count', 'tier0.max_file_bytes',
        'tier0.share_gt_16mib', 'tier0.share_gt_32mib', 'tier0.dup_size_upper_ratio',
        'tier0.ext_text_src_ratio', 'tier0.ext_bin_exec_ratio',
        'tier0.ext_compressed_media_ratio', 'tier0.ext_office_zip_ratio', 'tier0.ext_other_ratio',
    ],
    'tier0_1a': [
        'tier0.total_bytes', 'tier0.file_count', 'tier0.max_file_bytes',
        'tier0.share_gt_16mib', 'tier0.share_gt_32mib', 'tier0.dup_size_upper_ratio',
        'tier0.ext_text_src_ratio', 'tier0.ext_bin_exec_ratio',
        'tier0.ext_compressed_media_ratio', 'tier0.ext_office_zip_ratio', 'tier0.ext_other_ratio',
        'tier1a.dedup_ratio', 'tier1a.unique_bytes',
    ],
    'tier0_1a_1b': [
        'tier0.total_bytes', 'tier0.file_count', 'tier0.max_file_bytes',
        'tier0.share_gt_16mib', 'tier0.share_gt_32mib', 'tier0.dup_size_upper_ratio',
        'tier0.ext_text_src_ratio', 'tier0.ext_bin_exec_ratio',
        'tier0.ext_compressed_media_ratio', 'tier0.ext_office_zip_ratio', 'tier0.ext_other_ratio',
        'tier1a.dedup_ratio', 'tier1a.unique_bytes',
        'tier1b.probe_x86_ratio', 'tier1b.probe_magic_compressed_ratio',
        'tier1b.probe_text_ratio', 'tier1b.probe_utf8_cjk_ratio',
        'tier1b.probe_weighted_entropy', 'tier1b.probe_high_entropy_75_ratio',
        'tier1b.probe_high_entropy_70_ratio',
    ],
}


def wall_ms(s):
    return round(float(s) * 1000)


def short_rec(r):
    return r.removeprefix('solid/').replace('/g1-r0', '')


def load_jsonl(path: Path):
    return [json.loads(l) for l in path.read_text(encoding='utf-8').splitlines() if l.strip()]


def flatten_features(fdict):
    flat = {}
    for sec in ('tier0', 'tier1a', 'tier1b'):
        sub = fdict.get(sec) or {}
        for k, v in sub.items():
            if isinstance(v, (int, float)) and not isinstance(v, bool):
                flat[f'{sec}.{k}'] = float(v)
    return flat


def utility_score(cand, base, mode='size_under_time'):
    """Safe gain score for a candidate recipe relative to default tier recipe `base`.
    Returns gain (higher is better) or heavy penalty if violating guardrails."""
    b_bytes, b_ms = base['bytes'], base['wall_ms']
    c_bytes, c_ms = cand['bytes'], cand['wall_ms']
    size_gain = (b_bytes - c_bytes) / b_bytes
    time_gain = (1.0 - c_ms / b_ms) if b_ms > 0 else 0.0
    if mode == 'size_under_time':
        # Must not slow down >5%, must not grow >0.1%
        if c_ms * 100 > b_ms * 105 or c_bytes * 1000 > b_bytes * 1001:
            return -10.0 - max(0.0, -size_gain) - max(0.0, -time_gain)
        return size_gain + 0.05 * max(0.0, time_gain)
    # time_under_size: must not grow >0.1%, maximize time saved
    if c_bytes * 1000 > b_bytes * 1001:
        return -10.0 - max(0.0, -size_gain)
    return time_gain + 0.5 * max(0.0, size_gain)


def best_constant_recipe(tree_names, evals_by_tree, tier_rec, cand_pool, mode):
    best_r = tier_rec
    best_val = sum(utility_score(evals_by_tree[t][tier_rec], evals_by_tree[t][tier_rec], mode) for t in tree_names)
    for r in cand_pool:
        if not all(r in evals_by_tree[t] for t in tree_names):
            continue
        val = sum(utility_score(evals_by_tree[t][r], evals_by_tree[t][tier_rec], mode) for t in tree_names)
        if val > best_val + 1e-12:
            best_val = val
            best_r = r
    return best_r, best_val


def fit_tree(tree_names, features_by_tree, evals_by_tree, tier_rec, cand_pool, feat_keys, mode, max_depth=3, min_leaf=2):
    """Exact greedy shallow decision tree (max_depth<=3) optimizing direct guardrail-penalized utility."""
    const_r, const_val = best_constant_recipe(tree_names, evals_by_tree, tier_rec, cand_pool, mode)
    if max_depth == 0 or len(tree_names) < 2 * min_leaf:
        return {'leaf': const_r, 'n': len(tree_names), 'train_val': round(const_val, 5)}

    best_split = None
    best_gain = const_val + 1e-6
    for fk in feat_keys:
        vals = sorted({features_by_tree[t].get(fk, 0.0) for t in tree_names})
        if len(vals) < 2:
            continue
        for i in range(len(vals) - 1):
            # Fixed-point rounded midpoint threshold for readable deterministic rules
            thr = round((vals[i] + vals[i + 1]) / 2.0, 4)
            left = [t for t in tree_names if features_by_tree[t].get(fk, 0.0) <= thr]
            right = [t for t in tree_names if features_by_tree[t].get(fk, 0.0) > thr]
            if len(left) < min_leaf or len(right) < min_leaf:
                continue
            _, lv = best_constant_recipe(left, evals_by_tree, tier_rec, cand_pool, mode)
            _, rv = best_constant_recipe(right, evals_by_tree, tier_rec, cand_pool, mode)
            if lv + rv > best_gain:
                best_gain = lv + rv
                best_split = (fk, thr, left, right)

    if best_split is None:
        return {'leaf': const_r, 'n': len(tree_names), 'train_val': round(const_val, 5)}

    fk, thr, left, right = best_split
    return {
        'feature': fk,
        'threshold': thr,
        'n': len(tree_names),
        'le': fit_tree(left, features_by_tree, evals_by_tree, tier_rec, cand_pool, feat_keys, mode, max_depth - 1, min_leaf),
        'gt': fit_tree(right, features_by_tree, evals_by_tree, tier_rec, cand_pool, feat_keys, mode, max_depth - 1, min_leaf),
    }


def predict_tree(node, feat_map):
    while 'leaf' not in node:
        if feat_map.get(node['feature'], 0.0) <= node['threshold']:
            node = node['le']
        else:
            node = node['gt']
    return node['leaf']


def analyze(in1_path: Path, us2_path: Path | None = None):
    in1_rows = load_jsonl(in1_path)
    issues = []
    failed_evals = []

    def check_run(rows, tag):
        end_rows = [r for r in rows if r.get('kind') == 'end']
        if len(end_rows) != 1:
            issues.append(f'{tag}: expected 1 end row, got {len(end_rows)}')
        elif end_rows[0].get('failures'):
            issues.append(f"{tag}: end.failures non-empty: {end_rows[0]['failures']}")
        b = next((r for r in rows if r.get('kind') == 'build'), None)
        if b is not None and (b.get('exit') != 0 or b.get('warnings') != 0):
            issues.append(f'{tag}: build not clean: {b}')
        return end_rows[-1] if end_rows else None

    in1_end = check_run(in1_rows, 'in1')
    us2_rows = load_jsonl(us2_path) if us2_path else []
    us2_end = check_run(us2_rows, 'us2') if us2_path else None

    tree_meta = {}
    tree_order = []
    features_by_tree = {}
    for r in in1_rows:
        if r.get('kind') == 'tree':
            t = r['tree']
            tree_meta[t] = {'group': r['group'], 'files': r['files'], 'bytes': r['bytes'], 'shares': r['shares']}
            if t not in tree_order:
                tree_order.append(t)
        elif r.get('kind') == 'features':
            features_by_tree[r['tree']] = flatten_features(r['features'])

    # Aggregate in1 evals
    in1_raw = defaultdict(lambda: defaultdict(list))
    for r in in1_rows:
        if r.get('kind') != 'eval':
            continue
        c = r.get('compress') or {}
        if c.get('exit') != 0 or r.get('verify_exit') != 0 or not r.get('bytes'):
            failed_evals.append({'role': 'in1', 'tree': r.get('tree'), 'recipe': r.get('recipe'), 'rep': r.get('rep')})
            continue
        in1_raw[r['tree']][r['recipe']].append(r)

    evals_in1 = defaultdict(dict)
    noise_ratios = []
    for t in tree_order:
        for rec, rs in sorted(in1_raw[t].items()):
            bset = {r['bytes'] for r in rs}
            sset = {r['archive_sha256'] for r in rs}
            if len(bset) != 1 or len(sset) != 1:
                issues.append(f'in1 non-deterministic repeat on {t} {rec}')
            walls = [float(r['compress']['wall_s']) for r in rs]
            if len(walls) >= 2 and min(walls) > 0:
                noise_ratios.append(max(walls) / min(walls))
            evals_in1[t][rec] = {
                'recipe': rec,
                'bytes': rs[0]['bytes'],
                'archive_sha256': rs[0]['archive_sha256'],
                'wall_s': min(walls),
                'wall_ms': wall_ms(min(walls)),
                'rep_walls_s': walls,
                'maxrss_bytes': max(int(r['compress']['maxrss_bytes']) for r in rs),
            }

    # Check us2 evals & cross-CPU SHA256 anchor matches
    us2_anchors_checked = 0
    us2_anchors_matched = 0
    us2_extra_bytes = defaultdict(dict)
    for r in us2_rows:
        if r.get('kind') != 'eval':
            continue
        c = r.get('compress') or {}
        if c.get('exit') != 0 or r.get('verify_exit') != 0 or not r.get('bytes'):
            failed_evals.append({'role': 'us2', 'tree': r.get('tree'), 'recipe': r.get('recipe'), 'rep': r.get('rep')})
            continue
        t, rec = r['tree'], r['recipe']
        if t in evals_in1 and rec in evals_in1[t]:
            us2_anchors_checked += 1
            if r['archive_sha256'] == evals_in1[t][rec]['archive_sha256'] and r['bytes'] == evals_in1[t][rec]['bytes']:
                us2_anchors_matched += 1
            else:
                issues.append(f'cross-CPU SHA mismatch on {t} {rec}')
        else:
            prev = us2_extra_bytes[t].get(rec)
            if prev is not None and (prev['bytes'] != r['bytes'] or prev['archive_sha256'] != r['archive_sha256']):
                issues.append(f'us2 non-deterministic repeat on {t} {rec}')
            us2_extra_bytes[t][rec] = {'bytes': r['bytes'], 'archive_sha256': r['archive_sha256']}

    # Summarize us2 extra pure-byte recipes against in1 anchors
    us2_extra_summary = {}
    if us2_extra_bytes:
        all_us2_recs = sorted({rec for m in us2_extra_bytes.values() for rec in m})
        for rec in all_us2_recs:
            deltas_faster = []
            deltas_medium = []
            beats_in1_min = 0
            n_trees = 0
            for t in tree_order:
                if rec not in us2_extra_bytes.get(t, {}) or t not in evals_in1:
                    continue
                n_trees += 1
                ub = us2_extra_bytes[t][rec]['bytes']
                if TIER_RECIPES['faster'] in evals_in1[t]:
                    fb = evals_in1[t][TIER_RECIPES['faster']]['bytes']
                    deltas_faster.append((ub - fb) / fb)
                if TIER_RECIPES['medium'] in evals_in1[t]:
                    mb = evals_in1[t][TIER_RECIPES['medium']]['bytes']
                    deltas_medium.append((ub - mb) / mb)
                in1_min = min(e['bytes'] for e in evals_in1[t].values())
                if ub < in1_min:
                    beats_in1_min += 1
            us2_extra_summary[short_rec(rec)] = {
                'recipe': rec,
                'trees': n_trees,
                'mean_delta_vs_faster': round(sum(deltas_faster) / len(deltas_faster), 5) if deltas_faster else None,
                'min_delta_vs_faster': round(min(deltas_faster), 5) if deltas_faster else None,
                'mean_delta_vs_medium': round(sum(deltas_medium) / len(deltas_medium), 5) if deltas_medium else None,
                'min_delta_vs_medium': round(min(deltas_medium), 5) if deltas_medium else None,
                'beats_in1_min_count': beats_in1_min,
            }

    if failed_evals:
        issues.append(f'{len(failed_evals)} evals failed')

    # 1. Incompressible crossover boundary p* report (Group 1)
    crossover = {}
    for base in ('bin', 'src', 'zh'):
        grad = []
        for p in (0, 15, 30, 50, 75, 100):
            tname = 'hard-100' if p == 100 else f'{base}-{p}'
            if tname not in evals_in1:
                continue
            em = evals_in1[tname]
            z15 = em.get(TIER_RECIPES['faster'])
            row = {'p_hard': p, 'tree': tname, 'features': {
                k: features_by_tree.get(tname, {}).get(k)
                for k in ('tier0.ext_compressed_media_ratio', 'tier1b.probe_high_entropy_75_ratio',
                          'tier1b.probe_weighted_entropy', 'tier1b.probe_utf8_cjk_ratio', 'tier1b.probe_x86_ratio')
            }, 'recipes': {}}
            for rec in CROSSOVER_RECIPES:
                if rec not in em:
                    continue
                e = em[rec]
                row['recipes'][short_rec(rec)] = {
                    'bytes': e['bytes'],
                    'wall_s': e['wall_s'],
                    'size_vs_zstd15': round((e['bytes'] - z15['bytes']) / z15['bytes'], 5) if z15 else None,
                    'wall_ratio_vs_zstd15': round(e['wall_s'] / z15['wall_s'], 3) if (z15 and z15['wall_s'] > 0) else None,
                }
            grad.append(row)
        crossover[base] = grad

    # 2. Per-tree headroom & Oracle labels on in1
    headroom = {}
    for t in tree_order:
        em = evals_in1[t]
        cands = list(em.values())
        t_out = {}
        for tname in TIER_ORDER:
            trec = TIER_RECIPES[tname]
            if trec not in em:
                continue
            base = em[trec]
            sz_ok = [c for c in cands if c['wall_ms'] * 100 <= base['wall_ms'] * 105]
            best_sz = min(sz_ok, key=lambda c: (c['bytes'], c['wall_ms'], c['recipe'] != trec, c['recipe']))
            tm_ok = [c for c in cands if c['bytes'] <= base['bytes']]
            best_tm = min(tm_ok, key=lambda c: (c['wall_ms'], c['bytes'], c['recipe'] != trec, c['recipe']))
            t_out[tname] = {
                'base_bytes': base['bytes'],
                'base_wall_s': base['wall_s'],
                'h_size': round((base['bytes'] - best_sz['bytes']) / base['bytes'], 6),
                'best_size_recipe': best_sz['recipe'],
                'h_time': round(1.0 - best_tm['wall_ms'] / base['wall_ms'], 6) if base['wall_ms'] > 0 else 0.0,
                'best_time_recipe': best_tm['recipe'],
            }
        headroom[t] = t_out

    # 3. Group K-Fold decision tree evaluation + Tier 0 / 1a / 1b ablation
    cand_pool = sorted({rec for t in tree_order for rec in evals_in1[t]})
    groups = sorted({tree_meta[t]['group'] for t in tree_order})
    ablation = {}
    for tier_name in ('faster', 'medium', 'smaller'):
        trec = TIER_RECIPES[tier_name]
        valid_trees = [t for t in tree_order if trec in evals_in1[t] and t in features_by_tree]
        if len(valid_trees) < 4:
            continue
        ablation[tier_name] = {}
        for mode in ('size_under_time', 'time_under_size'):
            oracle_gain = []
            for t in valid_trees:
                b = evals_in1[t][trec]
                cands = list(evals_in1[t].values())
                if mode == 'size_under_time':
                    ok = [c for c in cands if c['wall_ms'] * 100 <= b['wall_ms'] * 105]
                    best = min(ok, key=lambda c: c['bytes'])
                    oracle_gain.append((b['bytes'] - best['bytes']) / b['bytes'])
                else:
                    ok = [c for c in cands if c['bytes'] * 1000 <= b['bytes'] * 1001]
                    best = min(ok, key=lambda c: c['wall_ms'])
                    oracle_gain.append((1.0 - best['wall_ms'] / b['wall_ms']) if b['wall_ms'] > 0 else 0.0)
            mean_oracle = sum(oracle_gain) / len(oracle_gain)

            mode_res = {'mean_oracle_gain': round(mean_oracle, 6), 'tiers': {}}
            for fset_name, fkeys in FEATURE_SETS.items():
                cv_size_deltas = []
                cv_time_gains = []
                preds = {}
                for hold_g in groups:
                    test_t = [t for t in valid_trees if tree_meta[t]['group'] == hold_g]
                    train_t = [t for t in valid_trees if tree_meta[t]['group'] != hold_g]
                    if not test_t or len(train_t) < 2:
                        continue
                    model = fit_tree(train_t, features_by_tree, evals_in1, trec, cand_pool, fkeys, mode, max_depth=3, min_leaf=2)
                    for t in test_t:
                        pr = predict_tree(model, features_by_tree[t])
                        if pr not in evals_in1[t]:
                            issues.append(f'cv prediction {pr} missing on {t}; fell back to {trec}')
                            pr = trec
                        preds[t] = pr
                        b = evals_in1[t][trec]
                        c = evals_in1[t][pr]
                        cv_size_deltas.append((c['bytes'] - b['bytes']) / b['bytes'])
                        cv_time_gains.append((1.0 - c['wall_ms'] / b['wall_ms']) if b['wall_ms'] > 0 else 0.0)
                full_model = fit_tree(valid_trees, features_by_tree, evals_in1, trec, cand_pool, fkeys, mode, max_depth=3, min_leaf=2)
                mean_cv_gain = (-sum(cv_size_deltas) / len(cv_size_deltas)) if (mode == 'size_under_time' and cv_size_deltas) else (
                    (sum(cv_time_gains) / len(cv_time_gains)) if cv_time_gains else 0.0
                )
                worst_size_reg = max(cv_size_deltas) if cv_size_deltas else 0.0
                worst_wall_reg = max(-g for g in cv_time_gains) if cv_time_gains else 0.0
                recovery = (mean_cv_gain / mean_oracle) if mean_oracle > 1e-9 else 0.0
                passes_gate = (
                    mean_oracle >= 0.005
                    and recovery >= 0.50
                    and worst_size_reg <= 0.001
                    and worst_wall_reg <= 0.05
                )
                mode_res['tiers'][fset_name] = {
                    'mean_cv_gain': round(mean_cv_gain, 6),
                    'recovery_of_oracle': round(recovery, 4),
                    'worst_size_regression': round(worst_size_reg, 6),
                    'worst_wall_regression': round(worst_wall_reg, 6),
                    'passes_gate': passes_gate,
                    'full_tree_model': full_model,
                }
            ablation[tier_name][mode] = mode_res

    return {
        'integrity': {'ok': len(issues) == 0, 'issues': issues, 'failed_evals': failed_evals},
        'in1_elapsed_s': in1_end.get('elapsed_s') if in1_end else None,
        'us2_elapsed_s': us2_end.get('elapsed_s') if us2_end else None,
        'cross_cpu_anchors': {'checked': us2_anchors_checked, 'matched': us2_anchors_matched},
        'repeat_noise': {
            'pairs': len(noise_ratios),
            'median_ratio': round(statistics.median(noise_ratios), 4) if noise_ratios else None,
            'max_ratio': round(max(noise_ratios), 4) if noise_ratios else None,
        },
        'trees_order': tree_order,
        'crossover': crossover,
        'headroom': headroom,
        'ablation': ablation,
        'us2_extra_summary': us2_extra_summary,
    }


def render_md(rep):
    lines = ['# ops-route-a-r0 分析与决策树消融报告', '']
    integ = rep['integrity']
    cc = rep['cross_cpu_anchors']
    lines.append(f"- 完整性：**{'通过' if integ['ok'] else '异常'}**（in1 耗时 {rep['in1_elapsed_s']} s，us2 耗时 {rep['us2_elapsed_s']} s，失败 {len(integ['failed_evals'])}）")
    lines.append(f"- 跨 CPU 锚点核对（in1 vs us2）：**{cc['matched']} / {cc['checked']}** 逐字节一致")
    if rep['repeat_noise']['pairs']:
        rn = rep['repeat_noise']
        lines.append(f"- in1 重复测量噪声：{rn['pairs']} 对，中位 {rn['median_ratio']:.4f}×，最大 {rn['max_ratio']:.4f}×")
    if not integ['ok']:
        for item in integ['issues']:
            lines.append(f'  - 异常：{item}')

    lines += ['', '## 1. 不可压反转边界 $p^*$（相对现行 `faster` = `zstd-15/32MiB`）']
    for base, rows in rep['crossover'].items():
        if not rows:
            continue
        lines += ['', f'### 基底 `{base}`', '',
                  '| 不可压占比 | 树 | 4KiB 高熵占比 | `zstd-15` (MB/s) | `lzma2-1` (Δ体积/时间比) | `lzma2-3` (Δ体积/时间比) | `lzma2-5` (Δ体积/时间比) | `zstd-17` (Δ体积/时间比) |',
                  '| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |']
        for r in rows:
            recs = r['recipes']
            z15 = recs.get('zstd-15/frame-32MiB/dedup/x86')
            z15_s = f"{z15['bytes']/1e6:.2f} / {z15['wall_s']:.2f}s" if z15 else 'N/A'
            def fmt_c(k):
                v = recs.get(k)
                if not v or v['size_vs_zstd15'] is None:
                    return 'N/A'
                wr = f"{v['wall_ratio_vs_zstd15']:.2f}×" if v['wall_ratio_vs_zstd15'] is not None else 'N/A'
                return f"{v['size_vs_zstd15']*100:+.2f}% / {wr}"
            he = r['features'].get('tier1b.probe_high_entropy_75_ratio')
            he_s = f'{he*100:.1f}%' if he is not None else 'N/A'
            lines.append(
                f"| {r['p_hard']}% | {r['tree']} | {he_s} | {z15_s} | "
                f"{fmt_c('lzma2-1-sdk/frame-32MiB/dedup/x86')} | "
                f"{fmt_c('lzma2-3-sdk/frame-32MiB/dedup/x86')} | "
                f"{fmt_c('lzma2-5-sdk/frame-32MiB/dedup/x86')} | "
                f"{fmt_c('zstd-17/frame-32MiB/dedup/x86')} |"
            )

    lines += ['', '## 2. 决策树分层消融（Group K-Fold，深度 ≤ 3）', '',
              '| 档位 | 目标 | Oracle 均值 | 特征层 | CV 均值收益 | 追回率 | 最差体积退化 | 最差墙钟退化 | 过门槛 |',
              '| --- | --- | ---: | --- | ---: | ---: | ---: | ---: | --- |']
    for tname, modes in rep['ablation'].items():
        for mname, mdata in modes.items():
            for fname, fdata in mdata['tiers'].items():
                lines.append(
                    f"| {tname} | {mname} | {mdata['mean_oracle_gain']*100:.2f}% | `{fname}` | "
                    f"{fdata['mean_cv_gain']*100:.2f}% | {fdata['recovery_of_oracle']*100:.1f}% | "
                    f"{fdata['worst_size_regression']*100:+.2f}% | {fdata['worst_wall_regression']*100:+.2f}% | "
                    f"{'**是**' if fdata['passes_gate'] else '否'} |"
                )

    if rep.get('us2_extra_summary'):
        lines += ['', '## 3. `vps-us2` 扩展纯字节配方汇总（对照 `in1` 锚点）', '',
                  '| 扩展配方 | 覆盖树数 | 均值 Δ vs `faster` | 最佳 Δ vs `faster` | 均值 Δ vs `medium` | 最佳 Δ vs `medium` | 超越 `in1` 全集最小字节树数 |',
                  '| --- | ---: | ---: | ---: | ---: | ---: | ---: |']
        for srec, d in rep['us2_extra_summary'].items():
            def fmt_p(x):
                return f'{x*100:+.2f}%' if x is not None else 'N/A'
            lines.append(
                f"| `{srec}` | {d['trees']} | {fmt_p(d['mean_delta_vs_faster'])} | {fmt_p(d['min_delta_vs_faster'])} | "
                f"{fmt_p(d['mean_delta_vs_medium'])} | {fmt_p(d['min_delta_vs_medium'])} | {d['beats_in1_min_count']} |"
            )
    return '\n'.join(lines) + '\n'


def main(argv=None):
    p = argparse.ArgumentParser(description='Analyze Route A results and fit shallow decision trees.')
    p.add_argument('in1_raw', type=Path)
    p.add_argument('--us2', type=Path)
    p.add_argument('--json-out', type=Path)
    p.add_argument('--md-out', type=Path)
    p.add_argument('--quiet', action='store_true')
    args = p.parse_args(argv)

    rep = analyze(args.in1_raw, args.us2)
    md = render_md(rep)
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(rep, indent=2, sort_keys=True, ensure_ascii=False) + '\n', encoding='utf-8')
    if args.md_out:
        args.md_out.parent.mkdir(parents=True, exist_ok=True)
        args.md_out.write_text(md, encoding='utf-8')
    if not args.quiet:
        sys.stdout.write(md)
    return 0 if rep['integrity']['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
