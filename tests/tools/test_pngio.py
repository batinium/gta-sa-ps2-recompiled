#!/usr/bin/env python3
"""Unit tests for tools/pngio.py (PNG chunks, row filters, writer) against zlib-made PNGs.

    python3 -m unittest discover -s tests/tools -v
"""
import os
import struct
import sys
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools"))
import pngio  # noqa: E402


def paeth_ref(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    return a if pa <= pb and pa <= pc else b if pb <= pc else c


def filter_row(ft, line, prev, bpp):
    out = bytearray(len(line))
    for i, x in enumerate(line):
        a = line[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        pred = (0, a, b, (a + b) // 2, paeth_ref(a, b, c))[ft]
        out[i] = (x - pred) & 255
    return out


class PngioTest(unittest.TestCase):
    def test_encode_and_chunks(self):
        raw = b"".join(b"\0" + bytes((x * 40 + y) & 255 for x in range(3 * 4)) for y in range(5))
        data = pngio.encode(4, 5, raw, colour=2)
        self.assertEqual(data[:8], pngio.SIGNATURE)
        kinds = [(k, b) for k, b in pngio.chunks(data)]
        self.assertEqual([k for k, _ in kinds], [b"IHDR", b"IDAT", b"IEND"])
        self.assertEqual(struct.unpack(">IIBBBBB", kinds[0][1]), (4, 5, 8, 2, 0, 0, 0))
        self.assertEqual(zlib.decompress(kinds[1][1]), raw)
        self.assertEqual(pngio.encode(4, 5, raw, colour=2, level=-1)[-12:], pngio.png_chunk(b"IEND", b""))

    def test_every_filter_undone(self):
        bpp, prev = 4, bytearray(range(0, 64, 2))
        line = bytearray((i * 37 + 11) & 255 for i in range(32))
        for ft in range(5):
            got = pngio.unfilter_row(ft, filter_row(ft, line, prev, bpp), prev, bpp)
            self.assertEqual(got, line, "filter %d" % ft)


if __name__ == "__main__":
    unittest.main()
