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
PLUS_TABLE = os.path.join(HERE, "..", "src", "game", "sa_cleo_plus_opcodes.inc")  # CLEO+ / plug-in commands run by sa_cleo_plus.cpp

# operand data types of the SCM encoding: type byte -> bytes that follow
sys.path.insert(0, HERE)
from scm_convert import TYPE_LEN  # noqa: E402  operand type byte -> bytes that follow (one table, tools/scm_convert.py)
GLOBAL_TYPES = {2, 7, 0x0A, 0x0C, 0x10, 0x12}
LOCAL_TYPES = {3, 8, 0x0B, 0x0D, 0x11, 0x13}
OUT_KINDS = set("IFNCVJSwg")  # g: a global variable whose address the game keeps (it needs the same permission as a write)
CLEO_CPP = os.path.join(HERE, "..", "src", "game", "sa_cleo.cpp")
MEMSHIM_CPP = os.path.join(HERE, "..", "src", "game", "sa_cleo_memshim.cpp")


def load_table(path=TABLE):
    ops = {}
    rx = re.compile(r'^\s*CLEO_OP\(0x([0-9A-Fa-f]{4}),\s*"([^"]*)",\s*"([^"]*)",\s*(\w+)\)\s*(?://\s*(.*))?$')
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = rx.match(line)
            if m:
                ops[int(m.group(1), 16)] = {"name": m.group(2), "sig": m.group(3), "cls": m.group(4), "why": (m.group(5) or "").strip()}
    return ops


# the PC addresses sa_addr.h names in namespace pc (used by the memory layer's code-address rows)
PC_NAMED = {k: int(v, 16) for k, v in re.findall(r"\b(k\w+) = 0x([0-9A-Fa-f]+)u", open(os.path.join(HERE, "..", "src", "game", "sa_addr.h"),
            encoding="utf-8").read().split("namespace pc", 1)[1].split("}", 1)[0])}


def load_shim(cleo_cpp=CLEO_CPP, memshim_cpp=MEMSHIM_CPP):
    """What the PC memory layer does, read from its source: (the `Deny` commands it runs after all, the PC globals of its table
    [(address, bytes, may be written, lowest, highest value)])."""
    src = open(cleo_cpp, encoding="utf-8").read()
    body = re.search(r"bool shimOp\(uint16_t id\)\s*\{(.*?)return true;", src, re.S)
    ops = {int(x, 16) for x in re.findall(r"case 0x([0-9A-Fa-f]{4}):", body.group(1))} if body else set()
    src = open(memshim_cpp, encoding="utf-8").read()
    table = re.search(r"const Field kGlobals\[\] = \{\n(.*?)\n        \};", src, re.S)
    rows = []
    rx = re.compile(r'^\s*\{0x([0-9A-Fa-f]+)u, (\d+), ([^"]*), "[^"]*"(?:, (-?[\d.]+), (-?[\d.]+))?\},')
    for line in table.group(1).split("\n") if table else []:
        m = rx.match(line)
        if m:
            rows.append((int(m.group(1), 16), int(m.group(2)), "kWrite" in m.group(3), float(m.group(4) or 0), float(m.group(5) or 0),
                         "kIgnore" in m.group(3)))
    # numbers inside the PC code that a script reads to find a global (kCodeAddresses): 4-byte reads only
    code = re.search(r"const CodeAddress kCodeAddresses\[\] = \{\n(.*?)\n        \};", src, re.S)
    for line in code.group(1).split("\n") if code else []:
        m = re.match(r'^\s*\{(?:0x([0-9A-Fa-f]+)u|::gtasa::addr::pc::(\w+)),', line)
        if m:
            at = int(m.group(1), 16) if m.group(1) else PC_NAMED.get(m.group(2))
            if at is not None:
                rows.append((at, 4, False, 0.0, 0.0, False))
    if not ops or not rows:
        raise SystemExit("cleo_survey: the PC memory layer's table was not found in %s / %s" % (cleo_cpp, memshim_cpp))
    return ops, rows


SHIM_OPS, SHIM_GLOBALS = load_shim()
PC_CODE = (0x401000, 0x858000)  # src/game/sa_addr.h addr::pc::kCodeStart / kCodeEnd
IMMEDIATE = {1, 4, 5}
# START_CUTSCENE, GET_CUTSCENE_TIME, HAS_CUTSCENE_FINISHED: readable in the ELF, but not in a running game (the start-up analysis
# does not finish there; seen in `cleo log`, 2026-12-19), so the game stops a script at them
NOT_IN_GAME = {0x02E7, 0x02E8, 0x02E9}


def memory_fault(op, args):
    """why the memory layer refuses this 0A8C / 0A8D: None = it runs, "" = only known when the script runs (an address in a variable)"""
    addr, size = args[0], args[1]
    if addr[1] not in IMMEDIATE or size[1] not in IMMEDIATE:
        return ""
    at, n = addr[2] & 0xFFFFFFFF, size[2]
    row = next((g for g in SHIM_GLOBALS if at >= g[0] and at + n <= g[0] + g[1]), None)
    if row is None and op == 0x0A8C and PC_CODE[0] <= at and at + n <= PC_CODE[1]:
        return None  # a patch of the PC program's code: left out, the script goes on (sa_cleo_memshim.cpp write())
    if row is None:
        return "PC address 0x%X is not in the memory layer's table" % at
    if op == 0x0A8C and row[5]:
        return None  # a write the layer accepts and leaves out
    if op == 0x0A8C:
        if not row[2] or at != row[0] or n != row[1]:
            return "PC address 0x%X is read-only here" % at
        if args[2][1] in IMMEDIATE and not row[3] <= args[2][2] <= row[4]:
            return "value %d for PC address 0x%X is outside %g..%g" % (args[2][2], at, row[3], row[4])
    return None


class Bad(Exception):
    pass


def operand(data, p, kind):
    """-> (new p, type byte, value or None). kind 's' accepts text forms and the untyped 8-byte label."""
    if p >= len(data):
        raise Bad("past end")
    if kind == "r":  # 128 raw bytes, no type byte
        if p + 128 > len(data):
            raise Bad("past end")
        return p + 128, 0x0E, None
    t = data[p]
    if kind == "g" and t not in (2, 7):
        raise Bad("a global number variable is expected")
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


JUMPS = {0x0002: "goto", 0x004C: "cond", 0x004D: "cond", 0x0050: "call", 0x0AA0: "call", 0x0AB1: "call", 0x0E6F: "call"}
SWITCHES = {0x0871, 0x0872}  # every label of a switch table is a place the script can go
ENDS = {0x004E, 0x0A93, 0x0051, 0x0AB2, 0x0AA1}


def target(off):
    """jump operand -> file offset: negative = from the start of the script (CLEO), positive = file offset too (a .cs has no
    main.scm to jump into; Sanny Builder headers use positive offsets)"""
    return -off if off < 0 else off


def survey(path, ops):
    data = open(path, "rb").read()
    rep = {"listing": [], "file": path, "bytes": len(data), "ops": Counter(), "unknown": {}, "deny": Counter(), "global_writes": Counter(),
           "global_reads": Counter(), "high_locals": 0, "desync": [], "instructions": 0, "memory": Counter(), "memory_vars": 0}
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
                if ops[op]["cls"] == "Deny" and op not in SHIM_OPS:
                    rep["deny"][op] += 1
                if op in (0x0A8C, 0x0A8D):
                    fault = memory_fault(op, args)
                    if fault:
                        rep["memory"][fault] += 1
                    elif fault == "":
                        rep["memory_vars"] += 1
                for k, t, v in args:
                    if t in GLOBAL_TYPES:
                        (rep["global_writes"] if k in OUT_KINDS else rep["global_reads"])[v] += 1
                    if t == 3 and v is not None and v > (1023 if path.lower().endswith(".cm") else 33):  # a custom mission has 1024 (sa_cleo.cpp g_missionLocals)
                        rep["high_locals"] += 1
                # every jump label of the command is code that may run: switch tables (0871 / 0872), CLEO calls, scripts started
                # from a label (0E6F) ... (GET_LABEL_POINTER's label is data, not code)
                if op != 0x0AC6:
                    work.extend(target(v) for k, t, v in args if k == "l" and v is not None)
                if op in JUMPS and args and args[0][2] is not None:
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
    if rep["memory"]:
        return "STOPS (PC memory: %s)" % "; ".join(sorted(rep["memory"]))
    if rep["unknown"]:
        return "STOPS (not in table: %s)" % ", ".join("%04X" % o for o in sorted(rep["unknown"]))
    if rep["high_locals"]:
        return "STOPS (local variables above 33)"
    notes = ["every command is supported"]
    if rep["global_writes"]:  # allowed unless the player revoked it for the mod (docs/CLEO.md "Safety")
        notes.append("writes global vars %s, which the player can forbid per mod" % sorted(rep["global_writes"], key=lambda v: (v is None, v or 0)))
    if rep["memory_vars"]:
        notes.append("%d PC memory accesses whose address is only known when it runs" % rep["memory_vars"])
    return "RUNS (%s)" % "; ".join(notes)


def find_arity():
    """-> (path of an operand table, temp file to delete or None, reason when none). Without --arity the table is made from the
    game's ELF (build/elf, or SA_ELF) with tools/cleo_arity.py; with neither the survey has missing input."""
    import subprocess
    import tempfile
    elf = os.environ.get("SA_ELF") or ""
    if not elf:
        try:
            import recompile
            elf = recompile.ELF
        except Exception:
            elf = ""
    if not elf or not os.path.isfile(elf):
        return None, None, "no operand table (--arity FILE) and no game ELF to make one from (build/elf/SLUS_209.46 or SA_ELF)"
    fd, tmp = tempfile.mkstemp(prefix="cleo_arity_", suffix=".txt")
    os.close(fd)
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "cleo_arity.py"), elf, tmp], capture_output=True, text=True)
    if r.returncode != 0 or os.path.getsize(tmp) < 100:
        os.remove(tmp)
        return None, None, "tools/cleo_arity.py failed on %s: %s" % (elf, (r.stderr or r.stdout).strip()[-200:])
    return tmp, tmp, ""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--opcodes", action="store_true", help="print the corpus-wide opcode histogram")
    ap.add_argument("--json", help="write the report as JSON")
    ap.add_argument("--arity", help="operand table of the game's commands (tools/cleo_arity.py ELF OUT): commands not in the "
                    "hand-written table are decoded with it, as the game does at start-up")
    ap.add_argument("--hand-table-only", action="store_true", help="survey with the hand-written table only (no game's table): "
                    "every verdict and the totals are then marked INCOMPLETE")
    ap.add_argument("--list", action="store_true", help="print the decoded instructions (by offset)")
    ap.add_argument("--quiet", action="store_true", help="one line per file")
    a = ap.parse_args()
    ops = load_table()
    ops.update(load_table(PLUS_TABLE))
    temp = None
    incomplete = ""
    if not a.arity and not a.hand_table_only:
        a.arity, temp, why = find_arity()
        if not a.arity:
            print("INCOMPLETE: %s.\nNo verdicts and no totals are printed: a survey without the game's operand table calls "
                  "commands unknown, and the number it gives is wrong. Give --arity FILE, or --hand-table-only to see the "
                  "partial result, marked as such." % why)
            sys.exit(3)
    elif not a.arity:
        incomplete = " [INCOMPLETE: hand-written table only]"
    if a.arity:
        for line in open(a.arity):
            p = line.split()
            if not p or p[0].startswith("#"):
                continue
            i = int(p[0], 16)
            if i in ops:
                continue
            special = "special" in p[2:] or "error" in p[2:] or i in NOT_IN_GAME
            ops[i] = {"name": "CMD_%04X" % i, "sig": "" if p[1] == "-" else p[1], "cls": "Special" if special else "Game",
                      "why": "the game cannot read it at start-up" if i in NOT_IN_GAME else
                             "moves the instruction pointer itself (a list or a jump)" if special else ""}
    files = []
    for p in a.paths:
        if os.path.isdir(p):
            for root, _d, fs in os.walk(p):
                files += [os.path.join(root, f) for f in fs if f.lower().endswith((".cs", ".csa", ".csi", ".cs3", ".cs4", ".cm"))]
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
        print("%s: %s%s" % (f, v, incomplete))
        if a.list:
            for off, o, name, args in sorted(r["listing"], key=lambda x: x[0]):
                print("   %05X  %04X %-36s %s" % (off, o, name, args if isinstance(args, str) else
                      " ".join("%s:%02X=%s" % (k, t, ("%.4g" % v) if isinstance(v, float) else v) for k, t, v in args)))
        if not a.quiet:
            print("   %d bytes, %d instructions, %d commands%s" % (r["bytes"], r["instructions"], len(r["ops"]),
                  (", %d decode problems (first: %s)" % (len(r["desync"]), r["desync"][0])) if r["desync"] else ""))
            if r["global_reads"]:
                print("   reads global vars (byte offsets): %s" % sorted(r["global_reads"], key=lambda v: (v is None, v or 0)))
    if incomplete:
        print("\n%d files. INCOMPLETE: no totals (the game's operand table was not used; --arity FILE)" % len(files))
    else:
        print("\n%d files, %d would run completely" % (len(files), runs))
    if temp and os.path.exists(temp):
        os.remove(temp)
    if a.opcodes:
        print("\nopcode  files  uses  class  name")
        for o, c in sorted(total.items(), key=lambda x: (-len(files_using[x[0]]), x[0])):
            info = ops.get(o)
            cls = info["cls"] if info else "?"
            name = info["name"] if info else "(not in table, operands guessed: %s)" % dict(unknown[o])
            print("%04X  %5d  %5d  %-5s  %s%s" % (o, len(files_using[o]), c, cls, name,
                  ("  -- " + info["why"]) if info and info["why"] and cls == "Deny" and o not in SHIM_OPS else ""))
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
