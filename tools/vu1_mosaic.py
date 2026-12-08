#!/usr/bin/env python3
"""Describe a resident VU1 image (SA_VU1_DUMP_DIR dump, 16 KB) as pieces of the ELF: prints an '@untimed_segs NAME vu:src:pairs ...'
line for game/sa/vu1_uploads.txt. SA builds some programs from pieces of several stock programs (their image matches no single
upload set); runs of >= 8 pairs are found by search, anything else is written as a literal 'vu=hex'.

    python3 tools/vu1_mosaic.py ELF DUMP.bin NAME"""
import struct, sys

elf, dump_path, name = sys.argv[1:4]
d = open(elf, 'rb').read()
dump = open(dump_path, 'rb').read()
ph = struct.unpack_from('<I', d, 0x1C)[0]
n = struct.unpack_from('<H', d, 0x2C)[0]
segs = [struct.unpack_from('<6I', d, ph + k * 32) for k in range(n)]


def va(off):
    for _, o, v, _, fs, _ in segs:
        if o <= off < o + fs:
            return v + off - o


parts, lits, vu = [], [], 0
while vu < 0x4000:
    w = dump[vu:vu + 64]
    i = d.find(w) if len(w) == 64 and w != bytes(64) else -1
    if i < 0:
        if dump[vu:vu + 8] != bytes(8):
            lits.append((vu, dump[vu:vu + 8]))
        vu += 8
        continue
    j = 0
    while vu + j * 8 + 8 <= 0x4000 and d[i + j * 8:i + j * 8 + 8] == dump[vu + j * 8:vu + j * 8 + 8]:
        j += 1
    parts.append((vu, va(i), j))
    vu += j * 8
items = [(v, f'{v:x}:{s:x}:{p}') for v, s, p in parts] + [(v, f'{v:x}={b.hex()}') for v, b in lits]
print(f'@untimed_segs {name} ' + ' '.join(t for _, t in sorted(items)))
