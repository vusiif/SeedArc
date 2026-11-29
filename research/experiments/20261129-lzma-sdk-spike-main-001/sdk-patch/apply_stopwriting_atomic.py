#!/usr/bin/env python3
"""SeedArc local change to LZMA SDK 26.06 C/LzFindMt.c (DEV-054, TSan finding).

MtSync_StopWriting writes CMtSync.stopWriting while the hash / BT worker thread may read it after
Wait(freeSemaphore). When the semaphore count was already above zero, that wait does not order
the two accesses, so they race on a plain int: undefined behaviour in C11, even though the value
only decides whether one extra block is computed and then discarded. This makes every access to
the flag atomic. Relaxed order suffices: the semaphores and the wasStopped event already order
everything else, and the flag only has to be read without a race.

Usage: apply_stopwriting_atomic.py SDK_DIR   (edits SDK_DIR/C/LzFindMt.c in place; idempotent
check: refuses a file that is already patched or does not match 26.06).
"""
import sys
from pathlib import Path

MARK = 'SeedArc local change: atomic stopWriting'
MACROS = '''
/* SeedArc local change: atomic stopWriting (DEV-054). The flag is written by MtSync_StopWriting
   and read by the worker thread; relaxed atomics remove the data race, the semaphores and the
   wasStopped event still provide all ordering. */
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define MTSYNC_STOP_LOAD(p) ((BoolInt)_InterlockedOr((volatile long *)(void *)&(p)->stopWriting, 0))
#define MTSYNC_STOP_STORE(p, v) ((void)_InterlockedExchange((volatile long *)(void *)&(p)->stopWriting, (long)(v)))
#else
#define MTSYNC_STOP_LOAD(p) ((BoolInt)__atomic_load_n(&(p)->stopWriting, __ATOMIC_RELAXED))
#define MTSYNC_STOP_STORE(p, v) __atomic_store_n(&(p)->stopWriting, (BoolInt)(v), __ATOMIC_RELAXED)
#endif
'''
# (old, new, expected count) in LzFindMt.c of 26.06.
EDITS = [
    ('    p->stopWriting = False;\n', '    MTSYNC_STOP_STORE(p, False);\n', 1),
    ('  p->stopWriting = True;\n', '  MTSYNC_STOP_STORE(p, True);\n', 1),
    ('        if (p->stopWriting)\n', '        if (MTSYNC_STOP_LOAD(p))\n', 1),
    ('      if (p->stopWriting)\n', '      if (MTSYNC_STOP_LOAD(p))\n', 1),
]
ANCHOR = '#include "LzHash.h"\n'


def main() -> int:
    path = Path(sys.argv[1]) / 'C' / 'LzFindMt.c'
    text = path.read_bytes().decode('ascii')
    if MARK in text:
        print(f'{path}: already patched', file=sys.stderr)
        return 1
    newline = '\r\n' if '\r\n' in text else '\n'
    text = text.replace('\r\n', '\n')
    if text.count(ANCHOR) != 1:
        print(f'{path}: include anchor not found once; not LZMA SDK 26.06?', file=sys.stderr)
        return 1
    for old, new, count in EDITS:
        if text.count(old) != count:
            print(f'{path}: expected {count} x {old.strip()!r}, found {text.count(old)}', file=sys.stderr)
            return 1
        text = text.replace(old, new)
    text = text.replace(ANCHOR, ANCHOR + MACROS, 1)
    # Comments still mention "(p->stopWriting)"; code accesses are assignments or if-tests.
    if 'p->stopWriting =' in text or 'if (p->stopWriting)' in text:
        print(f'{path}: an unpatched stopWriting access remains', file=sys.stderr)
        return 1
    path.write_bytes(text.replace('\n', newline).encode('ascii'))
    print(f'{path}: patched')
    return 0


if __name__ == '__main__':
    sys.exit(main())
