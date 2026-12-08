#!/usr/bin/env python3
"""A tiny RAR5 writer for tests: stored (not compressed) files, no filters, no game data. Real unpackers (unar, 7-Zip, bsdtar)
open its output; it is what tools/mod_install_check.py and tools/mods_parity_check.py use as a RAR fixture.

    python3 tools/rar_fixture.py OUT.rar            a small car mod (Tiny Car/car.dff + readme + handling)
"""
import struct
import sys
import zlib


def vint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def block(kind, body, data=b""):
    """One RAR5 block: CRC32, header size, type, flags (0x2: a data area follows), [data size], type specific fields, data."""
    head = vint(kind) + vint(2 if data else 0) + (vint(len(data)) if data else b"") + body
    size = vint(len(head))
    return struct.pack("<I", zlib.crc32(size + head) & 0xFFFFFFFF) + size + head + data


def make_rar(files):
    """files: {name: bytes} in the given order -> the bytes of a RAR5 archive."""
    out = bytearray(b"Rar!\x1a\x07\x01\x00")
    out += block(1, vint(0))  # main header
    for name, data in files.items():
        nb = name.encode("utf-8")
        # file flags (CRC present), size, attributes, CRC, method 0 (stored), host OS unix, name
        body = (vint(0x4) + vint(len(data)) + vint(0x20) + struct.pack("<I", zlib.crc32(data) & 0xFFFFFFFF) +
                vint(0) + vint(1) + vint(len(nb)) + nb)
        out += block(2, body, data)
    out += block(5, vint(0))  # end of archive
    return bytes(out)


def tiny_car():
    return make_rar({"Tiny Car/car.dff": b"RWDFF" * 20, "Tiny Car/readme.txt": b"hello\n", "Tiny Car/handling.cfg": b"; x\n"})


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    open(sys.argv[1], "wb").write(tiny_car())
