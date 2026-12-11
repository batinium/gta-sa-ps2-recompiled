"""A reader of PS2 Max Drive (.max, "Ps2PowerSave") save files, written apart from launcher/model/saves_formats.cpp so that
tools/saves_native_check.py can compare the launcher's C++ decoder with it (Okumura's LZARI: 4096 byte window, matches of
3..60 bytes, adaptive arithmetic coding).

    python3 -I tools/ps2max_parse.py FILE.max      lists the folder and its files

Layout: 0x5C byte header (magic, crc, folder name 32, icon.sys name 32, compressed size + 4, file count, unpacked size), the
stream, which unpacks to per file: u32 length, name (32), data; the next file starts at the next offset that is 8 modulo 16.
Nothing here writes .max files.
"""
import struct
import sys
N, F, TH = 4096, 60, 2
N_CHAR = 256 - TH + F
M = 15
Q1 = 1 << M; Q2 = 2 * Q1; Q3 = 3 * Q1; Q4 = 4 * Q1
MAX_CUM = Q1 - 1

def lzari_decode(data, size, fill=0x20):
    pos = [0]
    def bit():
        p = pos[0]; pos[0] += 1
        i = p >> 3
        if i >= len(data): return 0
        return (data[i] >> (7 - (p & 7))) & 1
    sym_freq = [0] * (N_CHAR + 1); sym_cum = [0] * (N_CHAR + 1)
    char_to_sym = [0] * N_CHAR; sym_to_char = [0] * (N_CHAR + 1)
    position_cum = [0] * (N + 1)
    for sym in range(N_CHAR, 0, -1):
        ch = sym - 1
        char_to_sym[ch] = sym; sym_to_char[sym] = ch
        sym_freq[sym] = 1; sym_cum[sym - 1] = sym_cum[sym] + 1
    sym_freq[0] = 0
    for i in range(N, 0, -1):
        position_cum[i - 1] = position_cum[i] + 10000 // (i + 200)
    st = {"buf": 0, "low": 0, "high": Q4}
    for _ in range(M + 2): st["buf"] = 2 * st["buf"] + bit()
    def update(sym):
        if sym_cum[0] >= MAX_CUM:
            c = 0
            for i in range(N_CHAR, 0, -1):
                sym_cum[i] = c
                sym_freq[i] = (sym_freq[i] + 1) >> 1
                c += sym_freq[i]
            sym_cum[0] = c
        i = sym
        while sym_freq[i] == sym_freq[i - 1]: i -= 1
        if i < sym:
            ci, cs = sym_to_char[i], sym_to_char[sym]
            sym_to_char[i] = cs; sym_to_char[sym] = ci
            char_to_sym[ci] = sym; char_to_sym[cs] = i
        sym_freq[i] += 1
        i -= 1
        while i >= 0:
            sym_cum[i] += 1; i -= 1
    def norm():
        low, high, buf = st["low"], st["high"], st["buf"]
        while True:
            if low >= Q2: buf -= Q2; low -= Q2; high -= Q2
            elif low >= Q1 and high <= Q3: buf -= Q1; low -= Q1; high -= Q1
            elif high > Q2: break
            low += low; high += high; buf = 2 * buf + bit()
        st["low"], st["high"], st["buf"] = low, high, buf
    def search(cum, x, n):
        i, j = 1, n
        while i < j:
            k = (i + j) // 2
            if cum[k] > x: i = k + 1
            else: j = k
        return i
    def dec(cum, n):
        rng = st["high"] - st["low"]
        s = search(cum, ((st["buf"] - st["low"] + 1) * cum[0] - 1) // rng, n)
        st["high"] = st["low"] + rng * cum[s - 1] // cum[0]
        st["low"] += rng * cum[s] // cum[0]
        norm()
        return s
    text = bytearray([fill]) * N
    r = N - F
    out = bytearray()
    while len(out) < size:
        sym = dec(sym_cum, N_CHAR)
        c = sym_to_char[sym]
        update(sym)
        if c < 256:
            out.append(c); text[r] = c; r = (r + 1) & (N - 1)
        else:
            p = dec(position_cum, N) - 1
            i = (r - p - 1) & (N - 1)
            j = c - 255 + TH
            for k in range(j):
                c2 = text[(i + k) & (N - 1)]
                out.append(c2); text[r] = c2; r = (r + 1) & (N - 1)
    return bytes(out[:size])

def parse_max(data):
    """-> (folder, [(name, bytes)])"""
    magic, crc, folder, icon, clen, count, size = struct.unpack("<12sI32s32sIII", data[:0x5C])
    if magic != b"Ps2PowerSave":
        raise ValueError("not a .max file")
    d = lzari_decode(data[0x5C:], size)
    pos, files = 0, []
    for _ in range(count):
        ln, = struct.unpack_from("<I", d, pos)
        name = d[pos + 4:pos + 36].split(b"\0")[0].decode("latin-1")
        files.append((name, d[pos + 36:pos + 36 + ln]))
        end = pos + 36 + ln
        pos = end + (8 - end % 16) % 16
    return folder.split(b"\0")[0].decode("latin-1"), files


if __name__ == "__main__":
    folder, files = parse_max(open(sys.argv[1], "rb").read())
    print(folder + "/")
    for n, b in files:
        print("  %-34s %d" % (n, len(b)))
