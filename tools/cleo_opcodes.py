#!/usr/bin/env python3
"""Which CLEO commands do scripts need that this build does not have?  (walks the bytecode command by command)

    python3 tools/cleo_opcodes.py DIR_OR_FILE... --arity ARITY.txt --library sa.json [--json OUT] [--list]

For every script the walk starts at offset 0 and follows jumps, GOSUBs and CLEO calls (both branches of a condition),
decoding each command with its real operand count. Where the count comes from:
  1. the command table of this build (src/game/sa_cleo_opcodes.inc, then src/game/sa_cleo_plus_opcodes.inc);
  2. --arity: the operand table of the game's own commands (python3 -I tools/cleo_arity.py ELF OUT.txt);
  3. --library: the Sanny Builder Library `sa.json` (https://github.com/sannybuilder/library, sa/sa.json; the repository
     states no licence, so it is NOT kept in this repository: download it yourself). It supplies the names and operand
     counts of CLEO 4 / CLEO+ / other plug-in commands. Without it those commands are unknown and the walk stops there.
A command "is here" when the build table lists it with class Game or Host (or --arity knows it and the table does not
refuse it). Refused (class Deny) and unknown commands are "missing".

Output: per script the verdict (RUNS = every reachable command is here; STOPS AT ONCE = a missing command can be reached
before the script's first WAIT; STOPS LATER = it gets through its set-up and waits at least once before the first missing
command on every path), and the table of missing commands with the greedy order by scripts gained.
This is a static reading: a path that no run takes still counts. Files are only read.
"""
import argparse
import json
import os
import struct
import sys
from collections import Counter, defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cleo_survey as S  # noqa: E402  operand decoding, jumps, table parser (one copy)

SRC = os.path.join(HERE, "..", "src", "game")
TABLES = [os.path.join(SRC, "sa_cleo_opcodes.inc"), os.path.join(SRC, "sa_cleo_plus_opcodes.inc")]
EXT_ORDER = ["default", "CLEO", "CLEO+", "NewOpcodes"]


def load_library(path):
    """Sanny library -> {opcode: (name, signature, [other names])}"""
    d = json.load(open(path, encoding="utf-8"))
    exts = {e["name"]: e["commands"] for e in d["extensions"]}
    out = {}
    for name in EXT_ORDER + [n for n in exts if n not in EXT_ORDER]:
        for c in exts.get(name, []):
            try:
                op = int(c["id"], 16)
            except ValueError:
                continue
            params = c.get("input", []) + c.get("output", [])
            sig = ""
            for p in params:
                sig += "*" if p["type"] == "arguments" else "a"
            if "*" in sig and not sig.endswith("*"):
                sig = sig.replace("*", "a") + ""
            if op in out:
                if out[op][2] is not None and c["name"] not in out[op][2]:
                    out[op][2].append(c["name"] + ("" if name in ("default", "CLEO") else " [" + name + "]"))
                continue
            out[op] = [c["name"] + ("" if name in ("default", "CLEO", "CLEO+") else " [" + name + "]"), sig, [], name]
    return out


def find_elf():
    """the user's ELF: $SA_ELF, build/elf/ of this checkout, or of the main checkout (the worktree's git common dir)"""
    import subprocess
    c = [os.environ.get("SA_ELF", "")]
    root = os.path.join(HERE, "..")
    c.append(os.path.join(root, "build", "elf", "SLUS_209.46"))
    try:
        g = subprocess.run(["git", "-C", root, "rev-parse", "--git-common-dir"], capture_output=True, text=True).stdout.strip()
        if g:
            c.append(os.path.join(os.path.dirname(os.path.abspath(os.path.join(root, g))), "build", "elf", "SLUS_209.46"))
    except OSError:
        pass
    return next((x for x in c if x and os.path.isfile(x)), None)


def arity_lines(path):
    """the operand table of the game's commands: from a file (--arity) or computed from the ELF (tools/cleo_arity.py)"""
    if path:
        return open(path).read().splitlines()
    elf = find_elf()
    if not elf:
        print("*" * 78 + "\nWARNING: no --arity file and no game ELF (SA_ELF, build/elf/SLUS_209.46) found: the game's own commands\n"
              "0000-0A49 are NOT known to this tool, so almost every script looks like it stops. Do not quote these numbers.\n" + "*" * 78)
        return []
    import cleo_arity
    import elfio
    res = cleo_arity.analyse(elfio.elf_segments(elf, zero_bss=True), range(0, 0x0A4A))
    out = []
    for i, r in sorted(res.items()):
        if not r["unhandled"]:
            out.append("%04X %s%s" % (i, r["kinds"] or "-", "".join(" " + x for x in ("cond", "special") if r[x]) + (" error" if r["err"] else "")))
    print("(operand table of the game's commands computed from %s)" % elf)
    return out


def build_ops(arity, library):
    ops = {}
    for t in TABLES:
        if os.path.exists(t):
            ops.update(S.load_table(t))
    for o in ops.values():
        o["src"] = "table"
    if True:
        for line in arity_lines(arity):
            p = line.split()
            if not p or p[0].startswith("#"):
                continue
            i = int(p[0], 16)
            if i in ops:
                continue
            special = "special" in p[2:] or "error" in p[2:]
            ops[i] = {"name": "CMD_%04X" % i, "sig": "" if p[1] == "-" else p[1], "cls": "Special" if special else "Game",
                      "why": "", "src": "arity"}
    lib_only = {}
    for op, (name, sig, others, ext) in (library or {}).items():
        if op in ops:
            if ops[op]["src"] == "arity":
                ops[op]["name"] = name
            continue
        lib_only[op] = {"name": name, "sig": sig, "cls": "Missing", "why": ext, "src": "library", "others": others}
    return ops, lib_only


# run by the PC-memory shim (sa_cleo_memshim.cpp): "here", but only for the addresses its table knows (the script may still stop)
SHIM = {0x0A8C, 0x0A8D, 0x0A96, 0x0A97, 0x0A98, 0x0AEA, 0x0AEB, 0x0AEC, 0x0AE1, 0x0AE2, 0x0AE3,
        0x0A9F, 0x0AA4, 0x0AA5, 0x0AA7, 0x0AAA, 0x0AC6, 0x0AC7, 0x0AC8, 0x0AC9}  # the second line: sa_cleo_ptr.inc


# commands that need the PC game's memory layout or call PC code by address: refused on purpose (the script stops with one log line)
REFUSED = {0x0AA2, 0x0AA3, 0x0AA6, 0x0AA8}


def op_is_here(op, ops):
    o = ops.get(op)
    return bool(o) and (o["cls"] in ("Game", "Host") or op in SHIM)


def walk(path, ops, lib):
    """-> dict: reach (op -> sites), problems, first_wait_missing (set of ops reachable before any WAIT), all missing"""
    data = open(path, "rb").read()
    known = dict(lib)
    known.update(ops)  # the build's own table wins
    sites = defaultdict(list)  # op -> offsets
    listing = {}
    problems = []
    seen = set()
    work = [(0, False)]  # (offset, passed a WAIT on this path)
    pre_wait = set()  # offsets reachable without passing a WAIT
    visited_pre = set()
    nocount = {k: v for k, v in known.items() if v["cls"] != "Special"}
    while work:
        p, waited = work.pop()
        while 0 <= p < len(data) - 1:
            if p in seen and (waited or p in visited_pre):
                break
            seen.add(p)
            if not waited:
                visited_pre.add(p)
            op = struct.unpack_from("<H", data, p)[0] & 0x7FFF
            info = known.get(op)
            if info is None:
                problems.append("0x%X %04X: not in any table" % (p, op))
                sites[op].append(p)
                break
            n = None
            args = []
            if info["cls"] == "Special" and not info["sig"]:
                c, n = S.guess(data, p, nocount)
                if n is None:
                    problems.append("0x%X %04X: special, cannot skip" % (p, op))
                    break
            else:
                try:
                    n, args = S.decode(data, p, op, known)
                except S.Bad as e:
                    problems.append("0x%X %04X %s: %s" % (p, op, info["name"], e))
                    sites[op].append(p)
                    break
            sites[op].append(p)
            listing[p] = (op, args, n)
            if not waited:
                pre_wait.add(p)
            if op == 0x0001:
                waited = True
            if op in (0x0871, 0x0872):  # switch tables: 18 operands; default label and case labels are jump targets
                for i, (k, t, v) in enumerate(args):
                    if (op == 0x0871 and (i == 3 or (i >= 5 and i % 2 == 1))) or (op == 0x0872 and i % 2 == 1):
                        if v is not None and v != 0 and abs(v) < len(data):
                            work.append((S.target(v), waited))
            if op in S.JUMPS and args and args[0][2] is not None:
                work.append((S.target(args[0][2]), waited))
                if S.JUMPS[op] == "goto":
                    break
            if op in S.ENDS:
                break
            p += n
    return {"listing": listing, "data": data, "sites": sites, "problems": problems, "pre_wait": pre_wait, "known": known}


def script_report(path, ops, lib):
    w = walk(path, ops, lib)
    known = w["known"]
    missing = {}
    at_once = set()
    for op, offs in w["sites"].items():
        info = known.get(op)
        if info is not None and op_is_here(op, ops):
            continue
        missing[op] = len(offs)
        if any(o in w["pre_wait"] for o in offs):
            at_once.add(op)
    gw = set()
    return {"file": path, "missing": missing, "at_once": at_once, "problems": w["problems"], "instr": sum(len(v) for v in w["sites"].values()),
            "ops": {op: len(v) for op, v in w["sites"].items()}, "bytes": len(w["data"])}


def verdict(r):
    if not r["missing"]:
        return "RUNS"
    return "STOPS AT ONCE" if r["at_once"] else "STOPS LATER"


def name_of(op, ops, lib):
    for t in (ops, lib):
        if op in t:
            n = t[op]["name"]
            ot = t[op].get("others")
            return n + (" | " + " | ".join(ot) if ot else "")
    return "?"


def greedy(reps, skip=()):
    """order of commands by scripts gained: a script is gained when its last missing command is added"""
    left = [set(r["missing"]) for r in reps if r["missing"] and not (set(r["missing"]) & set(skip))]
    order = []
    got = 0
    cnt = Counter()
    for m in left:
        cnt.update(m)
    while left and cnt:
        done = set()
        gain = Counter()
        for m in left:
            if len(m) == 1:
                gain[next(iter(m))] += 1
        if gain:
            best = max(gain, key=lambda o: (gain[o], cnt[o], -o))
            g = gain[best]
        else:
            best = max(cnt, key=lambda o: (cnt[o], -o))
            g = 0
        order.append((best, g, cnt[best]))
        left = [m - {best} for m in left]
        left = [m for m in left if m]
        cnt = Counter()
        for m in left:
            cnt.update(m)
    return order


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--arity")
    ap.add_argument("--library")
    ap.add_argument("--json")
    ap.add_argument("--list", action="store_true", help="print the decoded commands of the FIRST file, missing ones marked")
    ap.add_argument("--quiet", action="store_true", help="no per-script lines")
    a = ap.parse_args()
    lib = load_library(a.library) if a.library else {}
    ops, lib_only = build_ops(a.arity, lib)
    for o in (0x0871, 0x0872):  # fixed 18 operands (Sanny Builder Library); the build's table lists them as "*"
        if o in ops:
            ops[o]["sig"] = "a" * 18
    files = []
    for p in a.paths:
        if os.path.isdir(p):
            for root, _d, fs in os.walk(p):
                files += [os.path.join(root, f) for f in fs if f.lower().endswith((".cs", ".csa", ".csi", ".cs3", ".cs4", ".cm"))]
        else:
            files.append(p)
    files.sort()
    if a.list:
        w = walk(files[0], ops, lib_only)
        for p in sorted(w["listing"]):
            op, args, n = w["listing"][p]
            nm = name_of(op, ops, lib_only).split(" | ")[0]
            print("%05X %04X %-34s %s%s" % (p, op, nm, " ".join("%02X:%s" % (t, ("%.4g" % v) if isinstance(v, float) else v) for k, t, v in args),
                  "" if op_is_here(op, ops) else "   <== MISSING"))
        return
    reps = [script_report(f, ops, lib_only) for f in files]
    counts = Counter(verdict(r) for r in reps)
    base = os.path.commonpath([os.path.dirname(f) for f in files]) if files else ""
    mods = defaultdict(list)
    for r in reps:
        rel = os.path.relpath(r["file"], base)
        parts = rel.split(os.sep)
        mods[parts[1] if len(parts) > 2 and parts[0] == "CLEO" else (parts[0] if len(parts) == 1 else "/".join(parts[:3]) if parts[0] != "CLEO" else parts[0])].append(r)
    print("\nby mod (the folder of the script; a mod runs completely when every one of its scripts does)")
    for m, rs in sorted(mods.items()):
        un = Counter()
        for r in rs:
            un.update(r["missing"].keys())
        print("%-40s %3d scripts: %d run, %d stop at once, %d stop later%s" % (m, len(rs), sum(not r["missing"] for r in rs),
              sum(verdict(r) == "STOPS AT ONCE" for r in rs), sum(verdict(r) == "STOPS LATER" for r in rs),
              ("; needs " + ", ".join("%04X %s" % (o, name_of(o, ops, lib_only).split(" | ")[0]) for o in sorted(un))) if len(rs) < 20 else "; (see the table)"))
    if not a.quiet:
        for r in reps:
            ms = ", ".join("%04X %s" % (o, name_of(o, ops, lib_only).split(" | ")[0]) for o in sorted(r["missing"]))
            print("%-14s %s%s" % (verdict(r), os.path.relpath(r["file"], base), ("  needs: " + ms) if ms else ""))
            for pr in r["problems"][:1]:
                print("               decode problem: %s" % pr)
    print("\n%d scripts: %s" % (len(reps), ", ".join("%d %s" % (v, k) for k, v in sorted(counts.items()))))
    nprob = sum(1 for r in reps if r["problems"])
    print("%d scripts with a decode problem (their path ends there)" % nprob)
    need = Counter()
    for r in reps:
        need.update(r["missing"].keys())
    order = greedy(reps, REFUSED)
    blocked = [r for r in reps if r["missing"] and set(r["missing"]) & REFUSED]
    print("%d scripts need at least one command that is refused on purpose (PC memory layout / native calls: %s)" % (
        len(blocked), ", ".join("%04X" % o for o in sorted(REFUSED & set(need)))))
    print("\nmissing commands that can be implemented, greedy order by scripts gained (scripts that need a refused command are left out; "
          "gain = scripts that would run completely once this and every earlier command exists)")
    print("%-5s %-5s %-34s %7s %6s  %s" % ("rank", "op", "name", "needing", "gain", "state in this build"))
    cum = 0
    for i, (op, g, n) in enumerate(order, 1):
        cum += g
        st = ops[op]["cls"] + (": " + ops[op]["why"] if ops.get(op) and ops[op]["why"] else "") if op in ops else "missing"
        print("%-5d %04X  %-34s %7d %6d  %s  (cum %d)" % (i, op, name_of(op, ops, lib_only).split(" | ")[0][:34], need[op], g, st, cum))
    if a.json:
        out = {"scripts": [{"file": os.path.relpath(r["file"], base), "verdict": verdict(r), "missing": {"%04X" % o: c for o, c in r["missing"].items()},
                            "at_once": ["%04X" % o for o in sorted(r["at_once"])], "problems": r["problems"][:3], "instr": r["instr"]} for r in reps],
               "order": [{"op": "%04X" % o, "name": name_of(o, ops, lib_only), "gain": g, "needing": need[o]} for o, g, n in order],
               "counts": dict(counts)}
        json.dump(out, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    main()
