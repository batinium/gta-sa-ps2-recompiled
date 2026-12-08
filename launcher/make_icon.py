#!/usr/bin/env python3
"""Draws the icon of GTA San Andreas Recompiled's launcher: a sunset over the hills of a West Coast city - a big low
sun in a plum-to-gold sky, a downtown cluster of towers against it, two palms in silhouette on the near ridge. The
colours are the launcher's own (ui/theme.h: sunset orange, gold, plum, a Grove green rim on the ridge). Our own drawing
from plain shapes: no game, Rockstar or console art, no logo or typeface. Standard library only.

    python launcher/make_icon.py                  writes launcher/launcher.ico (16 - 256 px, the Windows resource) and
                                                  launcher/launcher.png (256 px, the Linux .desktop entry's icon)
    python launcher/make_icon.py --png DIR        also writes each size as DIR/launcher_<size>.png
    python launcher/make_icon.py --header OUT.h   only the X11 window icon (_NET_WM_ICON: 32, 64, 128 px as ARGB) as a
                                                  C header - launcher/CMakeLists.txt runs it on Linux
    python launcher/make_icon.py --icns OUT.icns  only the macOS app icon (PNG entries 16 - 1024 px) - launcher/CMakeLists.txt
                                                  runs it on macOS for GTASALauncher.app
    python launcher/make_icon.py --android RES    only the Android app icon: RES/mipmap-<density>/ic_launcher.png
                                                  (48 - 192 px) - tools/android.py runs it for the APK

The scene is laid out on a 108 x 108 grid; the icon shows its middle 72 x 72 square in a rounded square, from
rectangles, circles, polygons and quadratic Bezier strokes the rasteriser below fills with exact coverage. Small sizes
draw less (no lit windows below 40 px, no palm fronds' second layer below 32).
"""
import math
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))
import pngio  # noqa: E402  PNG chunks / filters / writer (tools/pngio.py)
SIZES = [16, 20, 24, 32, 40, 48, 64, 256]

# A finished picture to use instead of the drawn scene: a square PNG (8-bit RGB / RGBA, 1024 px is best), the path relative
# to launcher/, e.g. "art/icon.png". Empty: the scene below. Every size (.ico, .icns, Android, X11) is that picture reduced
# by area averaging and cut to the same rounded square. Small sizes get no extra simplification: pick art that reads at 16 px.
ICON_SOURCE = ""
# tools/make_icon.py makes build/icon/icon_1024.png from the player's own disc (never committed). When it exists it is the
# icon, otherwise the drawn scene stays: a clone without a disc builds with the neutral art.
_MADE = os.path.join(os.path.dirname(HERE), "build", "icon", "icon_1024.png")
if not ICON_SOURCE and os.path.isfile(_MADE):
    ICON_SOURCE = os.path.relpath(_MADE, HERE)


def rgb(v):
    return ((v >> 16 & 255) / 255, (v >> 8 & 255) / 255, (v & 255) / 255)


def hash01(n):
    """The same 'random' numbers every time, in [0, 1)."""
    n &= 0xFFFFFFFF
    n ^= n >> 16
    n = (n * 0x7FEB352D) & 0xFFFFFFFF
    n ^= n >> 15
    n = (n * 0x846CA68B) & 0xFFFFFFFF
    n ^= n >> 16
    return (n & 0xFFFFFF) / 16777216


# ---------------------------------------------------------------------------------------------------------- the scene
# Fills: ("solid", rgb), ("vgrad", y0, y1, [(offset, rgb)]), ("radial", cx, cy, r, [(offset, rgb, alpha)]).
# Primitives: ("rect", x0, y0, x1, y1), ("circle", cx, cy, r), ("poly", [points]), ("quad", p0, p1, p2, width) - a
# stroked quadratic Bezier - and ("taper", p0, p1, p2, w0, w1). A shape: dict(prims, fill, alpha, min_size).

SKY = [(0, 0x1B1033), (0.38, 0x4C1A4A), (0.7, 0xC2452E), (0.9, 0xF5902F), (1, 0xFFC45A)]
SUN = (63.0, 60.0, 15.5)
SUN_FILL = [(0, 0xFFF0B8), (0.5, 0xFFC04A), (1, 0xF7822A)]
HORIZON = 72.0
FAR_HILLS = 0x5E2546
TOWERS_TOP, TOWERS_BOTTOM = 0x3A173C, 0x24102C
RIM = 0xFFB060
WINDOW = 0xFFD27A
RIDGE = 0x130A1A
GROVE = 0x4CC27A
PALM = 0x0B0612

# the towers downtown: (left, right, top, crown) - crown 0 flat, 1 a setback, 2 a slim top and a mast
TOWERS = [(36.0, 40.0, 60, 0), (40.0, 44.5, 52, 2), (44.5, 48.0, 62, 1), (48.0, 52.0, 56, 1), (52.0, 55.0, 64, 0),
          (71.0, 74.5, 62, 1), (74.5, 78.5, 55, 2), (78.5, 82.0, 63, 0)]


def ridge(points, bottom=108.0):
    """A filled hill line through `points` (left to right), down to `bottom`, clockwise."""
    return ("poly", [(points[0][0], bottom)] + points + [(points[-1][0], bottom)])


def hill_points(x0, x1, base, amp, seed, n=28):
    pts = []
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        y = base - amp * (0.55 * math.sin(x * 0.075 + seed) + 0.3 * math.sin(x * 0.19 + seed * 2.1) +
                          0.15 * math.sin(x * 0.41 + seed * 0.7))
        pts.append((round(x, 2), round(y, 2)))
    return pts


def towers():
    bodies, rims, windows = [], [], []
    for b, (x0, x1, top, crown) in enumerate(TOWERS):
        w = x1 - x0
        bodies.append(("rect", x0, top, x1, HORIZON + 1))
        tops = [(x0, x1, top)]
        if crown == 1:
            bodies.append(("rect", x0 + w * 0.22, top - 2.4, x1 - w * 0.22, top + 0.1))
            tops.append((x0 + w * 0.22, x1 - w * 0.22, top - 2.4))
        elif crown == 2:
            bodies += [("rect", x0 + w * 0.25, top - 3.4, x1 - w * 0.25, top + 0.1),
                       ("rect", x0 + w * 0.5 - 0.35, top - 9.0, x0 + w * 0.5 + 0.35, top + 0.1)]
            tops.append((x0 + w * 0.25, x1 - w * 0.25, top - 3.4))
        rims += [("rect", a, y, c, y + 0.7) for a, c, y in tops]
        cols = max(1, int((w - 1.4) / 1.8))
        left = x0 + (w - (cols - 1) * 1.8 - 0.8) / 2
        y, row = top + 2.0, 0
        while y < HORIZON - 3.0:
            for c in range(cols):
                if hash01(b * 131 + row * 17 + c + 5) < 0.38:
                    wx = round(left + c * 1.8, 2)
                    windows.append(("rect", wx, round(y, 2), round(wx + 0.8, 2), round(y + 1.1, 2)))
            y += 2.5
            row += 1
    return bodies, rims, windows


def palm(base, top, lean, size):
    """A palm: a tapered curved trunk and a crown of drooping fronds (quadratic strokes)."""
    (bx, by), (tx, ty) = base, top
    trunk = [("taper", (bx, by), (bx + lean, (by + ty) / 2), (tx, ty), 2.4 * size, 1.1 * size)]
    fronds = []
    for ang, reach, droop in ((-170, 14, 6), (-140, 12, 6), (-108, 9, 3), (-72, 9, 3), (-40, 12, 6), (-10, 14, 6)):
        a = math.radians(ang)
        ex, ey = tx + math.cos(a) * reach * size, ty + math.sin(a) * reach * size + droop * size
        mx, my = tx + math.cos(a) * reach * 0.5 * size, ty + math.sin(a) * reach * 0.5 * size - 1.5 * size
        fronds.append(("taper", (tx, ty), (mx, my), (ex, ey), 2.6 * size, 0.4 * size))
    return trunk, fronds


def scene():
    """The shapes, back to front."""
    S = lambda prims, fill, alpha=1.0, min_size=0: dict(prims=prims, fill=fill, alpha=alpha, min_size=min_size)
    solid = lambda v: ("solid", rgb(v))
    sx, sy, sr = SUN
    glow = rgb(0xFFB347)
    R = sr + 16
    bodies, rims, windows = towers()
    far = hill_points(-2, 110, 68.5, 4.2, 1.3)
    near = hill_points(-2, 110, 80.0, 6.5, 4.1)
    trunk1, fronds1 = palm((31.0, 90.0), (34.5, 56.0), -3.5, 0.95)
    trunk2, fronds2 = palm((85.0, 88.0), (81.5, 64.0), 3.0, 0.72)
    return [
        S([("rect", 0, 0, 108, 108)], ("vgrad", 10, HORIZON + 6, [(o, rgb(c)) for o, c in SKY])),
        S([("circle", x, y, r) for x, y, r in ((30, 26, 0.5), (47, 22, 0.4), (86, 24, 0.45), (74, 31, 0.35))],
          ("solid", rgb(0xF8E6E0)), 0.6, min_size=64),
        S([("circle", sx, sy, R)], ("radial", sx, sy, R, [(0, glow, 0.5), (sr / R, glow, 0.45), (0.7, glow, 0.14),
                                                           (1, glow, 0.0)])),
        S([("circle", sx, sy, sr)], ("vgrad", sy - sr, sy + sr, [(o, rgb(c)) for o, c in SUN_FILL])),
        S([ridge(far)], solid(FAR_HILLS), 0.95),
        S(bodies, ("vgrad", 42, HORIZON, [(0, rgb(TOWERS_TOP)), (1, rgb(TOWERS_BOTTOM))])),
        S(rims, solid(RIM), 0.85),
        S(windows, solid(WINDOW), 0.85, min_size=40),
        S([ridge(near)], solid(RIDGE)),
        S([("quad",) + tuple(seg) + (0.9,) for seg in
           [((p[0], p[1] + 0.1), ((p[0] + q[0]) / 2, (p[1] + q[1]) / 2 + 0.1), (q[0], q[1] + 0.1))
            for p, q in zip(near, near[1:])]], solid(GROVE), 0.9),
        S(trunk1 + trunk2, solid(PALM)),
        S(fronds1 + fronds2, solid(PALM)),
    ]


# ------------------------------------------------------------------------------------------------------- rasteriser
def bezier(p0, p1, p2, n=32):
    return [((1 - t) ** 2 * p0[0] + 2 * (1 - t) * t * p1[0] + t * t * p2[0],
             (1 - t) ** 2 * p0[1] + 2 * (1 - t) * t * p1[1] + t * t * p2[1]) for t in (i / n for i in range(n + 1))]


def polygons(prim):
    kind = prim[0]
    if kind == "rect":
        _, x0, y0, x1, y1 = prim
        return [[(x0, y0), (x1, y0), (x1, y1), (x0, y1)]]
    if kind == "circle":
        _, cx, cy, r = prim
        n = max(32, int(r * 8))
        return [[(cx + r * math.cos(2 * math.pi * i / n), cy + r * math.sin(2 * math.pi * i / n)) for i in range(n)]]
    if kind == "poly":
        return [prim[1]]
    if kind in ("quad", "taper"):  # the stroke's outline: one side out, the other back (taper: its width goes w0 -> w1)
        if kind == "quad":
            _, p0, p1, p2, w = prim
            w0 = w1 = w
        else:
            _, p0, p1, p2, w0, w1 = prim
        pts = bezier(p0, p1, p2)
        L, R = [], []
        for i, p in enumerate(pts):
            a, b = pts[max(0, i - 1)], pts[min(len(pts) - 1, i + 1)]
            dx, dy = b[0] - a[0], b[1] - a[1]
            d = math.hypot(dx, dy) or 1
            w = w0 + (w1 - w0) * i / (len(pts) - 1)
            nx, ny = -dy / d * w / 2, dx / d * w / 2
            L.append((p[0] + nx, p[1] + ny))
            R.append((p[0] - nx, p[1] - ny))
        return [L + R[::-1]]
    raise ValueError(kind)


SUB = 5  # sample rows per pixel; across, coverage is exact


def coverage(polys, size, tf):
    """{row: {x: coverage}} of polygons (nonzero rule) mapped to pixels by tf."""
    edges = []
    for poly in polys:
        pp = [tf(p) for p in poly]
        for k in range(len(pp)):
            (x0, y0), (x1, y1) = pp[k], pp[(k + 1) % len(pp)]
            if y0 != y1:
                d = 1
                if y0 > y1:
                    x0, y0, x1, y1, d = x1, y1, x0, y0, -1
                edges.append((y0, y1, x0, (x1 - x0) / (y1 - y0), d))
    out = {}
    if not edges:
        return out
    for row in range(max(0, int(min(e[0] for e in edges))), min(size - 1, int(max(e[1] for e in edges))) + 1):
        cov = {}
        live = [e for e in edges if e[0] < row + 1 and e[1] > row]
        for s in range(SUB):
            y = row + (s + 0.5) / SUB
            xs = sorted((e[2] + (y - e[0]) * e[3], e[4]) for e in live if e[0] <= y < e[1])
            wind = 0
            for j in range(len(xs) - 1):
                wind += xs[j][1]
                a, b = max(0.0, xs[j][0]), min(float(size), xs[j + 1][0])
                if wind == 0 or b <= a:
                    continue
                ia, ib = int(a), min(int(b), size - 1)
                if ia == ib:
                    cov[ia] = cov.get(ia, 0) + (b - a) / SUB
                    continue
                cov[ia] = cov.get(ia, 0) + (ia + 1 - a) / SUB
                for i in range(ia + 1, ib):
                    cov[i] = cov.get(i, 0) + 1.0 / SUB
                if b > ib:
                    cov[ib] = cov.get(ib, 0) + (min(b, ib + 1) - ib) / SUB
        if cov:
            out[row] = cov
    return out


def paint(fill, x, y):
    """(rgb, alpha) of a fill at (x, y) in the icon's grid."""
    if fill[0] == "solid":
        return fill[1], 1.0
    if fill[0] == "vgrad":
        _, y0, y1, stops = fill
        t = min(1.0, max(0.0, (y - y0) / (y1 - y0)))
        stops = [(o, c, 1.0) for o, c in stops]
    else:
        _, cx, cy, r, stops = fill
        t = min(1.0, math.hypot(x - cx, y - cy) / r)
    for (t0, c0, a0), (t1, c1, a1) in zip(stops, stops[1:]):
        if t <= t1:
            u = (t - t0) / ((t1 - t0) or 1)
            return tuple(p + (q - p) * u for p, q in zip(c0, c1)), a0 + (a1 - a0) * u
    return stops[-1][1], stops[-1][2]


def rounded_square(size):
    r = 0.19 * size  # the desktop icon's corners
    pts = []
    for cx, cy, a0 in ((size - r, r, -math.pi / 2), (size - r, size - r, 0), (r, size - r, math.pi / 2), (r, r, math.pi)):
        pts += [(cx + r * math.cos(a0 + math.pi / 2 * i / 16), cy + r * math.sin(a0 + math.pi / 2 * i / 16))
                for i in range(17)]
    return [pts]


def read_png(path):
    """(width, height, [r, g, b, a] floats 0..1 per pixel) of an 8-bit, non-interlaced RGB / RGBA / grey PNG."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit("ICON_SOURCE is not a PNG: " + path)
    idat, w = b"", 0
    for kind, body in pngio.chunks(data):
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or interlace or ctype not in (0, 2, 4, 6):
                raise SystemExit("ICON_SOURCE: 8-bit RGB / RGBA / grey, not interlaced, please: " + path)
        elif kind == b"IDAT":
            idat += body
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    raw, stride, prev, out = zlib.decompress(idat), w * bpp, bytearray(w * bpp), []
    for y in range(h):
        ft, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        pngio.unfilter_row(ft, line, prev, bpp)
        for x in range(w):
            px = line[x * bpp:(x + 1) * bpp]
            if bpp <= 2:
                out.append((px[0] / 255, px[0] / 255, px[0] / 255, (px[1] if bpp == 2 else 255) / 255))
            else:
                out.append((px[0] / 255, px[1] / 255, px[2] / 255, (px[3] if bpp == 4 else 255) / 255))
        prev = line
    return w, h, out


_SOURCE = {}


def source_pixels(size):
    """ICON_SOURCE reduced to size x size by area averaging (premultiplied), as R, G, B, A lists."""
    if "img" not in _SOURCE:
        _SOURCE["img"] = read_png(os.path.join(HERE, ICON_SOURCE))
    w, h, px = _SOURCE["img"]
    n = size * size
    R, G, B, A = [0.0] * n, [0.0] * n, [0.0] * n, [0.0] * n
    for y in range(size):
        y0, y1 = int(y * h / size), max(int(y * h / size) + 1, int((y + 1) * h / size))
        for x in range(size):
            x0, x1 = int(x * w / size), max(int(x * w / size) + 1, int((x + 1) * w / size))
            r = g = b = a = 0.0
            for sy in range(y0, y1):
                row = sy * w
                for sx in range(x0, x1):
                    p = px[row + sx]
                    r += p[0] * p[3]
                    g += p[1] * p[3]
                    b += p[2] * p[3]
                    a += p[3]
            k, cnt = y * size + x, (y1 - y0) * (x1 - x0)
            R[k], G[k], B[k], A[k] = r / cnt, g / cnt, b / cnt, a / cnt
    return R, G, B, A


def render(size, pixels_only=False, shapes=None):
    """The icon: the 72-unit view of the scene in a rounded square, as PNG bytes (or raw RGBA)."""
    view, span = 18.0, 72.0
    sc = size / span
    tf = lambda p: ((p[0] - view) * sc, (p[1] - view) * sc)
    n = size * size
    R, G, B, A = [0.0] * n, [0.0] * n, [0.0] * n, [0.0] * n
    if shapes is None:
        shapes = [] if ICON_SOURCE else scene()
    if ICON_SOURCE:
        R, G, B, A = source_pixels(size)
    for shape in shapes:
        if size < shape["min_size"]:
            continue
        polys = [poly for prim in shape["prims"] for poly in polygons(prim)]
        for row, cov in coverage(polys, size, tf).items():
            yu = view + (row + 0.5) / sc
            for i, c in cov.items():
                col, fa = paint(shape["fill"], view + (i + 0.5) / sc, yu)
                al = min(1.0, c) * shape["alpha"] * fa
                if al <= 0:
                    continue
                k = row * size + i
                R[k] = col[0] * al + R[k] * (1 - al)
                G[k] = col[1] * al + G[k] * (1 - al)
                B[k] = col[2] * al + B[k] * (1 - al)
                A[k] = al + A[k] * (1 - al)
    mask = coverage(rounded_square(size), size, lambda p: p)
    rows = []
    for y in range(size):
        row = bytearray([0])  # PNG filter: none
        m = mask.get(y, {})
        for x in range(size):
            k = y * size + x
            a = A[k] * min(1.0, m.get(x, 0.0))
            c = (R[k] / A[k], G[k] / A[k], B[k] / A[k]) if A[k] > 0 else (0, 0, 0)
            row += bytes([int(min(1, max(0, v)) * 255 + 0.5) for v in c] + [int(min(1, a) * 255 + 0.5)])
        rows.append(bytes(row))
    if pixels_only:
        return b"".join(r[1:] for r in rows)  # RGBA, no filter bytes
    return pngio.encode(size, size, b"".join(rows), colour=6)


# ----------------------------------------------------------------------------------------------------------- writers
def write_header(path):
    """_NET_WM_ICON's layout: width, height, then ARGB pixels, one per `unsigned long` (Xlib's 32-bit format), for
    each size."""
    words = []
    for s in (32, 64, 128):
        rgba = render(s, pixels_only=True)
        words += [s, s]
        for i in range(0, len(rgba), 4):
            r, g, b, a = rgba[i:i + 4]
            words.append(a << 24 | r << 16 | g << 8 | b)
    lines = ["// Generated by launcher/make_icon.py --header - do not edit.", "#pragma once",
             "static const unsigned long g_launcher_icon[] = {"]
    for i in range(0, len(words), 8):
        lines.append("    " + ", ".join("0x%08x" % w for w in words[i:i + 8]) + ",")
    lines.append("};")
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(tmp, path)


def write_icns(path):
    """Apple's icon container: 'icns', its length, then (type, length, PNG) entries."""
    entries = b""
    for kind, size in ((b"icp4", 16), (b"icp5", 32), (b"icp6", 64), (b"ic07", 128), (b"ic08", 256),
                        (b"ic09", 512), (b"ic10", 1024)):
        data = render(size)
        entries += kind + struct.pack(">I", 8 + len(data)) + data
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(b"icns" + struct.pack(">I", 8 + len(entries)) + entries)
    os.replace(tmp, path)


def write_android(res):
    """The Android launcher icon at each screen density (mdpi 48 px ... xxxhdpi 192 px)."""
    for density, size in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        folder = os.path.join(res, "mipmap-" + density)
        os.makedirs(folder, exist_ok=True)
        tmp = os.path.join(folder, "ic_launcher.png.tmp")
        with open(tmp, "wb") as f:
            f.write(render(size))
        os.replace(tmp, os.path.join(folder, "ic_launcher.png"))


def write_ico(path, images):
    header = struct.pack("<HHH", 0, 1, len(SIZES))
    offset = 6 + 16 * len(SIZES)
    entries = b""
    for s, data in zip(SIZES, images):
        entries += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    with open(path, "wb") as f:
        f.write(header + entries + b"".join(images))
    print("wrote " + os.path.normpath(path))


def main():
    if "--icns" in sys.argv:
        write_icns(sys.argv[sys.argv.index("--icns") + 1])
        return
    if "--header" in sys.argv:
        write_header(sys.argv[sys.argv.index("--header") + 1])
        return
    if "--android" in sys.argv:
        write_android(sys.argv[sys.argv.index("--android") + 1])
        return
    images = [render(s) for s in SIZES]
    if "--png" in sys.argv:
        folder = sys.argv[sys.argv.index("--png") + 1]
        os.makedirs(folder, exist_ok=True)
        for s, data in zip(SIZES, images):
            with open(os.path.join(folder, "launcher_%d.png" % s), "wb") as f:
                f.write(data)
    write_ico(os.path.join(HERE, "launcher.ico"), images)
    with open(os.path.join(HERE, "launcher.png"), "wb") as f:
        f.write(images[-1])
    print("wrote " + os.path.normpath(os.path.join(HERE, "launcher.png")))


if __name__ == "__main__":
    main()
