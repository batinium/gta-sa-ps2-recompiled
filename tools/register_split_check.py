#!/usr/bin/env python3
"""Checks that two trees of generated EE code register the same functions, however register_functions.cpp is split.

    python3 tools/register_split_check.py DIR_A DIR_B    (each: generated-sa/ee, or the folder above it)
    python3 tools/register_split_check.py DIR            one tree: its parts and its entry point

The table's lines (`g_ps2RecompiledFunctionTable[slot] = function;`) of all register_functions*.cpp are compared in order,
with the table's base, end and size; every fn_*.cpp, the headers and the others must be identical byte for byte. For one
tree it checks that the main file calls every part once and that no slot is registered twice. Exit 0 when all hold."""
import hashlib
import os
import re
import sys

LINE = re.compile(r"g_ps2RecompiledFunctionTable\[(\d+)\]\s*=\s*(\w+);|^\s*\{(\d+)u, (\w+)\},", re.M)
HEAD = re.compile(r"g_ps2RecompiledFunctionTable(Base|End|SlotCount)\s*=\s*(\w+);")


def ee_dir(path):
    return os.path.join(path, "ee") if os.path.isdir(os.path.join(path, "ee")) else path


def is_register(name):
    return name == "register_functions.cpp" or re.fullmatch(r"register_functions_part\d+\.cpp", name) is not None


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def table(d):
    names = sorted(n for n in os.listdir(d) if is_register(n))
    entries, head, calls, defined = [], {}, [], []
    for n in names:
        text = read(os.path.join(d, n))
        entries += [(int(m.group(1) or m.group(3)), m.group(2) or m.group(4)) for m in LINE.finditer(text)]
        head.update({m.group(1): m.group(2) for m in HEAD.finditer(text)})
        calls += re.findall(r"^\s+(ps2RegisterFunctionsPart\d+)\(\);", text, re.M)
        defined += re.findall(r"^void (ps2RegisterFunctionsPart\d+)\(\) \{", text, re.M)
    return names, entries, head, calls, defined


def others(d):
    out = {}
    for n in os.listdir(d):
        if not is_register(n):
            with open(os.path.join(d, n), "rb") as f:
                out[n] = hashlib.sha1(f.read()).hexdigest()
    return out


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    a = ee_dir(sys.argv[1])
    na, ea, ha, ca, da = table(a)
    ok = True
    print("%s: %d register files, %d registered slots, %d distinct slots, table %s" %
          (a, len(na), len(ea), len({s for s, _ in ea}), ha))
    if len({s for s, _ in ea}) != len(ea):
        print("FAIL: a slot is registered twice")
        ok = False
    if sorted(ca) != sorted(da):
        print("FAIL: the parts called %s are not the parts defined %s" % (ca, da))
        ok = False
    if len(sys.argv) == 3:
        b = ee_dir(sys.argv[2])
        nb, eb, hb, cb, db = table(b)
        print("%s: %d register files, %d registered slots, %d distinct slots, table %s" %
              (b, len(nb), len(eb), len({s for s, _ in eb}), hb))
        if ea != eb:
            print("FAIL: the registered (slot, function) lists differ (%d vs %d)" % (len(ea), len(eb)))
            ok = False
        if ha != hb:
            print("FAIL: the table's base / end / size differ")
            ok = False
        oa, ob = others(a), others(b)
        diff = sorted(n for n in set(oa) | set(ob) if oa.get(n) != ob.get(n))
        if diff:
            print("FAIL: %d other files differ or are missing on one side, e.g. %s" % (len(diff), diff[:5]))
            ok = False
        else:
            print("the other %d files are identical" % len(oa))
    print("OK" if ok else "FAILED")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
