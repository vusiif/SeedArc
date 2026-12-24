# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the seeds of the recipe fuzz target (fuzz/recipe_fuzz.cpp) to fuzz/corpus/recipe/:
the five tier recipes' canonical texts (core/solid/tiers.cpp) with and without the x86 filter and
KindProbe store routing, their canonical Seeds as "0x" text and as 4 bytes little endian, the
edges of the numbering (0, recipe_count_r4 - 1, recipe_count_r4, recipe_count_r5 - 1,
recipe_count_r5, recipe_count_r6 - 1, recipe_count_r6, recipe_count - 1, recipe_count,
0xffffffff), the medium tier with small blocks, and a few near misses of the
canonical spelling. The numbering is seed mapping revision 7 as recipe.hpp describes it; the
replay test checks every value against the C++ mapping, so a slip here only weakens a seed. Run
once; the seeds are kept in Git."""
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent / 'corpus' / 'recipe'

FRAMES = ['whole', '16MiB', '32MiB', '64MiB', '128MiB', '256MiB']
DICTS = [None, '128MiB', '256MiB', '512MiB', '1024MiB']
PLAN_COUNT = 1 + 7 * 4


def codec_settings():
    """(codec, level, extreme, dict code, sdk) in revision 4's order."""
    out = [('zstd', level, False, 0, False) for level in range(1, 20)]
    for sdk in (False, True):
        for level in range(10):
            for extreme in (False, True):
                if sdk and not (extreme or level >= 1):
                    continue
                out += [('lzma2', level, extreme, d, sdk) for d in range(len(DICTS))]
    assert len(out) == 19 + 100 + 95
    return out


SETTINGS = codec_settings()
RECIPE_COUNT_R4 = len(SETTINGS) * len(FRAMES) * 2 * PLAN_COUNT
RECIPE_COUNT_R5 = 2 * RECIPE_COUNT_R4
RECIPE_COUNT_R6 = 2 * RECIPE_COUNT_R5
RECIPE_COUNT = 4 * RECIPE_COUNT_R6
assert RECIPE_COUNT_R4 == 74_472
assert RECIPE_COUNT_R5 == 148_944
assert RECIPE_COUNT_R6 == 297_888
assert RECIPE_COUNT == 1_191_552


def number(codec, level, extreme, dict_code, sdk, frame, dedup, x86, store=False):
    """The canonical Seed of a recipe with one group (plan 0)."""
    c = SETTINGS.index((codec, level, extreme, dict_code, sdk))
    return (((c * len(FRAMES) + FRAMES.index(frame)) * 2 + dedup) * PLAN_COUNT +
            (RECIPE_COUNT_R4 if x86 else 0) + (RECIPE_COUNT_R5 if store else 0))


TIERS = {
    'smallest': (('lzma2', 9, True, 2, True), 'whole'),
    'smaller': (('lzma2', 9, True, 1, True), '256MiB'),
    'medium': (('lzma2', 9, True, 0, True), '32MiB'),
    'faster': (('zstd', 15, False, 0, False), '32MiB'),
    'fastest': (('zstd', 3, False, 0, False), '32MiB'),
}


def text(setting, frame, x86, store=False):
    codec, level, extreme, dict_code, sdk = setting
    return (f'solid/{codec}-{level}' + ('e' if extreme else '') +
            (f'-dict{DICTS[dict_code]}' if dict_code else '') + ('-sdk' if sdk else '') +
            f'/g1-r0/frame-{frame}/dedup' + ('/x86' if x86 else '') +
            ('/store' if store else ''))


def write(name, data):
    (HERE / name).write_bytes(data)


def main():
    HERE.mkdir(parents=True, exist_ok=True)
    for tier, (setting, frame) in TIERS.items():
        for x86 in (False, True):
            for store in (False, True):
                label = tier + ('-x86' if x86 else '') + ('-store' if store else '')
                write(f'text-{label}', text(setting, frame, x86, store).encode())
                value = number(*setting, frame, 1, x86, store)
                write(f'seed-{label}', f'0x{value:x}'.encode())
                write(f'value-{label}', struct.pack('<I', value))
    for value in (0, RECIPE_COUNT_R4 - 1, RECIPE_COUNT_R4, RECIPE_COUNT_R5 - 1, RECIPE_COUNT_R5,
                  RECIPE_COUNT_R6 - 1, RECIPE_COUNT_R6, RECIPE_COUNT - 1, RECIPE_COUNT, 0xffffffff):
        write(f'value-{value:08x}', struct.pack('<I', value))
        write(f'seed-{value:08x}', f'0x{value:x}'.encode())
    setting, frame = TIERS['medium']
    for block, name in enumerate(('4MiB', '1MiB', 'file'), 1):
        recipe = text(setting, frame, True, True).replace('/dedup', f'/block-{name}/dedup')
        value = number(*setting, frame, 1, True, True) + block * RECIPE_COUNT_R6
        write(f'text-medium-block-{name}', recipe.encode())
        write(f'seed-medium-block-{name}', f'0x{value:x}'.encode())
    near = {
        'near-block-order': 'solid/zstd-1/g1-r0/frame-whole/dedup/block-4MiB',
        'near-leading-zero': 'solid/zstd-03/g1-r0/frame-32MiB/dedup',
        'near-zstd-extreme': 'solid/zstd-3e/g1-r0/frame-32MiB',
        'near-k1-rule1': 'solid/zstd-3/g1-r1/frame-whole',
        'near-groups': 'solid/lzma2-6-dict512MiB/g8-r3/frame-128MiB/dedup/x86',
        'near-bad-dict': 'solid/lzma2-6-dict64MiB/g1-r0/frame-whole',
        'near-sdk-0': 'solid/lzma2-0-sdk/g1-r0/frame-whole',
        'near-frame-1GiB': 'solid/zstd-1/g1-r0/frame-1024MiB',
        'near-order': 'solid/zstd-1/g1-r0/frame-whole/x86/dedup',
        'near-store-order': 'solid/zstd-1/g1-r0/frame-whole/store/x86',
        'near-store-twice': 'solid/zstd-1/g1-r0/frame-whole/store/store',
        'near-seed-upper': '0xABC',
        'near-seed-long': '0x123456789',
        'near-seed-empty': '0x',
    }
    for name, value in near.items():
        write(name, value.encode())
    return 0


if __name__ == '__main__':
    sys.exit(main())
