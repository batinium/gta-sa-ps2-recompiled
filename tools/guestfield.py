#!/usr/bin/env python3
"""Struct field offsets of the PS2 game (console layout), with the PC equivalent where the project documents it.

    python3 tools/guestfield.py ped                 every known CPed field (console offset, PC offset, name, status)
    python3 tools/guestfield.py ped 0x5CC           what is at CPed + 0x5CC
    python3 tools/guestfield.py ped 0x58C --pc      a PC offset (e.g. from a PC mod / CLEO script) -> console offset
    python3 tools/guestfield.py vehicle health      search by field name
    python3 tools/guestfield.py --structs           the struct names known

Struct names: ped / CPed, veh / vehicle / car / CVehicle, entity / CEntity, physical, object, weapon, wanted, camera,
script / CRunningScript, playerinfo, pool, matrix (any C-name works too). Base-class fields are included (an offset of
CEntity is valid in CPed). The CPed / CVehicle layouts differ from PC SA (CPed +0x38 / +0x40 from 0x46C, CVehicle +8):
never use a PC offset on the console without this lookup. Values in guestdb KNOWN_WRONG are flagged. Without a documented field
the answer is "unknown" plus the nearest known fields; nothing is guessed. Sources: tools/guestdb.py.
"""
import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import guestdb as db  # noqa: E402


def parse_off(s):
    s = s.strip().lstrip("+").rstrip("uU")
    if re.fullmatch(r"0[xX][0-9A-Fa-f]+", s):
        return int(s, 16)
    if re.fullmatch(r"\d+", s):
        return int(s)
    return None


def struct_fields(st, root):
    chain = [st] + db.STRUCT_BASES.get(st, [])
    return [f for f in db.fields(root) if f["struct"] in chain]


def fmt_field(f):
    pc = (" PC +0x%X" % f["pc_off"]) if f.get("pc_off") is not None else ""
    size = (" %dB" % f["size"]) if f.get("size") else ""
    inh = "" if not f.get("_inherited") else " (from %s)" % f["struct"]
    note = ("  -- " + f["note"][:100]) if f.get("note") else ""
    return "+0x%-4X %-40s%s%s [%s] %s%s%s" % (f["off"], f["name"][:40], pc, size, f["status"], f["source"], inh, note)


def consensus(rows):
    """Group rows by console offset: -> [(off, [rows])] sorted."""
    by = {}
    for r in rows:
        by.setdefault(r["off"], []).append(r)
    return sorted(by.items())


def answer(st, off, use_pc, root, as_json):
    rows = struct_fields(st, root)
    for r in rows:
        r["_inherited"] = r["struct"] != st
    out = {"struct": st, "query": "+0x%X" % off, "pc": use_pc}
    lines = []
    if use_pc:
        w = db.wrong(off, "off", st)
        pcs = [r for r in rows if r.get("pc_off") == off]
        if pcs:
            for r in pcs:
                lines.append("PC %s +0x%X = console +0x%X  %s [%s] %s" % (st, off, r["off"], r["name"], r["status"], r["source"]))
            out["console"] = ["+0x%X" % r["off"] for r in pcs]
        else:
            lines.append("unknown: no documented PC -> console mapping for %s +0x%X (the memshim tables in "
                         "src/game/sa_cleo_memshim.cpp hold the verified ones; the shift is NOT uniform)" % (st, off))
        for line in lines:
            print(line) if not as_json else None
        if as_json:
            out["lines"] = lines
            print(json.dumps(out, indent=1))
        return 0
    w = db.wrong(off, "off", st)
    if w:
        lines.append("!! WRONG for this game: %s" % w)
    hits = [r for r in rows if r["off"] == off]
    if hits:
        names = sorted({r["name"] for r in hits})
        lines.append("%s +0x%X:" % (st, off))
        for r in sorted(hits, key=lambda r: (r["status"] == "constant in src", r["source"])):
            lines.append("  " + fmt_field(r))
        srcs = [r for r in hits if r["status"] == "constant in src"]
        if len(srcs) > 2:
            lines.append("  (%d copies of this constant in src: one shared header would do, docs/HELPERS.md)" % len(srcs))
    else:
        lines.append("unknown: no source documents %s +0x%X" % (st, off))
    # the same number used as a PC offset somewhere?
    pc_same = [r for r in rows if r.get("pc_off") == off and r["off"] != off]
    for r in pc_same:
        lines.append("!! +0x%X is the PC offset of %s; on the console it is +0x%X [%s]" % (off, r["name"], r["off"], r["source"]))
    # other constants with the same name but a different value (drift)
    names = {r["name"] for r in hits if r["status"] == "constant in src"}
    for n in sorted(names):
        vals = sorted({r["off"] for r in rows if r["name"] == n})
        if len(vals) > 1:
            lines.append("!! %s has %d different values in src: %s" % (n, len(vals), ", ".join("0x%X" % v for v in vals)))
    if not hits:
        known = sorted({r["off"] for r in rows})
        before = [k for k in known if k < off][-2:]
        after = [k for k in known if k > off][:2]
        for k in before + after:
            r = next(r for r in rows if r["off"] == k)
            lines.append("  nearby: +0x%X %s [%s] %s" % (k, r["name"], r["status"], r["source"]))
    if as_json:
        out["lines"] = lines
        out["hits"] = [{k: v for k, v in r.items() if not k.startswith("_")} for r in hits]
        print(json.dumps(out, indent=1))
    else:
        print("\n".join(lines))
    return 0


def listing(st, root, word=None):
    rows = struct_fields(st, root)
    for r in rows:
        r["_inherited"] = r["struct"] != st
    if word:
        wl = word.lower()
        rows = [r for r in rows if wl in r["name"].lower() or wl in (r.get("note") or "").lower()]
    if not rows:
        print("unknown: no documented %s field%s" % (st, (" matching %r" % word) if word else ""))
        return 1
    print("%s (console offsets; PC offset where documented; constants in src are grouped)" % st)
    for off, rs in consensus(rows):
        doc = [r for r in rs if r["status"] != "constant in src"]
        consts = [r for r in rs if r["status"] == "constant in src"]
        w = db.wrong(off, "off", st)
        for r in doc:
            print("  " + fmt_field(r))
        if consts:
            names = sorted({r["name"] for r in consts})
            print("  +0x%-4X %-40s [constant in src, %d file%s] %s" % (off, ", ".join(names)[:40], len(consts),
                                                                       "" if len(consts) == 1 else "s", consts[0]["source"]))
        if w:
            print("        !! WRONG: " + w)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("struct", nargs="?")
    ap.add_argument("offset", nargs="?", help="0xNN, or a word to search the field names")
    ap.add_argument("--pc", action="store_true", help="the offset is a PC SA v1.0 offset: give the console one")
    ap.add_argument("--structs", action="store_true")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()
    root = db.ROOT
    if a.structs or not a.struct:
        known = sorted({f["struct"] for f in db.fields(root)})
        print("known structs: " + ", ".join(known))
        print("aliases: " + ", ".join("%s=%s" % kv for kv in sorted(db.STRUCT_ALIASES.items()) if kv[0] != kv[1].lower()))
        return 0
    st = db.canon_struct(a.struct)
    if a.offset is None:
        return listing(st, root)
    off = parse_off(a.offset)
    if off is None:
        return listing(st, root, a.offset)
    return answer(st, off, a.pc, root, a.json)


if __name__ == "__main__":
    sys.exit(main())
