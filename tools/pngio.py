"""PNG without Pillow, for the tools and checks (standard library only): read the chunks, undo the row filters, write
an 8-bit RGB / RGBA PNG. The C++ side has src/util/png.h; this is the Python home (tools/codeindex.py HOMES).

    for kind, body in pngio.chunks(data): ...            the chunks after the signature (IHDR, IDAT, ...)
    pngio.png_size(path)                                 (width, height) of a PNG file
    pngio.unfilter_row(ft, line, prev, bpp)              filter type ft (0-4) undone in place in `line`
    pngio.encode(w, h, raw, colour=6, level=9)           a whole PNG; raw = rows that each start with their filter byte
    pngio.png_chunk(kind, body)                          one chunk (length, kind, body, CRC) for a writer of its own
"""
import struct
import zlib

SIGNATURE = b"\x89PNG\r\n\x1a\n"


def chunks(data):
    """(kind, body) of each chunk after the 8-byte signature, in order (no CRC check)."""
    pos = 8
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        yield kind, data[pos + 8:pos + 8 + length]
        pos += 12 + length


def png_size(path):
    """(width, height) from a PNG file's IHDR (the first 24 bytes)."""
    with open(path, "rb") as f:
        head = f.read(24)
    return struct.unpack(">II", head[16:24])


def unfilter_row(ft, line, prev, bpp):
    """Undoes PNG filter `ft` (1 sub, 2 up, 3 average, 4 Paeth; 0 none) in place: `line` the row's bytearray without its
    filter byte, `prev` the previous row already unfiltered (zeros for the first)."""
    if ft == 0:
        return line
    for i in range(len(line)):
        a = line[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        if ft == 1:
            line[i] = (line[i] + a) & 255
        elif ft == 2:
            line[i] = (line[i] + b) & 255
        elif ft == 3:
            line[i] = (line[i] + (a + b) // 2) & 255
        elif ft == 4:
            pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
            line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
    return line


def png_chunk(kind, body):
    """One chunk: big-endian length, kind, body, CRC-32 of kind + body."""
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)


def encode(width, height, raw, colour=6, level=9):
    """An 8-bit, not interlaced PNG: colour 2 = RGB, 6 = RGBA; raw = every row with its filter byte in front;
    level = zlib's (-1 its default)."""
    return (SIGNATURE + png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, colour, 0, 0, 0))
            + png_chunk(b"IDAT", zlib.compress(bytes(raw), level)) + png_chunk(b"IEND", b""))
