#!/usr/bin/env python3
"""What is at this guest address? (or: where is this guest function / global?)

    python3 tools/guestfn.py 0x264040          function start? name, generated file, callers / callees, host hooks
    python3 tools/guestfn.py 0x007095D0        a global: names + sources + status, relocated-table membership
    python3 tools/guestfn.py FindPlayerPed     by name (case-insensitive substring of any known name)
    python3 tools/guestfn.py 0x264040 --callers 50 --json

Every line names its source (tools/guestdb.py lists them). What no source knows is printed as "unknown", never guessed.
Run it BEFORE writing a guest address into code: a known wrong value (guestdb KNOWN_WRONG), or the original base of a
table this build relocates, is flagged WRONG / STALE with the value to use instead.
"""
import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import guestdb as db  # noqa: E402


def parse_addr(s):
    s = s.strip().rstrip("uU")
    if re.fullmatch(r"0[xX][0-9A-Fa-f]+", s):
        return int(s, 16)
    if re.fullmatch(r"(fn_|func_)[0-9A-Fa-f]+", s):
        return int(s.split("_", 1)[1], 16)
    if re.fullmatch(r"[0-9A-Fa-f]{6,8}", s) and re.search(r"[0-9]", s):
        return int(s, 16)
    return None


def fn_label(addr, root):
    names = sorted({s["name"] for s in db.symbols(root) if s["addr"] == addr and not s.get("const")})
    return ("%s (%s)" % (db.hexa(addr), ", ".join(names[:2]))) if names else db.hexa(addr)


def describe(addr, root, ncallers=20, as_json=False):
    r = {"addr": db.hexa(addr), "lines": []}
    out = r["lines"]

    def say(s=""):
        out.append(s)

    w = db.wrong(addr, "addr")
    if w:
        say("!! WRONG for this game: " + w)
    fs = db.functions(root)
    lo = fs[0][0] if fs else None
    hi = fs[-1][1] if fs else None
    f = db.containing_function(addr, root)
    if f and f[0] == addr:
        say("function start: yes (%s .. %s, %d bytes; game/sa/functions.csv)" % (db.hexa(f[0]), db.hexa(f[1]), f[1] - f[0]))
        r["function"] = {"start": db.hexa(f[0]), "end": db.hexa(f[1])}
    elif f:
        say("function start: NO, inside %s at +0x%X (%s .. %s; game/sa/functions.csv)" % (f[2], addr - f[0], db.hexa(f[0]),
                                                                                         db.hexa(f[1])))
        r["function"] = {"start": db.hexa(f[0]), "end": db.hexa(f[1]), "inside": True}
    elif lo is not None and lo <= addr < hi:
        say("function start: no function of the map covers it (a gap in game/sa/functions.csv: data or padding)")
    else:
        where = "unknown region"
        if hi is not None and hi <= addr < db.ELF_END:
            where = "past the code: .data / .bss of the ELF (ends at 0x%08X)" % db.ELF_END
        elif db.ELF_END <= addr < db.GUEST_HI:
            where = "past the ELF's .bss: heap (newlib malloc) or an overlay (0x88xxxx overlays live here)"
        elif db.RELOC_BLOCK[0] <= addr < db.RELOC_BLOCK[1]:
            where = "the build's relocated-table block (sa_wideids.h)"
        elif 0x70000000 <= addr < 0x70004000:
            where = "scratchpad RAM"
        say("function start: not code (%s)" % where)

    # names
    syms = [s for s in db.symbols(root) if s["addr"] == addr]
    target = f[0] if f and f[0] != addr else None
    if syms:
        say("names:")
        seen = set()
        for s in sorted(syms, key=lambda s: (s.get("const", False), s["source"])):
            key = (s["name"], s["source"])
            if key in seen:
                continue
            seen.add(key)
            extra = (" = " + ", ".join(s["syms"])) if s.get("syms") else ""
            note = ("  -- " + s["note"]) if s.get("note") and not s.get("syms") else ""
            say("  %s%s  [%s] %s%s" % (s["name"], extra, s["status"], s["source"], note[:150]))
        r["names"] = [{k: v for k, v in s.items() if k in ("name", "status", "source", "note", "syms")} for s in syms]
    else:
        say("names: unknown (no source names %s)" % db.hexa(addr))
    if target:
        tn = [s for s in db.symbols(root) if s["addr"] == target and not s.get("const")]
        say("containing function's name: %s" % (", ".join(sorted({s["name"] for s in tn})) if tn else "unknown"))

    # relocated tables
    t = db.table_of(addr, root)
    if t:
        name, tab, off, use = t
        say("!! STALE in the default build: inside the ORIGINAL range of relocated table '%s' (%s, +0x%X of %s..%s). The "
            "recompiled code reads the relocated copy: use %s (+0x%X), never this address" %
            (name, tab[4][:80], off, db.hexa(tab[0]), db.hexa(tab[0] + tab[1]), use, off))
        r["relocated_table"] = {"table": name, "offset": off, "use": use}
    nt = db.relocated_new(addr, root)
    if nt:
        say("relocated block: the new base of table '%s' (generated-sa/relocate_tables.json)" % nt[0])
    pcs = [(k, v[addr]) for k, v in db.reloc(root)["pcs"].items() if addr in v]
    for k, v in pcs:
        say("relocate_tables.py patches this PC: %s (%s)" % (k, v))
    w_ids = [k for k, v in db.wideids(root).items() if v == addr]
    if w_ids:
        say("sa_wideids.h: " + ", ".join("wideids::" + k for k in w_ids))

    # generated code
    is_fn = f is not None and f[0] == addr
    gen = db.generated_dir(root)
    if is_fn or (f is None and gen):
        p = db.generated_file(addr, root)
        if p:
            say("generated file: %s" % os.path.relpath(p, db.main_checkout(root)))
        elif gen is None:
            say("generated file: unknown (no generated-sa/ here or in the main checkout)")
        elif is_fn:
            say("generated file: none named fn_%08X_* (stubbed / replaced in game/sa/sa.toml?)" % addr)
    cg = db.callgraph(root) if (is_fn or f is None) else None
    if cg:
        key = "%X" % addr
        ovl = cg.get("overlay_fns", {}).get(key)
        if ovl:
            say("overlay function in: %s" % ", ".join(sorted(set(ovl))))
        callees = cg["callees"].get(key, [])
        callers = cg["callers"].get(key, [])
        if is_fn or ovl or callers:
            uniq = []
            for c in callees:
                if c[0] not in [u[0] for u in uniq]:
                    uniq.append(c)
            say("callees (%d): %s" % (len(uniq), ", ".join(fn_label(c[0], root) + (" [tail]" if c[2] == "j" else "")
                                                           for c in uniq[:ncallers]) + (" ..." if len(uniq) > ncallers else "")
                                       if uniq else "none (leaf, or only indirect jalr calls)"))
            cf = sorted({c[0] for c in callers})
            say("callers (%d sites in %d functions): %s" % (len(callers), len(cf), ", ".join(fn_label(c, root) for c in cf[:ncallers])
                                                             + (" ..." if len(cf) > ncallers else "") if cf else
                                                             "none direct (called through a pointer / vtable, or unused)"))
            r["callers"] = [db.hexa(c) for c in cf]
            r["callees"] = [db.hexa(c[0]) for c in uniq]
    elif is_fn:
        say("callers / callees: unknown (no generated-sa/ to read)")

    # host hooks
    hk = [h for h in db.hooks(root) if h[0] == addr]
    if hk:
        say("host hooks:")
        for v, call, arg, where, line in hk:
            say("  %s(%s)  %s" % (call, arg, where))
        r["hooks"] = [h[3] for h in hk]
    elif is_fn:
        say("host hooks: none (no replaceFunction / lookupFunction / registerFunction names it in src/)")
    m, total = db.mentions(addr, root)
    if m:
        say("written as a literal in %d place(s)%s:" % (total, "" if total <= len(m) else " (first %d)" % len(m)))
        for x in m:
            say("  " + x)
    return r


def by_name(q, root, as_json):
    ql = q.lower()
    hits = [s for s in db.symbols(root) if ql in s["name"].lower() or any(ql in x.lower() for x in s.get("syms", []))]
    if not hits:
        print("unknown: no source names anything like %r (try a shorter part, or tools/find_helper.py %s)" % (q, q))
        return 1
    by = {}
    for s in hits:
        by.setdefault(s["addr"], []).append(s)
    if as_json:
        print(json.dumps({db.hexa(a): [{k: v for k, v in s.items() if k in ("name", "status", "source", "syms")} for s in v]
                          for a, v in sorted(by.items())}, indent=1))
        return 0
    for a, v in sorted(by.items()):
        f = db.containing_function(a, root)
        kind = "function" if f and f[0] == a else ("inside " + f[2] if f else "data")
        w = db.wrong(a, "addr")
        print("%s  %s%s" % (db.hexa(a), kind, ("  !! WRONG: " + w) if w else ""))
        for s in v[:6]:
            extra = (" = " + ", ".join(s["syms"])) if s.get("syms") else ""
            print("    %s%s  [%s] %s" % (s["name"], extra, s["status"], s["source"]))
        if len(v) > 6:
            print("    +%d more" % (len(v) - 6))
    vals = {}
    for a, v in by.items():
        for s in v:
            for n in [s["name"]] + s.get("syms", []):
                if ql in n.lower():
                    vals.setdefault(n, set()).add(a)
    clash = {n: a for n, a in vals.items() if len(a) > 1}
    for n, a in sorted(clash.items()):
        print("!! %s is given %d different addresses: %s" % (n, len(a), ", ".join(db.hexa(x) for x in sorted(a))))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", help="0xADDR, fn_XXXXXXXX, or a name")
    ap.add_argument("--callers", type=int, default=20, help="list at most N callers / callees")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--rebuild-callgraph", action="store_true")
    a = ap.parse_args()
    root = db.ROOT
    if a.rebuild_callgraph:
        db.callgraph(root, rebuild=True)
    addr = parse_addr(a.what)
    if addr is None:
        return by_name(a.what, root, a.json)
    r = describe(addr, root, a.callers)
    if a.json:
        r.pop("lines")
        print(json.dumps(r, indent=1))
    else:
        print(db.hexa(addr))
        for line in r["lines"]:
            print("  " + line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
