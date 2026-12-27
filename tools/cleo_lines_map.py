#!/usr/bin/env python3
"""The PC's numbers of the spoken mission lines -> the console's (src/game/sa_cleo_lines.inc, docs/CLEO.md).

    python3 tools/cleo_lines_map.py PC_MAIN.SCM PS2_MAIN.SCM [PC_SCRIPT.IMG PS2_SCRIPT.IMG] [--write]

Both games load a line by number (03CF, and 04AF constants used by the conversations), but the discs number them differently.
The two main.scm files ask for the same lines in the same order, thread by thread (03A4 names), so the lists pair up. A thread
whose lists differ in length is left out; a number that would pair with two others stops the tool. Only numbers come out. The two
script.img hold the streamed scripts (phone calls, the bar, the girlfriends ...), which pair file by file. A line that stands
behind its subtitle's name (`05A9 $text 'MCES08A'`, `04AE $line 25285`) pairs by that name.
"""
import collections
import os
import re
import struct
import sys

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "game", "sa_cleo_lines.inc")
NUMBER = rb"(?:\x05(..)|\x01(....))"
ASKS = re.compile(rb"(?:\xcf\x03(?:\x04.|[\x02\x03]..)|\xaf\x04[\x02\x03]..)" + NUMBER, re.S)

NAMED = re.compile(rb"\x09([A-Z][A-Z0-9_]{3,6}\0+)\xae\x04[\x02\x03].." + NUMBER, re.S)


def subtitle_lines(path):
    """a subtitle's name -> the line set right behind it; a name with several lines is left out"""
    with open(path, "rb") as f:
        data = f.read()
    out = collections.defaultdict(set)
    for m in NAMED.finditer(data):
        out[m.group(1).strip(b"\0")].add(struct.unpack("<H", m.group(2))[0] if m.group(2) else struct.unpack("<I", m.group(3))[0])
    return {k: v.pop() for k, v in out.items() if len(v) == 1 and 2000 <= min(v) < 65536}


def found(data, start, end):
    values = [struct.unpack("<H", m.group(1))[0] if m.group(1) else struct.unpack("<I", m.group(2))[0] for m in ASKS.finditer(data, start, end)]
    return [v for v in values if 2000 <= v < 65536]


def streamed(path):
    """script.img: file name -> the lines it asks for"""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"VER2":
        sys.exit("%s is not a script.img" % path)
    out = {}
    for i in range(struct.unpack_from("<I", data, 4)[0]):
        at, size = struct.unpack_from("<IH", data, 8 + 32 * i)
        out[data[16 + 32 * i:40 + 32 * i].split(b"\0")[0].lower()] = found(data, at * 2048, (at + size) * 2048)
    return {k: v for k, v in out.items() if v}


def lines(path):
    with open(path, "rb") as f:
        data = f.read()
    names = [(m.start(), m.group(1).strip(b"\0")) for m in re.finditer(rb"\xa4\x03\x09([A-Z0-9_]{1,8}\0*)", data)]
    out = collections.OrderedDict()
    for (start, name), (end, _) in zip(names, names[1:] + [(len(data), b"")]):
        if values := found(data, start, end):
            out.setdefault(name, []).extend(values)
    return out


def main():
    paths = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(paths) not in (2, 4):
        sys.exit(__doc__)
    pc, ps2 = lines(paths[0]), lines(paths[1])
    if len(paths) == 4:
        pc.update(streamed(paths[2]))
        ps2.update(streamed(paths[3]))
    pair, left = {}, 0
    for name, numbers in pc.items():
        other = ps2.get(name, [])
        if len(other) != len(numbers):
            left += 1
            print("left out: %s, %d lines on the PC, %d here" % (name.decode("latin1"), len(numbers), len(other)))
            continue
        for a, b in zip(numbers, other):
            if pair.setdefault(a, b) != b:
                sys.exit("PC line %d pairs with %d and %d" % (a, pair[a], b))
    of_pc, here = {}, {}
    for i, path in enumerate(paths):
        (here if i % 2 else of_pc).update(subtitle_lines(path))
    before = len(pair)
    for name in of_pc.keys() & here.keys():
        a, b = of_pc[name], here[name]
        if pair.setdefault(a, b) != b:
            sys.exit("PC line %d (%s) pairs with %d and %d" % (a, name.decode(), pair[a], b))
    print("%d lines by their subtitle's name, %d of them new" % (len(of_pc.keys() & here.keys()), len(pair) - before))
    if len(set(pair.values())) != len(pair):
        print("note: %d console lines have more than one PC number" % (len(pair) - len(set(pair.values()))))
    runs = []  # {first PC number, how many, first console number}; a gap inside a run keeps the run's distance
    for a, b in sorted(pair.items()):
        if runs and b - a == runs[-1][2] - runs[-1][0]:
            runs[-1][1] = a - runs[-1][0] + 1
        else:
            runs.append([a, 1, b])
    print("%d lines, %d runs, %d threads left out" % (len(pair), len(runs), left))
    if "--write" in sys.argv:
        with open(OUT, "w") as f:
            f.write("// made by tools/cleo_lines_map.py: {first PC line, how many, first console line}. Only numbers, no game data.\n")
            row = ""
            for r in runs:
                cell = "{%d, %d, %d}, " % tuple(r)
                if len(row) + len(cell) > 150:
                    f.write(row.rstrip() + "\n")
                    row = ""
                row += cell
            f.write(row.rstrip() + "\n")


if __name__ == "__main__":
    main()
