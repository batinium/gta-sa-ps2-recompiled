#!/usr/bin/env python3
"""Check a PC-format main.scm against what the PS2 game's script loader accepts, and write a PS2-safe copy.

    python3 tools/scm_convert.py IN.scm [-o OUT.scm] [--arity ARITY.txt] [--json]

The SA main.scm of the PC and of the PS2 game has the SAME layout
(jump chain: variable space, model-name table, mission table, streamed-script table, main code) and the same instruction
encoding, so nothing needs translating structurally. What the PS2 loader does assume (read from the executable):
  * it reads exactly 200000 bytes of the file into the script space (variables + main script) and 69000 bytes per mission;
  * the model-name table has room for 395 names, the mission offset table for 200 entries;
  * the table's names are looked up by name (a name that is not a model of this game gives id -1).
This tool checks those limits, lists names the PS2 game cannot resolve (needs --ide FILES), blanks the signature name that
Sanny Builder writes into slot 0, and, with --arity (the table `tools/cleo_arity.py` writes from your own ELF), lists the
commands in the code that the PS2 game has no handler for. It never changes the code bytes: nothing is rewritten that
could change what a script does.

Nothing is read from or written to the game; the input file is only read.
"""
import argparse
import json
import struct
import sys

MAIN_SPACE = 200000       # bytes read from the start of main.scm at boot (variables + main script)
MISSION_SPACE = 69000     # bytes read at a mission's offset
MODEL_SLOTS = 395         # entries the loader's model-name table holds (0x18b)
MISSION_SLOTS = 200       # entries of the mission offset table (0xc8)
NAME_LEN = 24

TYPE_LEN = {1: 4, 2: 2, 3: 2, 4: 1, 5: 2, 6: 4, 7: 6, 8: 6, 9: 8, 0x0A: 2, 0x0B: 2, 0x0C: 6, 0x0D: 6, 0x0F: 16,
            0x10: 2, 0x11: 2, 0x12: 6, 0x13: 6}
# commands whose handler reads the instruction stream itself ("special" in the arity table): operand count, and whether a
# list of values ending in a 00 byte follows. Counts were found by decoding the disc's own main.scm to the end.
SPECIAL = {0x004F: (0, True), 0x0913: (0, True), 0x0180: (1, False), 0x0050: (1, False), 0x03C3: (3, False),
           0x04F7: (1, False), 0x0151: (1, False), 0x014F: (1, False)}


class Bad(Exception):
    pass


def u32(d, o):
    if o < 0 or o + 4 > len(d):
        raise Bad("header runs past the end of the file")
    return struct.unpack_from("<I", d, o)[0]


def parse_header(d):
    """-> dict with the layout, or raises Bad. Follows the jump chain 02 00 01 <off32> from offset 0."""
    h = {"size": len(d), "segments": []}
    o = 0
    for _ in range(8):
        if d[o:o + 3] != b"\x02\x00\x01":
            break
        t = struct.unpack_from("<i", d, o + 3)[0]
        h["segments"].append((o, t, d[o + 7] if o + 7 < len(d) else None))
        if t <= o:
            raise Bad("header jump goes backwards at 0x%X" % o)
        o = t
    if len(h["segments"]) < 5:
        raise Bad("not a SCM header: %d jumps from offset 0" % len(h["segments"]))
    h["varspace_end"] = h["segments"][1][0]
    h["globals_bytes"] = h["varspace_end"] - 8
    mo = h["segments"][1][0]                      # model table: jump, id 0, count, names
    h["model_count"] = u32(d, mo + 8)
    h["model_names_at"] = mo + 12
    so = h["segments"][2][0]                      # mission table: jump, id 1, main size, largest mission, count, ?, offsets
    h["main_size"], h["largest_mission"], h["mission_count"], h["mission_unk"] = struct.unpack_from("<IIII", d, so + 8)
    h["mission_offsets"] = list(struct.unpack_from("<%dI" % h["mission_count"], d, so + 24)) if h["mission_count"] < 100000 else []
    sc = h["segments"][3][0]                      # streamed scripts: jump, id 2, largest, count
    h["streamed_largest"], h["streamed_count"] = struct.unpack_from("<II", d, sc + 8)
    h["main_code_at"] = h["segments"][-1][1] if h["segments"] else None
    return h


def model_names(d, h):
    out = []
    for i in range(min(h["model_count"], 100000)):
        a = h["model_names_at"] + NAME_LEN * i
        out.append(d[a:a + NAME_LEN].split(b"\0")[0].decode("latin1"))
    return out


def load_arity(path):
    ar = {}
    for line in open(path):
        t = line.split()
        if t and not t[0].startswith("#"):
            ar[int(t[0], 16)] = (0 if t[1] == "-" else len(t[1]), "special" in t[2:] or "error" in t[2:])
    return ar


def decode(d, p, ar):
    """-> (next offset, command id) or None when the command is unknown / the operands do not fit."""
    if p + 2 > len(d):
        return None
    op = struct.unpack_from("<H", d, p)[0] & 0x7FFF
    if op in SPECIAL:
        k, lst = SPECIAL[op]
    elif op in ar and not ar[op][1]:
        k, lst = ar[op][0], False
    else:
        return None
    q = p + 2
    try:
        for _ in range(k):
            q = operand(d, q)
        if lst:
            while d[q] != 0:
                q = operand(d, q)
            q += 1
    except (Bad, IndexError):
        return None
    return q, op


def operand(d, q):
    t = d[q]
    if t == 0x0E:
        return q + 2 + d[q + 1]
    if t in TYPE_LEN:
        return q + 1 + TYPE_LEN[t]
    raise Bad("operand type %02X" % t)


def scan_code(d, start, end, ar):
    """linear sweep: -> (command ids used, offset where decoding stopped or None). A stop is normal at data blocks inside a
    script (text tables) and is reported, not an error."""
    used, p = {}, start
    while p < end:
        r = decode(d, p, ar)
        if r is None:
            return used, p
        used[r[1]] = used.get(r[1], 0) + 1
        p = r[0]
    return used, None


def analyse(d, ar=None, known_names=None):
    h = parse_header(d)
    issues, notes = [], []
    if h["main_size"] > MAIN_SPACE:
        issues.append("main script + variables are %d bytes: the PS2 game reads %d, the rest is cut off" % (h["main_size"], MAIN_SPACE))
    if h["largest_mission"] > MISSION_SPACE:
        issues.append("largest mission is %d bytes: the PS2 game reads %d per mission" % (h["largest_mission"], MISSION_SPACE))
    if h["model_count"] > MODEL_SLOTS:
        issues.append("%d model names: the PS2 table holds %d (memory after it would be overwritten)" % (h["model_count"], MODEL_SLOTS))
    if h["mission_count"] > MISSION_SLOTS:
        issues.append("%d missions: the PS2 offset table holds %d" % (h["mission_count"], MISSION_SLOTS))
    for i, o in enumerate(h["mission_offsets"]):
        if o >= len(d):
            issues.append("mission %d starts at %d, past the end of the file (%d bytes)" % (i, o, len(d)))
    if h["mission_offsets"] and max(h["mission_offsets"]) + MISSION_SPACE > len(d):
        notes.append("the last mission is read with %d bytes at offset %d: %d bytes past the end of the file (a short read; the disc "
                     "file has the same tail)" % (MISSION_SPACE, max(h["mission_offsets"]), max(h["mission_offsets"]) + MISSION_SPACE - len(d)))
    if len(d) < MAIN_SPACE:
        issues.append("file is %d bytes, the loader reads %d at boot" % (len(d), MAIN_SPACE))
    names = model_names(d, h)
    sig = [i for i, n in enumerate(names) if n.lower().startswith("sanny builder")]
    if sig:
        notes.append("slot %s holds the Sanny Builder signature as a model name; -o blanks it" % sig)
    if known_names is not None:
        unk = sorted({n for n in names if n and n.lower() not in known_names and not n.lower().startswith("sanny builder")})
        if unk:
            issues.append("model names the PS2 game does not have (they resolve to id -1): %s" % ", ".join(unk))
    rep = {"header": {k: v for k, v in h.items() if k not in ("mission_offsets", "segments")}, "issues": issues, "notes": notes,
           "model_names": len(names)}
    if ar:
        starts = [(h["main_code_at"] or 0, h["main_size"])] if h["main_code_at"] else []
        offs = h["mission_offsets"]
        for i, o in enumerate(offs):
            starts.append((o, offs[i + 1] if i + 1 < len(offs) else len(d)))
        used, stops = {}, 0
        for s, e in starts:
            u, stop = scan_code(d, s, min(e, len(d)), ar)
            for k, v in u.items():
                used[k] = used.get(k, 0) + v
            stops += stop is not None
        rep["commands_used"] = len(used)
        rep["segments_scanned"] = len(starts)
        rep["segments_with_undecodable_bytes"] = stops
        # a command the sweep decoded is in the arity table by construction; commands the PS2 game lacks stop the sweep, so
        # name the id at each stop that is a plausible command id but unknown to the table
        unknown = {}
        for s, e in starts:
            _u, stop = scan_code(d, s, min(e, len(d)), ar)
            if stop is not None and stop + 2 <= len(d):
                op = struct.unpack_from("<H", d, stop)[0] & 0x7FFF
                if op < 0x0B00 and op not in ar:
                    unknown[op] = unknown.get(op, 0) + 1
        rep["unknown_commands_at_stops"] = {"%04X" % k: v for k, v in sorted(unknown.items())}
        if unknown:
            issues.append("commands the PS2 game has no handler for: %s" % ", ".join("%04X" % k for k in sorted(unknown)))
    return h, rep


def convert(d, h):
    out = bytearray(d)
    for i in range(min(h["model_count"], MODEL_SLOTS)):
        a = h["model_names_at"] + NAME_LEN * i
        if bytes(out[a:a + 13]).lower() == b"sanny builder":
            out[a:a + NAME_LEN] = b"\0" * NAME_LEN
    return bytes(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("input")
    ap.add_argument("-o", "--output", help="write the PS2-safe copy here")
    ap.add_argument("--arity", help="command table from tools/cleo_arity.py (scans the code for unknown commands)")
    ap.add_argument("--ide", nargs="*", default=[], help="the disc's .IDE files: names the PS2 game knows")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    d = open(a.input, "rb").read()
    known = None
    if a.ide:
        known = set()
        for f in a.ide:
            for line in open(f, errors="replace"):
                p = [x.strip() for x in line.split(",")]
                if len(p) > 1 and p[0].isdigit():
                    known.add(p[1].lower())
    try:
        h, rep = analyse(d, load_arity(a.arity) if a.arity else None, known)
    except Bad as e:
        print("not a usable main.scm: %s" % e, file=sys.stderr)
        return 2
    if a.output:
        open(a.output, "wb").write(convert(d, h))
    if a.json:
        print(json.dumps(rep, indent=1))
    else:
        for k, v in rep["header"].items():
            print("%-18s %s" % (k, v))
        for n in rep["notes"]:
            print("note:  " + n)
        for n in rep["issues"]:
            print("ISSUE: " + n)
        for k in ("commands_used", "segments_scanned", "segments_with_undecodable_bytes", "unknown_commands_at_stops"):
            if k in rep:
                print("%-18s %s" % (k, rep[k]))
    return 1 if rep["issues"] else 0


if __name__ == "__main__":
    sys.exit(main())
