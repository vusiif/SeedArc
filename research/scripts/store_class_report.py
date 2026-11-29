# SPDX-License-Identifier: GPL-3.0-or-later
"""DEV-056: tables and rule evaluation from store_class_probe.py's raw.jsonl.

  python -I research/scripts/store_class_report.py RAW_JSONL [RAW_JSONL...] > report.md

Ground truth: a file is "not worth compressing" when LZMA preset 6 saves less than 2% of it
(full_ratio >= 0.98). Candidate rules decide Store before compressing:
- category: KindProbe category is image, audio, video or archive;
- sample>=T: the zstd-1 sample ratio is at least T;
- formats+sample: a fixed list of compressed formats is stored, everything else by sample>=0.97;
- interior>=T and formats+interior: the same with the interior slices (25 / 50 / 75%), where present.
For each rule: bytes stored, the bytes that compressing would have saved on the files it stored
(the loss), the LZMA-6 time those files cost (the saving), and the incompressible bytes it still
compresses (the waste). Files smaller than 4 KiB are listed but left out of the rule tables.
"""
import collections
import json
import sys

TRUTH = 0.98
SMALL = 4096
CATEGORY_STORE = {'image', 'audio', 'video', 'archive'}
MIXED = {'disk', 'executable', 'container', 'package'}
COMPRESSED_FORMATS = {'jpeg', 'png', 'gif', 'webp', 'heic', 'avif', 'jp2', 'mp4', 'mov', 'mkv', 'webm', 'flv',
                      'mp3', 'aac', 'ogg', 'flac', 'opus', 'm4a', 'zip', '7z', 'rar', 'gzip', 'xz', 'zstd', 'bzip2',
                      'lz', 'cab', 'apk', 'jar', 'docx', 'xlsx', 'pptx', 'epub', 'woff', 'woff2'}


def scaled_seconds(r):
    return r['full_lzma6_s'] * (r['size'] / r['full_bytes']) if r['full_bytes'] else 0.0


def rules():
    yield 'category', lambda r: r['category'] in CATEGORY_STORE
    for t in (0.95, 0.97, 0.99):
        yield f'sample>={t}', lambda r, t=t: r['sample_ratio'] is not None and r['sample_ratio'] >= t
    yield 'formats+sample', lambda r: (r['format_id'] in COMPRESSED_FORMATS or
                                       (r['sample_ratio'] is not None and r['sample_ratio'] >= 0.97))
    for t in (0.95, 0.97, 0.99):
        yield f'interior>={t}', lambda r, t=t: r.get('interior_ratio') is not None and r['interior_ratio'] >= t
    yield 'formats+interior', lambda r: (r['format_id'] in COMPRESSED_FORMATS or
                                         (r.get('interior_ratio') is not None and r['interior_ratio'] >= 0.97))
    yield 'formats only', lambda r: r['format_id'] in COMPRESSED_FORMATS
    # Disc images, executables, containers and packages mix compressed and plain regions (the
    # first Downloads run: ISO, installers, MSI, APK): one per-file sample misjudges them.
    yield 'formats+interior, not mixed', lambda r: (
        r['format_id'] in COMPRESSED_FORMATS or
        (r['category'] not in MIXED and r.get('interior_ratio') is not None and r['interior_ratio'] >= 0.97))


def main(paths):
    rows = [json.loads(line) for p in paths for line in open(p, encoding='utf-8')]
    big = [r for r in rows if r['size'] >= SMALL and r['full_ratio'] is not None]
    total = sum(r['size'] for r in rows)
    print(f'{len(rows)} files, {total:,} B; {len(big)} files of at least {SMALL} B used for the rules\n')
    print('### By KindProbe format\n')
    print('| category | format | files | MiB | LZMA-6 ratio (bytes-weighted) | sample ratio (weighted) | '
          'not worth compressing (files) |')
    print('| --- | --- | ---: | ---: | ---: | ---: | ---: |')
    groups = collections.defaultdict(list)
    for r in big:
        groups[(r['category'], r['format_id'])].append(r)
    for (cat, fmt), rs in sorted(groups.items(), key=lambda kv: -sum(r['size'] for r in kv[1])):
        size = sum(r['size'] for r in rs)
        full = sum(r['full_ratio'] * r['size'] for r in rs) / size
        sample = sum((r['sample_ratio'] or 0) * r['size'] for r in rs) / size
        worthless = sum(r['full_ratio'] >= TRUTH for r in rs)
        print(f'| {cat} | {fmt} | {len(rs)} | {size / 2**20:,.1f} | {full:.3f} | {sample:.3f} | {worthless} |')
    print('\n### Rules (files >= 4 KiB)\n')
    truth_bytes = sum(r['size'] for r in big if r['full_ratio'] >= TRUTH)
    print(f'Not worth compressing by the ground truth: {truth_bytes / 2**20:,.1f} MiB of '
          f'{sum(r["size"] for r in big) / 2**20:,.1f} MiB.\n')
    print('| rule | stored MiB | correct (truth) MiB | wrongly stored MiB | bytes lost by storing MiB | '
          'LZMA-6 time saved s | incompressible still compressed MiB |')
    print('| --- | ---: | ---: | ---: | ---: | ---: | ---: |')
    for name, rule in rules():
        stored = [r for r in big if rule(r)]
        right = sum(r['size'] for r in stored if r['full_ratio'] >= TRUTH)
        wrong = [r for r in stored if r['full_ratio'] < TRUTH]
        lost = sum((1 - r['full_ratio']) * r['size'] for r in wrong)
        saved = sum(scaled_seconds(r) for r in stored)
        missed = sum(r['size'] for r in big if r['full_ratio'] >= TRUTH and not rule(r))
        print(f"| {name} | {sum(r['size'] for r in stored) / 2**20:,.1f} | {right / 2**20:,.1f} | "
              f"{sum(r['size'] for r in wrong) / 2**20:,.1f} | {lost / 2**20:,.2f} | {saved:,.1f} | "
              f'{missed / 2**20:,.1f} |')
    print('\nLZMA-6 time is single-threaded Python lzma on the measuring machine, scaled to the whole file '
          'when only its first FULL_MAX_MIB was compressed; SeedArc\'s LZMA2-9e is slower still.')


if __name__ == '__main__':
    main(sys.argv[1:])
