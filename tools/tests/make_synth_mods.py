#!/usr/bin/env python3
"""Generates a synthetic test mod set for the mod support (docs/MODS.md): everything is made here from boxes and
checkerboards, nothing is copied from any game or mod. Standard library only.

    python3 tools/tests/make_synth_mods.py <mods folder> [--only NAME ...]

Mods written (each a folder under <mods folder>):

  synth-pc-car     PC-format infernus.dff + infernus.txd: a boxy car with the frame names of a PC vehicle (chassis, bonnet,
                   boot, doors with _ok / _dam, bumpers, wheel dummies and a wheel, movsteer, lamp materials with the
                   standard colour tags: head, tail, brake, reverse, turn signals, car colour tags). Shows the drawer, the
                   lamps, turn signals, steering wheel, damage parts, colours and textures.
  synth-pc-car2    the same car for `bullet.dff` / `bullet.txd` in another body colour (a second model for A/B).
  synth-newcar     a NEW vehicle (`synthcar.dff` + txd, id 3136 in vehicles.ide, handling line, carcols entry):
                   exercises the new-ids layer (docs/MODS_IDS.md "New vehicles").
  synth-handling   handling.cfg + vehicles.ide + carcols.dat edits that differ from the disc's lines (merge check).
  synth-tex-a      loose PNG replacing a road / car texture by name (the PS2 original vs replaced texture A/B).
  synth-paintjob   PC-format sultan.dff whose body material has the remap texture `remapsultanbody256`, with paintjob
                   dictionaries sultan1.txd .. sultan3.txd (the disc's three), sultan4.txd and sultanpaintjob5.txd (a PC
                   mod's extra ones): each holds one texture of its own bright colour, so a screenshot tells them apart.
  synth-cleo       a tiny compiled CLEO script (tools/cleo_asm.py) that shows a message once.

The car's texture names and sizes are made up; the bodies are boxes so they read in a screenshot from far away
(vivid magenta / cyan / yellow bands: tells "mod on" from "mod off" at a glance).
"""
import argparse
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import pngio  # noqa: E402  PNG writer (tools/pngio.py)

RW_VER = 0x1803FFFF
STRUCT, STRING, EXT, TEXTURE, MATERIAL, MATLIST, FRAMELIST, GEOMETRY = 0x01, 0x02, 0x03, 0x06, 0x07, 0x08, 0x0E, 0x0F
CLUMP, ATOMIC, GEOMLIST, TEXDICT, TEXNATIVE = 0x10, 0x14, 0x1A, 0x16, 0x15
FRAMENAME, BINMESH = 0x253F2FE, 0x50E


def chunk(t, body):
    return struct.pack("<III", t, len(body), RW_VER) + body


def rwstring(s):
    b = s.encode() + b"\0"
    while len(b) % 4:
        b += b"\0"
    return chunk(STRING, b)


# ------------------------------------------------------------------ geometry builders
class Mesh:
    """A list of triangles per material index; vertices are shared by nothing (flat shading boxes)."""

    def __init__(self):
        self.pos, self.uv, self.tris, self.mat = [], [], [], []

    def quad(self, a, b, c, d, material, uv=((0, 0), (1, 0), (1, 1), (0, 1))):
        i = len(self.pos)
        for p, t in zip((a, b, c, d), uv):
            self.pos.append(p)
            self.uv.append(t)
        self.tris.append((i, i + 1, i + 2, material))
        self.tris.append((i, i + 2, i + 3, material))

    def box(self, x0, y0, z0, x1, y1, z1, materials):
        """materials: dict face -> material index, faces: -x +x -y +y -z +z (x right, y forward, z up)."""
        P = lambda x, y, z: (x, y, z)
        m = materials
        self.quad(P(x0, y1, z0), P(x0, y0, z0), P(x0, y0, z1), P(x0, y1, z1), m["-x"])
        self.quad(P(x1, y0, z0), P(x1, y1, z0), P(x1, y1, z1), P(x1, y0, z1), m["+x"])
        self.quad(P(x0, y0, z0), P(x1, y0, z0), P(x1, y0, z1), P(x0, y0, z1), m["-y"])
        self.quad(P(x1, y1, z0), P(x0, y1, z0), P(x0, y1, z1), P(x1, y1, z1), m["+y"])
        self.quad(P(x0, y1, z0), P(x1, y1, z0), P(x1, y0, z0), P(x0, y0, z0), m["-z"])
        self.quad(P(x0, y0, z1), P(x1, y0, z1), P(x1, y1, z1), P(x0, y1, z1), m["+z"])

    def cylinder_x(self, cx, cy, cz, r, w, material, n=16):
        """a wheel: axis along x"""
        for k in range(n):
            a0, a1 = 2 * math.pi * k / n, 2 * math.pi * (k + 1) / n
            y0, z0, y1, z1 = cy + r * math.cos(a0), cz + r * math.sin(a0), cy + r * math.cos(a1), cz + r * math.sin(a1)
            self.quad((cx - w / 2, y0, z0), (cx + w / 2, y0, z0), (cx + w / 2, y1, z1), (cx - w / 2, y1, z1), material)
            # side discs (triangle fan to the centre, both sides)
            for s in (-1, 1):
                i = len(self.pos)
                xs = cx + s * w / 2
                self.pos += [(xs, cy, cz), (xs, y0, z0), (xs, y1, z1)]
                self.uv += [(0.5, 0.5), (0.5 + 0.5 * math.cos(a0), 0.5 + 0.5 * math.sin(a0)), (0.5 + 0.5 * math.cos(a1), 0.5 + 0.5 * math.sin(a1))]
                self.tris.append((i, i + 1, i + 2, material) if s > 0 else (i, i + 2, i + 1, material))


def geometry_chunk(mesh, materials):
    """materials: list of dict(color=(r,g,b,a), tex=name or None). Standard (non native) geometry with normals computed
    by the reader, BinMesh as a triangle list."""
    nv, nt = len(mesh.pos), len(mesh.tris)
    flags = 0x02 | 0x04 | 0x20 | 0x40  # positions, textured, light, modulate material colour
    body = struct.pack("<IIII", flags, nt, nv, 1)
    for u, v in mesh.uv:
        body += struct.pack("<ff", u, v)
    for a, b, c, m in mesh.tris:
        body += struct.pack("<HHHH", b, a, m, c)  # vertex2, vertex1, material, vertex3
    xs = [p[0] for p in mesh.pos]
    ys = [p[1] for p in mesh.pos]
    zs = [p[2] for p in mesh.pos]
    cx, cy, cz = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, (min(zs) + max(zs)) / 2
    rad = max(math.dist((cx, cy, cz), p) for p in mesh.pos)
    body += struct.pack("<ffffII", cx, cy, cz, rad, 1, 0)
    for p in mesh.pos:
        body += struct.pack("<fff", *p)
    st = chunk(STRUCT, body)
    mats = b""
    for m in materials:
        c = m["color"]
        ms = struct.pack("<IBBBBIIfff", 0, c[0], c[1], c[2], c[3], 0, 1 if m.get("tex") else 0, 1.0, 0.0, 1.0)
        mm = chunk(STRUCT, ms)
        if m.get("tex"):
            mm += chunk(TEXTURE, chunk(STRUCT, struct.pack("<I", 0x1106)) + rwstring(m["tex"]) + rwstring("") + chunk(EXT, b""))
        mm += chunk(EXT, b"")
        mats += chunk(MATERIAL, mm)
    ml = chunk(MATLIST, chunk(STRUCT, struct.pack("<I", len(materials)) + struct.pack("<i", -1) * len(materials)) + mats)
    per = {}
    for a, b, c, m in mesh.tris:
        per.setdefault(m, []).extend([a, b, c])
    bm = struct.pack("<III", 0, len(per), sum(len(v) for v in per.values()))
    for m in sorted(per):
        bm += struct.pack("<II", len(per[m]), m) + struct.pack("<%dI" % len(per[m]), *per[m])
    ext = chunk(EXT, chunk(BINMESH, bm))
    return chunk(GEOMETRY, st + ml + ext)


def clump(frames, atomics):
    """frames: [(name, parent, (x,y,z))]; atomics: [(frame index, geometry chunk)]"""
    fl = struct.pack("<I", len(frames))
    for name, parent, pos in frames:
        fl += struct.pack("<9f3fii", 1, 0, 0, 0, 1, 0, 0, 0, 1, pos[0], pos[1], pos[2], parent, 0x00020003)
    fbody = chunk(STRUCT, fl)
    for name, parent, pos in frames:
        fbody += chunk(EXT, chunk(FRAMENAME, name.encode()))
    geoms = b"".join(g for _, g in atomics)
    glist = chunk(GEOMLIST, chunk(STRUCT, struct.pack("<I", len(atomics))) + geoms)
    ats = b""
    for i, (fr, _) in enumerate(atomics):
        ats += chunk(ATOMIC, chunk(STRUCT, struct.pack("<IIII", fr, i, 5, 0)) + chunk(EXT, b""))
    body = chunk(STRUCT, struct.pack("<III", len(atomics), 0, 0)) + chunk(FRAMELIST, fbody) + glist + ats + chunk(EXT, b"")
    return chunk(CLUMP, body)


# ------------------------------------------------------------------ the car
def tex_pixels(kind, size):
    """RGBA rows (bytes) of the synthetic textures."""
    out = []
    for y in range(size):
        row = bytearray()
        for x in range(size):
            if kind == "body":  # diagonal stripes: the paint job a screenshot can tell
                s = ((x + y) // (size // 8)) % 2
                c = (255, 255, 255) if s else (200, 200, 205)
            elif kind == "glass":
                c = (30, 40, 60)
            elif kind == "tyre":
                c = (25, 25, 25) if (x // 4 + y // 4) % 2 else (35, 35, 35)
            elif kind == "lamp":
                c = (255, 255, 255)
            elif kind.startswith("paint"):  # paintjob N: a flat bright colour with a white diagonal band
                c = ((255, 40, 40), (40, 255, 40), (60, 90, 255), (255, 230, 0), (255, 0, 255))[(int(kind[5:]) - 1) % 5]
                if abs(x - y) < size // 8:
                    c = (255, 255, 255)
            elif kind == "stripe":
                c = (255, 0, 120) if (x // (size // 4)) % 2 else (0, 220, 255)
            else:
                c = (128, 128, 128)
            row += bytes((c[0], c[1], c[2], 255))
        out.append(bytes(row))
    return out


def txd(textures):
    """PC (D3D9) texture dictionary, 32 bit A8R8G8B8, one mip level. textures: [(name, size, kind)]"""
    body = chunk(STRUCT, struct.pack("<HH", len(textures), 9))
    for name, size, kind in textures:
        rows = tex_pixels(kind, size)
        data = b"".join(b"".join(bytes((r[i + 2], r[i + 1], r[i], r[i + 3])) for i in range(0, len(r), 4)) for r in rows)
        s = struct.pack("<IBBH", 9, 0x06, 0x11, 0) + name.encode().ljust(32, b"\0") + b"\0" * 32
        s += struct.pack("<II", 0x0500, 21) + struct.pack("<HHBBBB", size, size, 32, 1, 4, 0)
        s += struct.pack("<I", len(data)) + data
        body += chunk(TEXNATIVE, chunk(STRUCT, s) + chunk(EXT, b""))
    return chunk(TEXDICT, body + chunk(EXT, b""))


# colour tags used by PC car mods (docs/MODS.md "Vehicle features")
PRIMARY, SECONDARY, TERT, QUAT = (60, 255, 0, 255), (255, 0, 175, 255), (0, 255, 255, 255), (255, 0, 255, 255)
HEAD_L, HEAD_R = (255, 175, 0, 255), (0, 255, 200, 255)
TAIL_L, TAIL_R = (185, 255, 0, 255), (255, 60, 0, 255)
BRAKE_L, BRAKE_R = (184, 255, 0, 255), (255, 59, 0, 255)
REV_L, REV_R = (255, 173, 0, 255), (0, 255, 198, 255)
SIG_FL, SIG_FR = (183, 255, 0, 255), (255, 58, 0, 255)
SIG_RL, SIG_RR = (181, 255, 0, 255), (255, 56, 0, 255)
SIG_SL, SIG_SR = (182, 255, 0, 255), (255, 57, 0, 255)


def make_car(stripe=False, scale=1.0, body_tex=None):
    """Returns (dff bytes, txd bytes) for a box car of about 4.4 x 1.9 x 1.3 m, y forward."""
    s = scale
    mats = [
        dict(color=PRIMARY, tex=body_tex or ("synthbody" if stripe else None)),  # 0 body, car colour tag
        dict(color=SECONDARY),  # 1 trim, secondary colour tag
        dict(color=(255, 255, 255, 255), tex="synthglass"),  # 2 glass
        dict(color=(255, 255, 255, 255), tex="synthtyre"),  # 3 tyre
        dict(color=HEAD_L), dict(color=HEAD_R),  # 4 5
        dict(color=TAIL_L), dict(color=TAIL_R),  # 6 7
        dict(color=BRAKE_L), dict(color=BRAKE_R),  # 8 9
        dict(color=REV_L), dict(color=REV_R),  # 10 11
        dict(color=SIG_FL), dict(color=SIG_FR),  # 12 13
        dict(color=SIG_RL), dict(color=SIG_RR),  # 14 15
        dict(color=SIG_SL), dict(color=SIG_SR),  # 16 17
        dict(color=(255, 255, 255, 255), tex="synthstripe"),  # 18 roof stripe
        dict(color=(20, 20, 20, 255)),  # 19 dark: bumpers, steering wheel
    ]
    allm = {k: 0 for k in ("-x", "+x", "-y", "+y", "-z", "+z")}

    def M(**kw):
        d = dict(allm)
        d.update(kw)
        return d

    frames = [
        ("clump_root", -1, (0, 0, 0)),
        ("chassis_dummy", 0, (0, 0, -0.55)),  # SA vehicles have their origin at axle height: the ground is 0.55 m below
    ]
    atoms = []

    def add(name, parent_idx, pos, mesh, geo_mats):
        frames.append((name, parent_idx, pos))
        atoms.append((len(frames) - 1, geometry_chunk(mesh, geo_mats)))
        return len(frames) - 1

    # chassis: lower body and cabin with glass, roof stripe, rear lamps and head lamps as thin slabs
    ch = Mesh()
    ch.box(-0.95 * s, -2.0 * s, 0.25, 0.95 * s, 2.1 * s, 0.75, M(**{"+z": 0, "-z": 19}))
    ch.box(-0.85 * s, -1.0 * s, 0.75, 0.85 * s, 1.0 * s, 1.25, M(**{"+z": 18, "-x": 2, "+x": 2, "-y": 2, "+y": 2}))
    ch.box(-0.80 * s, 2.10 * s, 0.45, -0.45 * s, 2.14 * s, 0.60, M(**{k: 4 for k in allm}))   # head lamp L
    ch.box(0.45 * s, 2.10 * s, 0.45, 0.80 * s, 2.14 * s, 0.60, M(**{k: 5 for k in allm}))     # head lamp R
    ch.box(-0.90 * s, -2.04 * s, 0.50, -0.55 * s, -2.0 * s, 0.62, M(**{k: 6 for k in allm}))  # tail L
    ch.box(0.55 * s, -2.04 * s, 0.50, 0.90 * s, -2.0 * s, 0.62, M(**{k: 7 for k in allm}))    # tail R
    ch.box(-0.55 * s, -2.04 * s, 0.50, -0.30 * s, -2.0 * s, 0.62, M(**{k: 8 for k in allm}))  # brake L
    ch.box(0.30 * s, -2.04 * s, 0.50, 0.55 * s, -2.0 * s, 0.62, M(**{k: 9 for k in allm}))    # brake R
    ch.box(-0.30 * s, -2.04 * s, 0.50, -0.15 * s, -2.0 * s, 0.62, M(**{k: 10 for k in allm})) # reverse L
    ch.box(0.15 * s, -2.04 * s, 0.50, 0.30 * s, -2.0 * s, 0.62, M(**{k: 11 for k in allm}))   # reverse R
    ch.box(-0.95 * s, 2.0 * s, 0.50, -0.82 * s, 2.14 * s, 0.60, M(**{k: 12 for k in allm}))   # signal front L
    ch.box(0.82 * s, 2.0 * s, 0.50, 0.95 * s, 2.14 * s, 0.60, M(**{k: 13 for k in allm}))     # signal front R
    ch.box(-0.95 * s, -2.04 * s, 0.64, -0.80 * s, -2.0 * s, 0.72, M(**{k: 14 for k in allm})) # signal rear L
    ch.box(0.80 * s, -2.04 * s, 0.64, 0.95 * s, -2.0 * s, 0.72, M(**{k: 15 for k in allm}))   # signal rear R
    ch.box(-0.97 * s, 1.2 * s, 0.50, -0.95 * s, 1.35 * s, 0.58, M(**{k: 16 for k in allm}))   # side repeater L
    ch.box(0.95 * s, 1.2 * s, 0.50, 0.97 * s, 1.35 * s, 0.58, M(**{k: 17 for k in allm}))     # side repeater R
    add("chassis", 1, (0, 0, 0), ch, mats)
    # a cheaper hull for distance
    lo = Mesh()
    lo.box(-0.95 * s, -2.0 * s, 0.25, 0.95 * s, 2.1 * s, 0.75, M())
    add("chassis_vlo", 1, (0, 0, 0), lo, mats)
    # bonnet, boot, doors, bumpers, in intact and damaged versions (the damaged ones beside the car, as PC files keep them)
    for name, pos, size in (("bonnet", (0, 1.4 * s, 0.76), (0.9, 0.6, 0.04)), ("boot", (0, -1.5 * s, 0.76), (0.9, 0.45, 0.04))):
        d = frames.append((name + "_dummy", 1, pos)) or len(frames) - 1
        for suffix, off in (("_ok", 0.0), ("_dam", 6.0)):
            m = Mesh()
            m.box(-size[0] * s, -size[1], 0, size[0] * s, size[1], size[2] * 2, M(**{"+z": 0 if suffix == "_ok" else 1}))
            frames.append((name + suffix, d, (off if suffix == "_dam" else 0, 0, 0)))
            atoms.append((len(frames) - 1, geometry_chunk(m, mats)))
    for name, x, y in (("door_lf", -0.96 * s, 0.4), ("door_rf", 0.96 * s, 0.4), ("door_lr", -0.96 * s, -0.7), ("door_rr", 0.96 * s, -0.7)):
        d = frames.append((name + "_dummy", 1, (x, y, 0.5))) or len(frames) - 1
        for suffix, off in (("_ok", 0.0), ("_dam", 6.0)):
            m = Mesh()
            m.box(-0.02, -0.4, 0, 0.02, 0.4, 0.5, M(**{"+x": 1 if suffix == "_dam" else 2, "-x": 1 if suffix == "_dam" else 2}))
            frames.append((name + suffix, d, (off if suffix == "_dam" else 0, 0, 0)))
            atoms.append((len(frames) - 1, geometry_chunk(m, mats)))
    for name, y in (("bump_front", 2.12 * s), ("bump_rear", -2.1 * s)):
        d = frames.append((name + "_dummy", 1, (0, y, 0.35))) or len(frames) - 1
        for suffix, off in (("_ok", 0.0), ("_dam", 6.0)):
            m = Mesh()
            m.box(-0.95 * s, -0.06, 0, 0.95 * s, 0.06, 0.2, M(**{k: 19 for k in allm}))
            frames.append((name + suffix, d, (off if suffix == "_dam" else 0, 0, 0)))
            atoms.append((len(frames) - 1, geometry_chunk(m, mats)))
    # wheel dummies at the disc car's positions (replaced by the placement logic): lf rf lb rb, one shared wheel mesh
    for name, x, y in (("wheel_lf_dummy", -0.95 * s, 1.3), ("wheel_rf_dummy", 0.95 * s, 1.3), ("wheel_lb_dummy", -0.95 * s, -1.3), ("wheel_rb_dummy", 0.95 * s, -1.3)):
        frames.append((name, 1, (x, y, 0.33)))
    w = Mesh()
    w.cylinder_x(0, 0, 0, 0.33, 0.22, 3)
    add("wheel", 1, (0, 0, 0), w, mats)
    # steering wheel
    sw = Mesh()
    sw.box(-0.18, -0.02, -0.18, 0.18, 0.02, 0.18, M(**{k: 19 for k in allm}))
    frames.append(("movsteer", 1, (-0.4 * s, 0.35, 0.95)))
    atoms.append((len(frames) - 1, geometry_chunk(sw, mats)))
    texs = [("synthbody", 64, "body"), ("synthglass", 32, "glass"), ("synthtyre", 32, "tyre"), ("synthstripe", 64, "stripe")]
    if body_tex:
        texs.append((body_tex, 64, "body"))
    return clump(frames, atoms), txd(texs)


# ------------------------------------------------------------------ PNG
def png(path, size, a, b):
    raw = b""
    for y in range(size):
        raw += b"\0"
        for x in range(size):
            c = a if ((x // 16) + (y // 16)) % 2 == 0 else b
            if abs(x - y) < 3:
                c = (255, 255, 255)
            raw += bytes(c) + b"\xff"

    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(pngio.encode(size, size, raw, colour=6, level=-1))


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    mode = "wb" if isinstance(data, bytes) else "w"
    with open(path, mode) as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dest")
    ap.add_argument("--only", nargs="*")
    ap.add_argument("--tex", nargs="*", default=["roadsign256", "vehiclegrunge256"], help="texture names for synth-tex-a")
    a = ap.parse_args()
    want = lambda n: not a.only or n in a.only
    D = a.dest
    if want("synth-pc-car"):
        dff, t = make_car(stripe=True)
        write(f"{D}/synth-pc-car/infernus.dff", dff)
        write(f"{D}/synth-pc-car/infernus.txd", t)
        write(f"{D}/synth-pc-car/mod.ini", "name=Synthetic PC car (infernus)\nauthor=test generator\ncategory=vehicle\n")
    if want("synth-pc-car2"):
        dff, t = make_car(stripe=False, scale=1.05)
        write(f"{D}/synth-pc-car2/bullet.dff", dff)
        write(f"{D}/synth-pc-car2/bullet.txd", t)
        write(f"{D}/synth-pc-car2/mod.ini", "name=Synthetic PC car (bullet)\nauthor=test generator\ncategory=vehicle\n")
    if want("synth-newcar"):
        dff, t = make_car(stripe=True)
        write(f"{D}/synth-newcar/synthcar.dff", dff)
        write(f"{D}/synth-newcar/synthcar.txd", t)
        write(f"{D}/synth-newcar/mod.ini", "name=Synthetic new vehicle\nauthor=test generator\ncategory=vehicle\n")
        write(f"{D}/synth-newcar/data/vehicles.ide",
              "cars\n3136, synthcar, synthcar, car, SYNTHCAR, SYNTHCAR, null, executive, 5, 0, 0, -1, 0.7, 0.7, -1\nend\n")
        write(f"{D}/synth-newcar/data/handling.cfg",
              "SYNTHCAR 1500.0 3800.0 2.0 0.0 -0.3 0.0 70 0.8 0.8 0.5 5 200.0 25.0 5.0 R P 6.0 0.5 0 35.0 1.0 0.1 0.0 0.3 -0.15 0.5 0.3 0.28 0.4 70000 40000000 0 0 1 1\n")
    if want("synth-handling"):
        write(f"{D}/synth-handling/data/handling.cfg",
              "BULLET 1100.0 3000.0 1.8 0.0 -0.1 0.0 70 0.8 0.8 0.5 5 250.0 40.0 5.0 R P 9.0 0.5 0 35.0 1.0 0.2 0.0 0.3 -0.15 0.5 0.3 0.28 0.4 70000 40000000 0 0 1 1\n")
        write(f"{D}/synth-handling/mod.ini", "name=Synthetic handling edit\nauthor=test generator\n")
    if want("synth-tex-a"):
        for i, n in enumerate(a.tex):
            png(f"{D}/synth-tex-a/{n}.png", 128, ((255, 0, 255), (255, 230, 0), (0, 230, 255))[i % 3], (0, 0, 0))
        write(f"{D}/synth-tex-a/mod.ini", "name=Synthetic texture pack A\nauthor=test generator\ncategory=texture\n")
    if want("synth-cleo"):
        import subprocess
        src = os.path.join(D, "synth-cleo", "synth.txt")
        write(src, ";\n:start\n03A4 'SYNTHCL'\n:wait_player\n0001 100\n00D6 0\n0256 0\n004D @wait_player\n"
                   "0AB3 0 777\n0ACA \"SYNTHETIC CLEO SCRIPT RUNNING\"\n0A93\n")
        subprocess.check_call([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "cleo_asm.py"),
                               src, os.path.join(D, "synth-cleo", "synth.cs")])
        os.remove(src)
        write(f"{D}/synth-cleo/mod.ini", "name=Synthetic CLEO script\nauthor=test generator\ncategory=script\n")
    if want("synth-paintjob"):
        dff, t = make_car(stripe=False, body_tex="remapsultanbody256")
        write(f"{D}/synth-paintjob/sultan.dff", dff)
        write(f"{D}/synth-paintjob/sultan.txd", t)
        for n, fname in ((1, "sultan1"), (2, "sultan2"), (3, "sultan3"), (4, "sultan4"), (5, "sultanpaintjob5")):
            write(f"{D}/synth-paintjob/{fname}.txd", txd([(f"sultan{n}body256", 64, f"paint{n}")]))
        write(f"{D}/synth-paintjob/mod.ini", "name=Synthetic PC paintjobs (sultan)\nauthor=test generator\ncategory=vehicle\n")
    if want("synth-img"):
        # a mod that ships a (tiny) PC gta3.img: VER2, 2048-byte sectors, entries infernus.dff / infernus.txd
        dff, t = make_car(stripe=True, scale=1.0)
        entries = [("infernus.dff", dff), ("infernus.txd", t)]
        body, dirs, sector = b"", b"", 1  # sector 0 holds the header and the directory (2 entries fit)
        for n, data in entries:
            secs = (len(data) + 2047) // 2048
            dirs += struct.pack("<IHH24s", sector, secs, 0, n.encode())
            body += data + b"\0" * (secs * 2048 - len(data))
            sector += secs
        head = b"VER2" + struct.pack("<I", len(entries)) + dirs
        write(f"{D}/synth-img/models/gta3.img", head + b"\0" * (2048 - len(head)) + body)
        write(f"{D}/synth-img/mod.ini", "name=Synthetic whole gta3.img\nauthor=test generator\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
