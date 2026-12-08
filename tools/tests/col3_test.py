#!/usr/bin/env python3
"""COL3 -> COL2 conversion test (src/game/sa_modconv.cpp, docs/MODS.md "Collision"). Every input is made here (no game data).

    python3 tools/tests/col3_test.py BIN                 make synthetic COL3 / COL4 / COL2 / COLL entries, convert them with
                                                         BIN --convert (tools/tests/modconv_test.cpp), check the result
    python3 tools/tests/col3_test.py --upgrade IN OUT    write IN's COL2 entries as COL3 with a shadow mesh (a copy of the
                                                         collision mesh, stored between the sections) - for an in-game test
                                                         with a collision file of your own disc: put OUT in a mod under IN's name

The check parses the converted file with its own reader: every entry COL2 (COLL kept), the same spheres, boxes, faces,
face groups and the vertices the faces use, bounds and name unchanged, the shadow flag cleared. Exit code 1 on failure.
"""
import os
import random
import struct
import subprocess
import sys
import tempfile

SPHERE, BOX, VERT, FACE, GROUP = 20, 28, 6, 8, 28
HDR = {b'COL2': 104, b'COL3': 116, b'COL4': 120}


def entry(version, name, model_id, spheres=(), boxes=(), verts=(), faces=(), groups=None, shadow=None, flags=2, order='sbvgf'):
    """One entry. spheres / boxes / faces: lists of raw byte strings; verts: list of (x, y, z) int16; groups: list of
    (raw 24-byte bounds, start, end) or None; shadow: (verts, faces) or None. `order` places the sections (s spheres,
    b boxes, v vertices, g groups + faces, h shadow mesh) to test offsets that are not in the usual order."""
    fourcc = version
    hdr = HDR[fourcc]
    body = bytearray()
    offs = {}

    def place(key, data, align=4):
        while (hdr + len(body)) % align:
            body.append(0)
        offs[key] = hdr + len(body) if data else 0
        body.extend(data)

    vdata = b''.join(struct.pack('<hhh', *v) for v in verts)
    gdata = b''
    if groups is not None:
        flags |= 8
        gdata = b''.join(g[0] + struct.pack('<HH', g[1], g[2]) for g in groups) + struct.pack('<I', len(groups))
    sh_v = sh_f = b''
    nsf = 0
    if shadow is not None:
        flags |= 16
        sh_v = b''.join(struct.pack('<hhh', *v) for v in shadow[0])
        sh_f = b''.join(shadow[1])
        nsf = len(shadow[1])
    for k in order:
        if k == 's':
            place('s', b''.join(spheres))
        elif k == 'b':
            place('b', b''.join(boxes))
        elif k == 'v':
            place('v', vdata)
        elif k == 'g':
            if faces:
                place('gf', gdata + b''.join(faces))
                offs['f'] = offs['gf'] + len(gdata)
            else:
                offs['f'] = 0
        elif k == 'h' and shadow is not None:
            place('hv', sh_v)
            place('hf', sh_f)
    counts = struct.pack('<HHHBBI', len(spheres), len(boxes), len(faces), 0, 0, flags)
    o = struct.pack('<6I', offs.get('s', 0), offs.get('b', 0), 0, offs.get('v', 0), offs.get('f', 0), 0)
    extra = b''
    if fourcc != b'COL2':
        extra = struct.pack('<3I', nsf, offs.get('hv', 0), offs.get('hf', 0))
    if fourcc == b'COL4':
        extra += struct.pack('<I', 0)
    bounds = struct.pack('<10f', -1, -2, -3, 1, 2, 3, 0, 0, 0, 3.7)
    namefield = name.encode().ljust(22, b'\0')[:22]
    rest = namefield + struct.pack('<H', model_id) + bounds + counts + o + extra + bytes(body)
    return fourcc + struct.pack('<I', len(rest)) + rest


def surface(rng):
    return bytes([rng.randrange(0, 179), rng.randrange(0, 4), rng.randrange(0, 255), rng.randrange(0, 255)])


def sphere(rng):
    return struct.pack('<4f', rng.uniform(-50, 50), rng.uniform(-50, 50), rng.uniform(-5, 5), rng.uniform(0.1, 9)) + surface(rng)


def box(rng):
    a = [rng.uniform(-50, 0) for _ in range(3)]
    return struct.pack('<6f', *a, *[x + rng.uniform(0.1, 20) for x in a]) + surface(rng)


def mesh(rng, nv, nf):
    verts = [tuple(rng.randrange(-30000, 30000) for _ in range(3)) for _ in range(nv)]
    faces = [struct.pack('<HHHBB', rng.randrange(nv), rng.randrange(nv), rng.randrange(nv), rng.randrange(179), rng.randrange(255)) for _ in range(nf)]
    # the last face uses the last vertex (the converter keeps the vertices up to the highest index)
    faces[-1] = struct.pack('<HHHBB', 0, 1, nv - 1, 1, 2)
    return verts, faces


def coll_entry(name):
    body = name.encode().ljust(22, b'\0')[:22] + struct.pack('<H', 0) + bytes(range(40)) + struct.pack('<I', 0) * 5
    return b'COLL' + struct.pack('<I', len(body)) + body


def synthetic():
    rng = random.Random(1234)
    entries, expect = [], []

    def add(version, name, **kw):
        entries.append(entry(version, name, 12868, **kw))
        expect.append((name, kw))

    add(b'COL3', 'spheres_boxes', spheres=[sphere(rng) for _ in range(3)], boxes=[box(rng) for _ in range(2)])
    v, f = mesh(rng, 40, 60)
    g = [(struct.pack('<6f', -1, -1, -1, 1, 1, 1), 0, 29), (struct.pack('<6f', -2, -2, -2, 2, 2, 2), 30, 59)]
    sv, sf = mesh(rng, 10, 8)
    add(b'COL3', 'mesh_groups_shadow', spheres=[sphere(rng)], verts=v, faces=f, groups=g, shadow=(sv, sf), order='shvbg')
    v, f = mesh(rng, 7, 5)  # 7 vertices: 42 bytes, not a multiple of 4
    add(b'COL3', 'odd_vertices', boxes=[box(rng)], verts=v, faces=f, shadow=(v, f))
    add(b'COL2', 'plain_col2', spheres=[sphere(rng)])
    v, f = mesh(rng, 12, 20)
    add(b'COL4', 'col4_entry', verts=v, faces=f, shadow=(v[:3], f[:1]), order='vhgsb')
    add(b'COL3', 'empty_one')
    data = b''.join(entries[:3]) + coll_entry('old_v1') + b''.join(entries[3:]) + bytes(2048 - (sum(map(len, entries)) + 100) % 2048)
    return data, expect


def parse(data):
    out, p = [], 0
    while p + 8 <= len(data):
        fc = data[p:p + 4]
        if fc not in (b'COLL', b'COL2', b'COL3', b'COL4'):
            break
        size = struct.unpack_from('<I', data, p + 4)[0]
        e = data[p:p + 8 + size]
        name = e[8:30].split(b'\0')[0].decode()
        if fc == b'COLL':
            out.append({'v': fc, 'name': name, 'raw': e})
            p += 8 + size
            continue
        ns, nb, nf, nl, _, flags = struct.unpack_from('<HHHBBI', e, 72)
        oS, oB, oL, oV, oF, oP = struct.unpack_from('<6I', e, 84)
        d = {'v': fc, 'name': name, 'head': e[8:72], 'flags': flags, 'size': size,
             's': [e[4 + oS + i * SPHERE:4 + oS + (i + 1) * SPHERE] for i in range(ns)],
             'b': [e[4 + oB + i * BOX:4 + oB + (i + 1) * BOX] for i in range(nb)],
             'f': [e[4 + oF + i * FACE:4 + oF + (i + 1) * FACE] for i in range(nf)], 'g': None, 'vt': []}
        if nf:
            top = max(max(struct.unpack_from('<HHH', x)) for x in d['f'])
            d['vt'] = [struct.unpack_from('<hhh', e, 4 + oV + i * VERT) for i in range(top + 1)]
            if flags & 8:
                n = struct.unpack_from('<I', e, 4 + oF - 4)[0]
                base = 4 + oF - 4 - n * GROUP
                d['g'] = [(e[base + i * GROUP:base + i * GROUP + 24],) + struct.unpack_from('<HH', e, base + i * GROUP + 24) for i in range(n)]
        for k, o in (('s', oS), ('b', oB), ('v', oV), ('f', oF)):
            if o and (o < HDR[fc] or o > size + 4):
                d['bad'] = f'offset {k}={o}'
        out.append(d)
        p += 8 + size
    return out


def check(converted, original):
    bad = []
    a, b = parse(converted), parse(original)
    if len(a) != len(b):
        return [f'{len(a)} entries, expected {len(b)}']
    for x, y in zip(a, b):
        n = y['name']
        if y['v'] == b'COLL':
            if x.get('raw') != y['raw']:
                bad.append(f'{n}: COLL entry changed')
            continue
        if x['v'] != b'COL2':
            bad.append(f"{n}: still {x['v']}")
        for k in ('head', 's', 'b', 'f', 'vt', 'g'):
            if x[k] != y[k]:
                bad.append(f'{n}: {k} differs')
        if x['flags'] != y['flags'] & ~16:
            bad.append(f"{n}: flags {x['flags']:#x}")
        if x['size'] % 4:
            bad.append(f"{n}: size {x['size']} not a multiple of 4")
        if 'bad' in x:
            bad.append(f"{n}: {x['bad']}")
    return bad


def upgrade(src, dst):
    data = open(src, 'rb').read()
    out, p, n = bytearray(), 0, 0
    for d in parse(data):
        size = struct.unpack_from('<I', data, p + 4)[0]
        raw = data[p:p + 8 + size]
        p += 8 + size
        if d['v'] != b'COL2':
            out += raw
            continue
        verts, faces = d['vt'], d['f']
        groups = None
        if d['g'] is not None:
            groups = [(g[0], g[1], g[2]) for g in d['g']]
        e = entry(b'COL3', d['name'], struct.unpack_from('<H', raw, 30)[0], spheres=d['s'], boxes=d['b'], verts=verts, faces=faces,
                  groups=groups, shadow=(verts, faces) if faces else None, flags=d['flags'] & ~8, order='shvbg')
        e = e[:8] + raw[8:72] + e[72:]  # the original bounds
        out += e
        n += 1
    out += data[p:]
    open(dst, 'wb').write(out)
    print(f'{n} COL2 entries written as COL3 to {dst} ({len(data)} -> {len(out)} bytes)')


def main():
    if len(sys.argv) == 4 and sys.argv[1] == '--upgrade':
        upgrade(sys.argv[2], sys.argv[3])
        return 0
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    data, _ = synthetic()
    with tempfile.TemporaryDirectory() as t:
        src, dst = os.path.join(t, 'in.col'), os.path.join(t, 'out.col')
        open(src, 'wb').write(data)
        r = subprocess.run([sys.argv[1], '--convert', src, dst], capture_output=True, text=True)
        print(r.stdout.strip())
        if r.returncode:
            print('converter refused the synthetic file')
            return 1
        out = open(dst, 'rb').read()
        bad = check(out, data)
        # a second pass must change nothing (COL2 in, the same bytes out)
        r2 = subprocess.run([sys.argv[1], '--convert', dst, src], capture_output=True, text=True)
        if r2.returncode or open(src, 'rb').read() != out:
            bad.append('converting the result again changed it')
        # truncated and corrupted inputs must be refused, never crash
        for cut in (len(data) // 3, 200, 9):
            open(src, 'wb').write(data[:cut])
            r3 = subprocess.run([sys.argv[1], '--convert', src, dst], capture_output=True, text=True)
            if r3.returncode == 0 and cut != len(data) // 3:
                bad.append(f'a file cut at {cut} bytes was accepted')
            if r3.returncode < 0:
                bad.append(f'crash on a file cut at {cut} bytes')
    for b in bad:
        print('FAIL', b)
    print('all passed' if not bad else f'{len(bad)} FAILED')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
