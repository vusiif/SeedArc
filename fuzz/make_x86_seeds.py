# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the seeds of the x86 filter fuzz target (fuzz/x86_fuzz.cpp) to fuzz/corpus/x86/:
<mode byte><tail>. Mode 0 pads the tail with zeros to a head plus one byte; modes 1-3 put a
synthetic PE / ELF / Mach-O head in front of the tail (bit 2 i386, bit 3 ELF type 3).
Every byte is synthetic: E8 / E9 opcodes at the edges of the filtered body, bodies of 0-16 bytes
(the filter leaves at most 4 trailing bytes alone), and tiny fake PE / ELF / Mach-O heads for
mode 0. Nothing is copied from a real binary. Run once; the seeds are kept in Git."""
import hashlib
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent / 'corpus' / 'x86'


def seed(name, mode, tail):
    (HERE / name).write_bytes(bytes([mode]) + tail)


def calls(n):
    """n bytes where every fifth starts an E8 call or E9 jump with a small relative target."""
    out = bytearray()
    i = 0
    while len(out) < n:
        out += bytes([0xe8 if i % 2 == 0 else 0xe9]) + struct.pack('<i', (i * 977) % 4096 - 2048)
        i += 1
    return bytes(out[:n])


def noise(n):
    out = bytearray()
    i = 0
    while len(out) < n:
        out += hashlib.sha256(b'x86' + str(i).encode()).digest()
        i += 1
    return bytes(out[:n])


def fake_pe(machine):
    head = bytearray(0x100)
    head[0:2] = b'MZ'
    struct.pack_into('<I', head, 0x3c, 0x80)
    head[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<H', head, 0x84, machine)
    return bytes(head)


def fake_elf(e_type, machine):
    head = bytearray(0x40)
    head[0:4] = b'\x7fELF'
    struct.pack_into('<HH', head, 16, e_type, machine)
    return bytes(head)


def main():
    HERE.mkdir(parents=True, exist_ok=True)
    # Bodies of 0-16 bytes behind each synthetic head: an opcode at the first and last byte.
    for n in range(17):
        body = bytearray(n)
        if n:
            body[0] = 0xe8
            body[-1] = 0xe9
        seed(f'pe64-body{n:02d}', 1, bytes(body))
    for n in (1, 4, 5, 8, 9, 16):
        seed(f'elf386-calls{n:02d}', 2 | 4, calls(n))
        seed(f'macho-calls{n:02d}', 3, calls(n))
    seed('pe386-calls', 1 | 4, calls(600))
    seed('elf64-so-calls', 2 | 8, calls(300) + noise(200))
    seed('elf64-noise', 2, noise(512))
    # Mode 0: the classifier on fake heads, accepted and refused.
    seed('raw-pe64', 0, fake_pe(0x8664))
    seed('raw-pe386', 0, fake_pe(0x014c))
    seed('raw-pe-arm64', 0, fake_pe(0xaa64))
    seed('raw-pe-offset-out', 0, fake_pe(0x8664)[:0x3c] + struct.pack('<I', 0xfffffffe))
    seed('raw-elf64-exec', 0, fake_elf(2, 62))
    seed('raw-elf386-so', 0, fake_elf(3, 3))
    seed('raw-elf-relocatable', 0, fake_elf(1, 62))
    seed('raw-macho', 0, b'\xcf\xfa\xed\xfe' + struct.pack('<I', 0x01000007))
    seed('raw-empty', 0, b'')
    # A head plus body given whole in mode 0, opcodes straddling the head boundary.
    seed('raw-pe64-body', 0, fake_pe(0x8664) + bytes(4096 - 0x100 - 2) + calls(40))
    return 0


if __name__ == '__main__':
    sys.exit(main())
