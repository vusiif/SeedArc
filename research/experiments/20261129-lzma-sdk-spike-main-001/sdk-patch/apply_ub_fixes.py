#!/usr/bin/env python3
"""SeedArc local change 2 to LZMA SDK 26.06 (DEV-054 wrap-up, UBSan findings).

UBSan (clang -fsanitize=undefined) on the encoder paths reported, besides the stopWriting race of
change 1:
  * misaligned loads / stores through the MY_CPU_LE_UNALIGN accessors of C/CpuArch.h (GetUi16 /
    GetUi32 / SetUi32 on byte buffers: LzFindMt.c hash heads, LzmaEnc.c property bytes);
  * left shifts of negative ptrdiff_t values in C/LzFindOpt.c (`(diff + ...) << 1`).
Both are undefined behaviour in C even where x86 executes them as intended.

This change:
  * C/CpuArch.h: in the MY_CPU_LE_UNALIGN branch, GetUi16/32/64 and SetUi16/32/64 copy through
    memcpy (compilers still emit one unaligned load or store on x86 and arm64); values unchanged;
  * C/LzFindOpt.c: the two signed shifts become multiplications by 2 (same value for every
    in-range operand).
Type-punned accesses elsewhere in the SDK are covered by building it with -fno-strict-aliasing
(SeedArc's CMake does that for GCC / Clang; MSVC does not use type-based alias analysis).

Usage: apply_ub_fixes.py SDK_DIR   (in place; refuses a tree that is already patched or does not
match 26.06). Apply after apply_stopwriting_atomic.py; the two changes touch different files.
"""
import sys
from pathlib import Path

MARK = 'SeedArc local change: alignment-safe accessors'

CPUARCH_OLD = '''#ifdef MY_CPU_LE_UNALIGN

#define GetUi16(p) (*(const UInt16 *)(const void *)(p))
#define GetUi32(p) (*(const UInt32 *)(const void *)(p))
#ifdef MY_CPU_LE_UNALIGN_64
#define GetUi64(p) (*(const UInt64 *)(const void *)(p))
#define SetUi64(p, v) { *(UInt64 *)(void *)(p) = (v); }
#endif

#define SetUi16(p, v) { *(UInt16 *)(void *)(p) = (v); }
#define SetUi32(p, v) { *(UInt32 *)(void *)(p) = (v); }
'''
CPUARCH_NEW = '''#ifdef MY_CPU_LE_UNALIGN

/* SeedArc local change: alignment-safe accessors (DEV-054). The original casts read and write
   misaligned UInt16 / UInt32 / UInt64 objects, which is undefined behaviour in C; memcpy keeps
   the same single unaligned access on the CPUs that define MY_CPU_LE_UNALIGN. */
#include <string.h>
static Z7_FORCE_INLINE UInt16 Z7_SeedArc_GetUi16(const void *p) { UInt16 v; memcpy(&v, p, 2); return v; }
static Z7_FORCE_INLINE UInt32 Z7_SeedArc_GetUi32(const void *p) { UInt32 v; memcpy(&v, p, 4); return v; }
static Z7_FORCE_INLINE UInt64 Z7_SeedArc_GetUi64(const void *p) { UInt64 v; memcpy(&v, p, 8); return v; }
static Z7_FORCE_INLINE void Z7_SeedArc_SetUi16(void *p, UInt16 v) { memcpy(p, &v, 2); }
static Z7_FORCE_INLINE void Z7_SeedArc_SetUi32(void *p, UInt32 v) { memcpy(p, &v, 4); }
static Z7_FORCE_INLINE void Z7_SeedArc_SetUi64(void *p, UInt64 v) { memcpy(p, &v, 8); }

#define GetUi16(p) Z7_SeedArc_GetUi16(p)
#define GetUi32(p) Z7_SeedArc_GetUi32(p)
#ifdef MY_CPU_LE_UNALIGN_64
#define GetUi64(p) Z7_SeedArc_GetUi64(p)
#define SetUi64(p, v) { Z7_SeedArc_SetUi64((p), (UInt64)(v)); }
#endif

#define SetUi16(p, v) { Z7_SeedArc_SetUi16((p), (UInt16)(v)); }
#define SetUi32(p, v) { Z7_SeedArc_SetUi32((p), (UInt32)(v)); }
'''
OPT_EDITS = [
    ('                      + (ptrdiff_t)(UInt32)((_cyclicBufferPos < delta) ? cbs : 0)) << 1);\n',
     '                      + (ptrdiff_t)(UInt32)((_cyclicBufferPos < delta) ? cbs : 0)) * 2);\n'),
    ('                      (ptrdiff_t)(UInt32)(_cyclicBufferPos < delta ? cbs : 0)) << 1);\n',
     '                      (ptrdiff_t)(UInt32)(_cyclicBufferPos < delta ? cbs : 0)) * 2);\n'),
]


def edit(path, pairs, mark=None):
    raw = path.read_bytes().decode('ascii')
    newline = '\r\n' if '\r\n' in raw else '\n'
    text = raw.replace('\r\n', '\n')
    if mark and mark in text:
        raise SystemExit(f'{path}: already patched')
    for old, new in pairs:
        if text.count(old) != 1:
            raise SystemExit(f'{path}: expected one {old.strip()[:60]!r}, found {text.count(old)}; not 26.06?')
        text = text.replace(old, new)
    path.write_bytes(text.replace('\n', newline).encode('ascii'))
    print(f'{path}: patched')


def main() -> int:
    c = Path(sys.argv[1]) / 'C'
    if MARK in (c / 'CpuArch.h').read_text(encoding='ascii'):
        print(f'{c / "CpuArch.h"}: already patched', file=sys.stderr)
        return 1
    # Check both files before writing either, so a mismatch leaves the tree untouched.
    for path, pairs in ((c / 'CpuArch.h', [(CPUARCH_OLD, CPUARCH_NEW)]), (c / 'LzFindOpt.c', OPT_EDITS)):
        text = path.read_bytes().decode('ascii').replace('\r\n', '\n')
        for old, _ in pairs:
            if text.count(old) != 1:
                print(f'{path}: expected one {old.strip()[:60]!r}, found {text.count(old)}; not 26.06?',
                      file=sys.stderr)
                return 1
    edit(c / 'CpuArch.h', [(CPUARCH_OLD, CPUARCH_NEW)], MARK)
    edit(c / 'LzFindOpt.c', OPT_EDITS)
    return 0


if __name__ == '__main__':
    sys.exit(main())
