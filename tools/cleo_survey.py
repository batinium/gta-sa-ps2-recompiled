#!/usr/bin/env python3
"""Survey of compiled CLEO scripts (.cs): which commands they use and whether this project's CLEO layer runs them.

Reads the opcode table src/game/sa_cleo_opcodes.inc (the same table the game uses), walks each file's bytecode linearly and
reports per file: commands used (name, class Game / Host / Deny / unknown), the reason a file would stop, writes to global
variables, and an overall verdict. Commands that are not in the table are skipped by guessing their operand count (the
count that lets the next instructions decode as known commands); the guess is printed, so it can be checked.

    python3 tools/cleo_survey.py DIR_OR_FILE... [--opcodes] [--json OUT]

Nothing is written next to the scripts; files are only read.
"""
import argparse
import json
import os
import re
import struct
import sys
from collections import Counter, defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
TABLE = os.path.join(HERE, "..", "src", "game", "sa_cleo_opcodes.inc")

# operand data types of the SCM encoding: type byte -> bytes that follow
sys.path.insert(0, HERE)
from scm_convert import TYPE_LEN  # noqa: E402  operand type byte -> bytes that follow (one table, tools/scm_convert.py)
GLOBAL_TYPES = {2, 7, 0x0A, 0x0C, 0x10, 0x12}
LOCAL_TYPES = {3, 8, 0x0B, 0x0D, 0x11, 0x13}
OUT_KINDS = set("IFNCVJSw")


def load_table(path=TABLE):
    ops = {}
    rx = re.compile(r'^\s*CLEO_OP\(0x([0-9A-Fa-f]{4}),\s*"([^"]*)",\s*"([^"]*)",\s*(\w+)\)\s*(?://\s*(.*))?$')
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = rx.match(line)
            if m:
                ops[int(m.group(1), 16)] = {"name": m.group(2), "sig": m.group(3), "cls": m.group(4), "why": (m.group(5) or "").strip()}
    return ops


class Bad(Exception):
    pass


def operand(data, p, kind):
    """-> (new p, type byte, value or None). kind 's' accepts text forms and the untyped 8-byte label."""
    if p >= len(data):
        raise Bad("past end")
    t = data[p]
    if t == 0x0E:
        if p + 1 >= len(data):
            raise Bad("past end")
        return p + 2 + data[p + 1], t, None
    if t in TYPE_LEN and (t <= 8 or kind in "sSn*awN"):
        n = TYPE_LEN[t]
        if p + 1 + n > len(data):
            raise Bad("past end")
        raw = data[p + 1:p + 1 + n]
        val = None
        if t == 1:
            val = struct.unpack("<i", raw)[0]
        elif t == 4:
            val = struct.unpack("<b", raw)[0]
        elif t == 5:
            val = struct.unpack("<h", raw)[0]
        elif t == 6:
            val = struct.unpack("<f", raw)[0]
        elif t in (2, 3, 0x0A, 0x0B, 0x10, 0x11):
            val = struct.unpack("<H", raw)[0]
        return p + 1 + n, t, val
    if kind in "sSa" and 0x20 <= t < 0x7F:  # old-style label: 8 raw characters, no type byte
        if p + 8 > len(data):
            raise Bad("past end")
        return p + 8, 0x09, None
    raise Bad("bad operand type 0x%02X" % t)


def decode(data, p, op, ops):
    """-> (length, operand list [(kind, type, value)]) for a known command; raises Bad."""
    sig = ops[op]["sig"]
    start = p
    p += 2
    out = []
    for k in sig:
        if k == "*":
            while True:
                if p >= len(data):
                    raise Bad("var-args past end")
                if data[p] == 0:
                    p += 1
                    break
                p, t, v = operand(data, p, "*")
                out.append(("*", t, v))
            continue
        p, t, v = operand(data, p, k)
        out.append((k, t, v))
    return p - start, out


def guess(data, p, ops, depth=3):
    """operand count for an unknown command at p: the smallest count after which `depth` instructions decode
    (operands may be numbers, variables or text)"""
    for n in range(0, 16):
        q = p + 2
        try:
            for _ in range(n):
                q, _t, _v = operand(data, q, "a")
        except Bad:
            break
        if follows(data, q, ops, depth):
            return n, q - p
    return None, None


def follows(data, q, ops, depth):
    """the bytes at q decode as up to `depth` known commands (stopping early at another unknown command is fine once one
    known command decoded)"""
    good = 0
    for _ in range(depth):
        if q == len(data):
            return True
        if q + 2 > len(data):
            return False
        op = struct.unpack_from("<H", data, q)[0] & 0x7FFF
        if op not in ops:
            if op >= 0x0B80 or depth <= 1:
                return False
            n, ln = guess(data, q, ops, depth - 1)
            if ln is None:
                return False
            q += ln
            good += 1
            continue
        try:
            n, _ = decode(data, q, op, ops)
        except Bad:
            return False
        q += n
        good += 1
    return True


JUMPS = {0x0002: "goto", 0x004C: "cond", 0x004D: "cond", 0x0050: "call", 0x0AA0: "call", 0x0AB1: "call"}
ENDS = {0x004E, 0x0A93, 0x0051, 0x0AB2, 0x0AA1}


def target(off):
    """jump operand -> file offset: negative = from the start of the script (CLEO), positive = file offset too (a .cs has no
    main.scm to jump into; Sanny Builder headers use positive offsets)"""
    return -off if off < 0 else off


def survey(path, ops):
    data = open(path, "rb").read()
    rep = {"listing": [], "file": path, "bytes": len(data), "ops": Counter(), "unknown": {}, "deny": Counter(), "global_writes": Counter(),
           "global_reads": Counter(), "high_locals": 0, "desync": [], "instructions": 0}
    seen = set()
    work = [0]
    while work:
        p = work.pop()
        while 0 <= p < len(data) - 1 and p not in seen:
            seen.add(p)
            raw = struct.unpack_from("<H", data, p)[0]
            op = raw & 0x7FFF
            rep["instructions"] += 1
            if op in ops and ops[op]["cls"] == "Special":
                rep["deny"][op] += 1
                rep["ops"][op] += 1
                cnt, n = guess(data, p, {k: v for k, v in ops.items() if v["cls"] != "Special"})
                if n is None:
                    rep["desync"].append("0x%X %04X: special, cannot skip" % (p, op))
                    break
                p += n
                continue
            if op in ops:
                try:
                    n, args = decode(data, p, op, ops)
                except Bad as e:
                    rep["desync"].append("0x%X %04X %s: %s" % (p, op, ops[op]["name"], e))
                    break
                rep["ops"][op] += 1
                rep["listing"].append((p, op, ops[op]["name"], args))
                if ops[op]["cls"] == "Deny":
                    rep["deny"][op] += 1
                for k, t, v in args:
                    if t in GLOBAL_TYPES:
                        (rep["global_writes"] if k in OUT_KINDS else rep["global_reads"])[v] += 1
                    if t == 3 and v is not None and v > 33:
                        rep["high_locals"] += 1
                if op in JUMPS and args and args[0][2] is not None:
                    work.append(target(args[0][2]))
                    if JUMPS[op] == "goto":
                        break
                if op in ENDS:
                    break
                p += n
            else:
                cnt, n = guess(data, p, ops)
                if n is None:
                    rep["desync"].append("0x%X %04X: unknown, cannot skip" % (p, op))
                    break
                u = rep["unknown"].setdefault(op, {"count": 0, "operands": Counter()})
                u["count"] += 1
                u["operands"][cnt] += 1
                rep["ops"][op] += 1
                rep["listing"].append((p, op, "?", "%d operand(s) guessed, %s" % (cnt, data[p + 2:p + n].hex())))
                p += n
    return rep


def verdict(rep, ops):
    if rep["desync"]:
        return "STOPS (cannot decode: %s)" % rep["desync"][0]
    if rep["deny"]:
        return "STOPS (refused: %s)" % ", ".join("%04X %s" % (o, ops[o]["name"]) for o in sorted(rep["deny"]))
    if rep["unknown"]:
        return "STOPS (not in table: %s)" % ", ".join("%04X" % o for o in sorted(rep["unknown"]))
    if rep["global_writes"]:
        return "STOPS unless globals are allowed (writes global vars %s)" % sorted(rep["global_writes"])
    if rep["high_locals"]:
        return "STOPS (local variables above 33)"
    return "RUNS (every command is supported)"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--opcodes", action="store_true", help="print the corpus-wide opcode histogram")
    ap.add_argument("--json", help="write the report as JSON")
    ap.add_argument("--arity", help="operand table of the game's commands (tools/cleo_arity.py ELF OUT): commands not in the "
                    "hand-written table are decoded with it, as the game does at start-up")
    ap.add_argument("--list", action="store_true", help="print the decoded instructions (by offset)")
    ap.add_argument("--quiet", action="store_true", help="one line per file")
    a = ap.parse_args()
    ops = load_table()
    if a.arity:
        for line in open(a.arity):
            p = line.split()
            if not p or p[0].startswith("#"):
                continue
            i = int(p[0], 16)
            if i in ops:
                continue
            special = "special" in p[2:] or "error" in p[2:]
            ops[i] = {"name": "CMD_%04X" % i, "sig": "" if p[1] == "-" else p[1], "cls": "Special" if special else "Game",
                      "why": "reads its operands itself (a list or a jump)" if special else ""}
    files = []
    for p in a.paths:
        if os.path.isdir(p):
            for root, _d, fs in os.walk(p):
                files += [os.path.join(root, f) for f in fs if f.lower().endswith((".cs", ".csa", ".csi", ".cs3", ".cs4"))]
        else:
            files.append(p)
    files.sort()
    total = Counter()
    files_using = defaultdict(set)
    unknown = defaultdict(Counter)
    reps = []
    runs = 0
    for f in files:
        r = survey(f, ops)
        v = verdict(r, ops)
        runs += v.startswith("RUNS")
        reps.append((r, v))
        for o, c in r["ops"].items():
            total[o] += c
            files_using[o].add(f)
        for o, u in r["unknown"].items():
            unknown[o].update(u["operands"])
        print("%s: %s" % (f, v))
        if a.list:
            for off, o, name, args in sorted(r["listing"], key=lambda x: x[0]):
                print("   %05X  %04X %-36s %s" % (off, o, name, args if isinstance(args, str) else
                      " ".join("%s:%02X=%s" % (k, t, ("%.4g" % v) if isinstance(v, float) else v) for k, t, v in args)))
        if not a.quiet:
            print("   %d bytes, %d instructions, %d commands%s" % (r["bytes"], r["instructions"], len(r["ops"]),
                  (", %d decode problems (first: %s)" % (len(r["desync"]), r["desync"][0])) if r["desync"] else ""))
            if r["global_reads"]:
                print("   reads global vars (byte offsets): %s" % sorted(r["global_reads"], key=lambda v: (v is None, v or 0)))
    print("\n%d files, %d would run completely" % (len(files), runs))
    if a.opcodes:
        print("\nopcode  files  uses  class  name")
        for o, c in sorted(total.items(), key=lambda x: (-len(files_using[x[0]]), x[0])):
            info = ops.get(o)
            cls = info["cls"] if info else "?"
            name = info["name"] if info else "(not in table, operands guessed: %s)" % dict(unknown[o])
            print("%04X  %5d  %5d  %-5s  %s%s" % (o, len(files_using[o]), c, cls, name,
                  ("  -- " + info["why"]) if info and info["why"] and cls == "Deny" else ""))
    if a.json:
        out = []
        for r, v in reps:
            out.append({"file": r["file"], "verdict": v, "ops": {"%04X" % k: c for k, c in r["ops"].items()},
                        "unknown": {"%04X" % k: dict(u["operands"]) for k, u in r["unknown"].items()},
                        "global_writes": sorted(r["global_writes"]), "decode_problems": r["desync"][:20]})
        with open(a.json, "w") as f:
            json.dump(out, f, indent=1)


if __name__ == "__main__":
    main()
