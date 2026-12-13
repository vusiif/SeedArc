# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds two Windows copies of lzma2_bench (../20261212-lzma2-mt-india-main-001/lzma2_bench.cpp,
unchanged) with MSVC: `c` with the SDK's C decoder, and `asm` with Z7_LZMA_DEC_OPT and the SDK's
x64 assembler decoder (Asm/x86/LzmaDecOpt.asm, ml64), the decoder 7-Zip itself uses on x64.

    python -I -B build_bench_msvc.py SDK_ENC SDK_DEC SDK_ASM LZMA_PREFIX OUT_DIR

SDK_ENC: third_party/lzma-sdk/C (vendored, patched). SDK_DEC: LzmaDec / Lzma2Dec / Lzma2DecMt
.c/.h from lzma2606.7z. SDK_ASM: LzmaDecOpt.asm and 7zAsm.asm from the same archive. LZMA_PREFIX:
the vcpkg x64-windows-static-md tree (include/lzma.h, lib/lzma.lib). Flags: CMake's Release level
(/O2 /Ob2 /DNDEBUG /MD), as seedarc_lzma_sdk_c in the MSVC build. Fails on any warning.
"""
import subprocess
import sys
from pathlib import Path

enc, dec, asm, lz, out = (Path(a).resolve() for a in sys.argv[1:6])
here = Path(__file__).resolve().parent
bench = here.parent / '20261212-lzma2-mt-india-main-001' / 'lzma2_bench.cpp'
vswhere = Path(r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe')
vs = subprocess.run([str(vswhere), '-latest', '-prerelease', '-products', '*', '-property', 'installationPath'],
                    capture_output=True, text=True, check=True).stdout.strip()
vcvars = Path(vs) / 'VC/Auxiliary/Build/vcvars64.bat'

ENC = ['7zStream', 'Alloc', 'CpuArch', 'LzFind', 'LzFindMt', 'LzFindOpt', 'Lzma2Enc', 'LzmaEnc', 'MtCoder',
       'MtDec', 'Threads']
DEC = ['LzmaDec', 'Lzma2Dec', 'Lzma2DecMt']
cflags = f'/nologo /c /O2 /Ob2 /DNDEBUG /MD /W3 /WX /I"{dec}" /I"{enc}"'
lines = ['@echo off', f'call "{vcvars}" >nul || exit /b 1']
common = out / 'obj-common'
lines.append(f'if not exist "{common}" mkdir "{common}"')
for f in ENC:
    lines.append(f'cl {cflags} /Fo"{common / (f + ".obj")}" "{enc / (f + ".c")}" || exit /b 1')
for variant, extra in (('c', ''), ('asm', '/DZ7_LZMA_DEC_OPT')):
    obj = out / f'obj-{variant}'
    lines.append(f'if not exist "{obj}" mkdir "{obj}"')
    for f in DEC:
        lines.append(f'cl {cflags} {extra} /Fo"{obj / (f + ".obj")}" "{dec / (f + ".c")}" || exit /b 1')
    if variant == 'asm':
        lines.append(f'ml64 /nologo /c /WX /Dx64 /I"{asm}" /Fo"{obj / "LzmaDecOpt.obj"}" "{asm / "LzmaDecOpt.asm"}"'
                     ' || exit /b 1')
    exe = out / f'lzma2_bench_{variant}.exe'
    lines.append(f'cl /nologo /O2 /Ob2 /DNDEBUG /MD /EHsc /std:c++latest /W4 /WX /DLZMA_API_STATIC '
                 f'/I"{dec}" /I"{enc}" /I"{lz / "include"}" /Fo"{obj}\\\\" /Fe"{exe}" "{bench}" '
                 f'"{common}\\*.obj" "{obj}\\*.obj" "{lz / "lib/lzma.lib"}" || exit /b 1')
out.mkdir(parents=True, exist_ok=True)
script = out / 'build.cmd'
script.write_text('\r\n'.join(lines) + '\r\n', encoding='utf-8')
proc = subprocess.run(['cmd', '/d', '/c', str(script)], capture_output=True, text=True, errors='replace')
log = proc.stdout + proc.stderr
(out / 'build.log').write_text(log, encoding='utf-8')
if proc.returncode or 'warning' in log.lower():
    print(log[-4000:])
    sys.exit(1)
print('built', *(out / f'lzma2_bench_{v}.exe' for v in ('c', 'asm')))
