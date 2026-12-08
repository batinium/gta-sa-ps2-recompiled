#!/usr/bin/env python3
"""Facts about the PS2 guest (SLUS_209.46 v1.03) gathered from the project's own data, for tools/guestfn.py and
tools/guestfield.py. Nothing here guesses: every fact carries its source, and a missing fact is reported as unknown.

Sources (each used when present; the gitignored ones are also looked up in the main checkout of a worktree):
  game/sa/functions.csv            function starts / ends (the recompiler's function map, committed)
  game/sa/sa.toml, overrides.toml  library names (`name@0xADDR` stubs)
  generated-sa/ee, overlays        generated files, call graph (jal / j func_X), cached in build/cache/
  tools/relocate_tables.py         relocated tables (TABLES) and the exact PCs it patches (+ the names in its comments)
  src/game/sa_wideids.h            where this build keeps the relocated tables (wideids::k*)
  src/**                           constants (kFn* / k* = 0x00......, with their comments), hook registrations
                                   (replaceFunction / lookupFunction / registerFunction), literal mentions
  src/game/sa_cleo_memshim.cpp     the verified PC <-> console tables (globals, CEntity, CPed, CVehicle)
  internal/research/*.md           address / field tables with a status column (gitignored, private)
  KNOWN_WRONG below                values that are WRONG for this game (or PC offsets), with the right one
"""
import csv
import functools
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codeindex as ci  # noqa: E402
import sa_paths  # noqa: E402  main_checkout

ROOT = ci.ROOT
GUEST_LO, GUEST_HI = 0x00100000, 0x02000000  # code + data + heap the game uses below the relocated block
RELOC_BLOCK = (0x09000000, 0x0A000000)        # the build's relocated tables (sa_wideids.h kBlockBase ...)
ELF_END = 0x008A5100                          # _end (game/sa/overrides.toml): .bss ends here, the heap starts

# Values that look plausible and are WRONG in this game. (value, kind, struct) -> why + the right one.
# kind 'addr' = a guest address, 'off' = a struct offset in `struct`.
KNOWN_WRONG = {
    # (The VCS fork's rig.cpp addresses and ped + 0x480 / veh + 0x140 offsets were listed here; the code that held them
    # was removed 2026-11-29, VCSREMOVE: nothing in the tree can copy them any more.)
    (0x00501610, "addr", ""): "NOT CVehicle::Teleport (research SA_TRAINER_ADDRESSES.md: crashes the game thread). Move a vehicle as the trainer does: CWorld::Remove 0x0027DF60, matrix +0x30, CWorld::Add 0x0027DEA0",
    (0x02000000, "addr", ""): "32 MB is NOT the guest RAM size here: use PS2_RAM_SIZE (256 MB of address space; the heap and the relocated tables live above 32 MB)",
}
STRUCT_ALIASES = {
    "ped": "CPed", "cped": "CPed", "player": "CPed", "cj": "CPed",
    "veh": "CVehicle", "vehicle": "CVehicle", "car": "CVehicle", "cvehicle": "CVehicle", "cautomobile": "CVehicle",
    "ent": "CEntity", "entity": "CEntity", "centity": "CEntity", "placeable": "CEntity", "cplaceable": "CEntity",
    "phys": "CPhysical", "physical": "CPhysical", "cphysical": "CPhysical",
    "obj": "CObject", "object": "CObject", "cobject": "CObject",
    "weapon": "CWeapon", "cweapon": "CWeapon", "wanted": "CWanted", "cwanted": "CWanted",
    "cam": "CCamera", "camera": "CCamera", "ccamera": "CCamera",
    "pool": "CPool", "cpool": "CPool", "script": "CRunningScript", "crunningscript": "CRunningScript",
    "playerinfo": "CPlayerInfo", "cplayerinfo": "CPlayerInfo", "matrix": "CMatrix", "cmatrix": "CMatrix",
    "modelinfo": "CBaseModelInfo", "cbasemodelinfo": "CBaseModelInfo", "cvehiclemodelinfo": "CVehicleModelInfo",
    "colmodel": "CColModel", "ccolmodel": "CColModel",
}
# constant-name prefix -> struct (kPedHealth -> CPed "Health")
CONST_PREFIX = [("kPed", "CPed"), ("kVeh", "CVehicle"), ("kCar", "CVehicle"), ("kEnt", "CEntity"), ("kPhys", "CPhysical"),
                ("kObj", "CObject"), ("kWeapon", "CWeapon"), ("kWanted", "CWanted"), ("kCam", "CCamera"),
                ("kScript", "CRunningScript"), ("kPInfo", "CPlayerInfo"), ("kPlayerInfo", "CPlayerInfo"),
                ("kModelInfo", "CBaseModelInfo"), ("kMi", "CBaseModelInfo")]
# which struct's fields a struct also has (an offset in CEntity is valid in CPed)
STRUCT_BASES = {"CPed": ["CPhysical", "CEntity"], "CVehicle": ["CPhysical", "CEntity"], "CObject": ["CPhysical", "CEntity"],
                "CPhysical": ["CEntity"]}


main_checkout = sa_paths.main_checkout  # a worktree's main checkout (internal/, generated-sa/), or root


def find_dir(rel, root=ROOT):
    for base in (root, main_checkout(root)):
        p = os.path.join(base, rel)
        if os.path.isdir(p):
            return p
    return None


_read = ci.text_or_empty  # a source file's text, "" when unreadable


def hexa(v):
    return "0x%08X" % v


# ---- the function map -----------------------------------------------------------------------------------------------
@functools.lru_cache(None)
def functions(root=ROOT):
    """Sorted [(start, end, name)] from game/sa/functions.csv."""
    out = []
    p = os.path.join(root, "game", "sa", "functions.csv")
    try:
        with open(p, newline="") as f:
            for row in csv.DictReader(f):
                try:
                    out.append((int(row["Start"], 16), int(row["End"], 16), row["Name"]))
                except (KeyError, ValueError):
                    continue
    except OSError:
        pass
    out.sort()
    return out


def containing_function(addr, root=ROOT):
    import bisect
    fs = functions(root)
    i = bisect.bisect_right(fs, (addr, 0xFFFFFFFF, "")) - 1
    if i >= 0 and fs[i][0] <= addr < fs[i][1]:
        return fs[i]
    return None


# ---- names ----------------------------------------------------------------------------------------------------------
SYM_RX = re.compile(r"\b((?:C[A-Z]\w*|[A-Z]\w*)::~?\w+(?:\[\d+\])?(?:\.\w+)?(?:::\w+)?)")


@functools.lru_cache(None)
def symbols(root=ROOT):
    """[{addr, name, source, status, note}] from every source that names an address. Several entries per address are fine."""
    out = []
    # 1. toml stubs
    for rel in ("game/sa/sa.toml", "game/sa/overrides.toml"):
        for n, line in enumerate(_read(os.path.join(root, rel)).split("\n"), 1):
            for m in re.finditer(r'"(\w+)@0x([0-9A-Fa-f]+)"', line):
                c = line.split("#", 1)[1].strip() if "#" in line else ""
                out.append({"addr": int(m.group(2), 16), "name": m.group(1), "source": "%s:%d" % (rel, n),
                            "status": "library symbol", "note": c})
    # 2. constants in src (and the symbols their comments name)
    idx = ci.load(root)
    for rel, d in idx.items():
        if not rel.startswith("src/"):
            continue
        for c in d["consts"]:
            v = c.get("value")
            if v is None or not (GUEST_LO <= v < GUEST_HI or 0x70000000 <= v < 0x70004000):
                continue
            note = c.get("comment") or ""
            names = SYM_RX.findall(note)
            if rel == "src/game/sa_wideids.h" and (c["scope"] == "#define" or c["value_text"].startswith("SA_")):
                note = "build-time value; this number is only the fallback (the ORIGINAL address) for a build without the relocation"
                names = []
            out.append({"addr": v, "name": c["name"], "source": "%s:%d" % (rel, c["line"]), "status": "constant in src",
                        "note": note[:160], "syms": names, "const": True})
    # 3. the memshim's verified PC -> console globals
    out += [dict(s, source=s["source"]) for s in memshim_globals(root)]
    # 4. relocate_tables.py: patched PCs with a name in the comment -> the containing function's name
    rt = os.path.join(root, "tools", "relocate_tables.py")
    for n, line in enumerate(_read(rt).split("\n"), 1):
        m = re.match(r"\s*0x([0-9A-Fa-f]{5,8})\s*[:,].*?#\s*(.+)$", line)
        if m:
            names = SYM_RX.findall(m.group(2))
            if names:
                pc = int(m.group(1), 16)
                f = containing_function(pc, root)
                if f:
                    out.append({"addr": f[0], "name": names[0], "source": "tools/relocate_tables.py:%d" % n,
                                "status": "inferred (a patched PC 0x%X in it is commented with this name)" % pc,
                                "note": m.group(2).strip()[:160]})
    # 5. research docs (private)
    out += research_symbols(root)
    return out


@functools.lru_cache(None)
def research_files(root=ROOT):
    d = find_dir(os.path.join("internal", "research"), root)
    if not d:
        return []
    return [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith(".md")]


STATUS_RX = re.compile(r"\*\*([A-Z]{3,}[A-Z \-/()]*?)(?:\*\*|:)|\b(CONFIRMED|VERIFIED|UNVERIFIED|PLAUSIBLE|MISMATCH|WRONG|LIKELY|INFERRED)\b")


def _status_of(cells):
    for c in cells:
        m = STATUS_RX.search(c)
        if m:
            return (m.group(1) or m.group(2)).strip()
    return "status not stated"


@functools.lru_cache(None)
def research_symbols(root=ROOT):
    out = []
    for path in research_files(root):
        rel = "internal/research/" + os.path.basename(path)
        for n, line in enumerate(_read(path).split("\n"), 1):
            if not line.startswith("|") or "---" in line[:6]:
                continue
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            if len(cells) < 2:
                continue
            name_cell = cells[0]
            names = re.findall(r"`([^`]+)`", name_cell) or [name_cell]
            name = names[0].strip()
            if not name or name.lower() in ("symbol / target", "field", "item", "variable / function"):
                continue
            # the address: the first 0x00XXXXXX / 0xXXXXXX value of 6+ digits in the row's first three cells
            for cell in cells[1:3] + [cells[0]]:
                m = re.search(r"\b0x(00[0-9A-Fa-f]{6}|[0-9A-Fa-f]{6})\b", cell)
                if m and "+" not in cell.split(m.group(0))[0][-4:]:
                    v = int(m.group(1), 16)
                    if GUEST_LO <= v < GUEST_HI:
                        out.append({"addr": v, "name": name, "source": "%s:%d" % (rel, n), "status": _status_of(cells),
                                    "note": re.sub(r"\s+", " ", " | ".join(cells[1:]))[:200]})
                    break
    return out


@functools.lru_cache(None)
def memshim(root=ROOT):
    """{group: [{pc, size, ps2, verified, write, float, name, line}]} from src/game/sa_cleo_memshim.cpp."""
    rel = "src/game/sa_cleo_memshim.cpp"
    text = _read(os.path.join(root, rel))
    groups = {}
    cur = None
    idx = ci.load(root)
    consts = {c["name"]: c.get("value") for c in idx.get(rel, {}).get("consts", [])}
    for n, line in enumerate(text.split("\n"), 1):
        m = re.search(r"const Field (k\w+)\[\]", line)
        if m:
            cur = m.group(1)
            groups[cur] = []
            continue
        if cur and line.strip().startswith("};"):
            cur = None
            continue
        if cur:
            m = re.match(r'\s*\{\s*(0x[0-9A-Fa-f]+)u?\s*,\s*(\d+)\s*,\s*(\w+)\s*,\s*([^,]+?)\s*,\s*"([^"]+)"', line)
            if m:
                ps2 = m.group(3)
                ps2v = int(ps2.rstrip("uU"), 16) if ps2.lower().startswith("0x") else consts.get(ps2)
                fl = m.group(4)
                groups[cur].append({"pc": int(m.group(1), 16), "size": int(m.group(2)), "ps2": ps2v, "name": m.group(5),
                                    "verified": "kVerified" in fl, "write": "kWrite" in fl, "float": "kFloat" in fl,
                                    "source": "%s:%d" % (rel, n)})
    return groups


def memshim_globals(root=ROOT):
    out = []
    for f in memshim(root).get("kGlobals", []):
        if f["ps2"] is None:
            continue
        out.append({"addr": f["ps2"], "name": f["name"], "source": f["source"],
                    "status": "VERIFIED in this project" if f["verified"] else "inferred",
                    "note": "PC address 0x%X; %d bytes" % (f["pc"], f["size"]), "pc": f["pc"]})
    return out


# ---- relocated tables -----------------------------------------------------------------------------------------------
@functools.lru_cache(None)
def reloc(root=ROOT):
    """{'tables': {name: (old, size, new_default, align, comment)}, 'pcs': {set name: {pc: comment}}, 'json': {...}}"""
    rt_path = os.path.join(root, "tools", "relocate_tables.py")
    out = {"tables": {}, "pcs": {}, "json": None}
    try:
        import importlib.util
        spec = importlib.util.spec_from_file_location("_relocate_tables_db", rt_path)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
    except Exception:
        mod = None
    src = _read(rt_path)
    comments = {}
    for line in src.split("\n"):
        m = re.match(r'\s*"(\w+)":\s*\(0x[0-9A-Fa-f]+.*?#\s*(.+)$', line)
        if m:
            comments[m.group(1)] = m.group(2).strip()
    if mod is not None:
        for name, t in getattr(mod, "TABLES", {}).items():
            out["tables"][name] = (t[0], t[1], t[2], t[3], comments.get(name, ""))
        for attr in dir(mod):
            if attr.endswith(("_PCS", "_ADDRS")):
                v = getattr(mod, attr)
                if isinstance(v, dict):
                    out["pcs"][attr] = {k: "" for k in v}
                elif isinstance(v, (set, frozenset, list, tuple)):
                    out["pcs"][attr] = {k: "" for k in v if isinstance(k, int)}
    for n, line in enumerate(src.split("\n"), 1):
        m = re.match(r"\s*0x([0-9A-Fa-f]{5,8})\s*[:,].*?(?:#\s*(.+))?$", line)
        if m:
            pc = int(m.group(1), 16)
            for s in out["pcs"].values():
                if pc in s:
                    s[pc] = ("tools/relocate_tables.py:%d " % n) + (m.group(2) or "").strip()
    gen = find_dir("generated-sa", root)
    if gen and os.path.exists(os.path.join(gen, "relocate_tables.json")):
        try:
            out["json"] = json.loads(_read(os.path.join(gen, "relocate_tables.json")))
        except ValueError:
            pass
    return out


@functools.lru_cache(None)
def wideids(root=ROOT):
    """{name: value} of the constants in src/game/sa_wideids.h (values resolved where they are literals)."""
    rel = "src/game/sa_wideids.h"
    idx = ci.load(root)
    return {c["name"]: c.get("value") for c in idx.get(rel, {}).get("consts", [])}


def table_of(addr, root=ROOT):
    """(name, table tuple, index offset, wideids name) when addr is inside a relocated table's ORIGINAL range."""
    w = wideids(root)
    for name, t in reloc(root)["tables"].items():
        old, size = t[0], t[1]
        if old <= addr < old + size:
            orig = next((k for k, v in w.items() if k.startswith("kOriginal") and v == old), None)
            use = ("wideids::" + orig.replace("kOriginal", "k", 1)) if orig else "wideids (sa_wideids.h)"
            j = reloc(root)["json"] or {}
            new = j.get("tables", {}).get(name, {}).get("new_base")
            if new:
                use += " = %s in the current generated-sa/ (relocate_tables.json)" % hexa(new)
            return name, t, addr - old, use
    return None


def relocated_new(addr, root=ROOT):
    j = reloc(root)["json"]
    if not j:
        return None
    for name, t in j.get("tables", {}).items():
        new = t.get("new_base")
        if new and new <= addr < new + 0x10000 and RELOC_BLOCK[0] <= new < RELOC_BLOCK[1]:
            return name, t
    return None


# ---- generated code + call graph ------------------------------------------------------------------------------------
def generated_dir(root=ROOT):
    return find_dir("generated-sa", root)


def generated_file(addr, root=ROOT):
    g = generated_dir(root)
    if not g:
        return None
    p = os.path.join(g, "ee", "fn_%08X_0x%x.cpp" % (addr, addr))
    return p if os.path.exists(p) else None


_JAL = re.compile(r"//\s*0x([0-9a-f]+):\s*0x[0-9a-f]+\s+(jal|j)\s+func_([0-9A-F]+)")
_FUNC = re.compile(r"^// Function: fn_([0-9A-F]{8})", re.M)


def callgraph(root=ROOT, rebuild=False):
    """{'callees': {fn: [[callee, pc, kind]]}, 'callers': {callee: [[fn, pc]]}, 'overlay_fns': {addr: [file]}} or None."""
    g = generated_dir(root)
    if not g:
        return None
    stamp = os.path.join(g, "recompile_stamp.json")
    ee = os.path.join(g, "ee")
    key = "%s|%s|%s" % (g, os.path.getmtime(stamp) if os.path.exists(stamp) else 0,
                        os.path.getmtime(ee) if os.path.isdir(ee) else 0)
    cpath = os.path.join(root, "build", "cache", "callgraph.json")
    if not rebuild and os.path.exists(cpath):
        try:
            data = json.loads(_read(cpath))
            if data.get("key") == key:
                return data
        except ValueError:
            pass
    callees, callers, ovl = {}, {}, {}

    def scan(text, default_fn, fname):
        # a file may hold several functions (overlays): split on "// Function:"
        marks = [(m.start(), int(m.group(1), 16)) for m in _FUNC.finditer(text)] or [(0, default_fn)]
        for i, (pos, fn) in enumerate(marks):
            end = marks[i + 1][0] if i + 1 < len(marks) else len(text)
            if fname:
                ovl.setdefault("%X" % fn, []).append(fname)
            lst = callees.setdefault("%X" % fn, [])
            for m in _JAL.finditer(text, pos, end):
                tgt = int(m.group(3), 16)
                if m.group(2) == "j" and tgt == fn:
                    continue
                lst.append([tgt, int(m.group(1), 16), m.group(2)])
                callers.setdefault("%X" % tgt, []).append([fn, int(m.group(1), 16)])

    for f in os.listdir(ee) if os.path.isdir(ee) else []:
        m = re.match(r"fn_([0-9A-F]{8})_", f)
        if m:
            scan(_read(os.path.join(ee, f)), int(m.group(1), 16), None)
    od = os.path.join(g, "overlays")
    for f in sorted(os.listdir(od)) if os.path.isdir(od) else []:
        if f.startswith("ovl_") and f.endswith(".cpp"):
            scan(_read(os.path.join(od, f)), 0, f)
    data = {"key": key, "callees": callees, "callers": callers, "overlay_fns": ovl}
    try:
        os.makedirs(os.path.dirname(cpath), exist_ok=True)
        with open(cpath, "w") as f:
            json.dump(data, f)
    except OSError:
        pass
    return data


# ---- host hooks + mentions in src -----------------------------------------------------------------------------------
HOOK_RX = re.compile(r"\b(replaceFunction|lookupFunction|registerFunction|replaceFunctionIf|hookFunction)\s*\(\s*([^,)]+)")


@functools.lru_cache(None)
def hooks(root=ROOT):
    """[(addr or None, call, arg text, file:line, line text)] for every hook registration in src/."""
    out = []
    idx = ci.load(root)
    for rel, d in idx.items():
        if not rel.startswith("src/") or d["lang"] != "c":
            continue
        consts = {}
        for c in d["consts"]:
            consts.setdefault(c["name"], c.get("value"))
        text = _read(os.path.join(root, rel))
        if not HOOK_RX.search(text):
            continue
        for n, line in enumerate(text.split("\n"), 1):
            for m in HOOK_RX.finditer(line):
                arg = m.group(2).strip()
                v = None
                lit = re.fullmatch(r"(0x[0-9A-Fa-f]+)[uU]?", arg)
                if lit:
                    v = int(lit.group(1), 16)
                else:
                    nm = re.sub(r"^.*::", "", arg)
                    nm = re.sub(r"<.*", "", nm)
                    v = consts.get(nm)
                out.append((v, m.group(1), arg, "%s:%d" % (rel, n), line.strip()[:160]))
    return out


def mentions(addr, root=ROOT, limit=40):
    """file:line places in src/ and docs/ that write the address as a literal (any common spelling)."""
    spell = sorted({"%x" % addr, "%08x" % addr, "%06x" % addr})
    ere = "0[xX](%s)([^0-9A-Fa-f]|$)" % "|".join(spell)
    out = []
    try:
        res = subprocess.run(["git", "-C", root, "grep", "-n", "-I", "-i", "-E", ere, "--", "src", "docs", "tools", "launcher"],
                             capture_output=True, text=True, timeout=20).stdout
    except Exception:
        res = ""
    for line in res.split("\n"):
        if line:
            out.append(re.sub(r"\s+", " ", line)[:200])
    return out[:limit], len(out)


# ---- fields ---------------------------------------------------------------------------------------------------------
def canon_struct(s):
    k = s.strip().lower().replace("_", "")
    if k in STRUCT_ALIASES:
        return STRUCT_ALIASES[k]
    if s[:1] == "C" and s[1:2].isupper():
        return s
    return "C" + s[:1].upper() + s[1:]


@functools.lru_cache(None)
def fields(root=ROOT):
    """[{struct, off, pc_off, size, name, status, source}] (console offsets unless pc_only)."""
    out = []
    groups = memshim(root)
    gmap = {"kEntity": "CEntity", "kPed": "CPed", "kVeh": "CVehicle"}
    for g, st in gmap.items():
        for f in groups.get(g, []):
            out.append({"struct": st, "off": f["ps2"], "pc_off": f["pc"], "size": f["size"], "name": f["name"],
                        "status": "VERIFIED in this project" if f["verified"] else "inferred (memshim table)",
                        "source": f["source"]})
    # research docs: rows with `x + 0x..` / `+0x..` under a struct heading
    for path in research_files(root):
        rel = "internal/research/" + os.path.basename(path)
        heading_struct = None
        for n, line in enumerate(_read(path).split("\n"), 1):
            if line.startswith("#"):
                m = re.search(r"`?(C[A-Z]\w+)", line)
                heading_struct = m.group(1) if m else None
                continue
            if not line.startswith("|"):
                continue
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            if len(cells) < 3:
                continue
            for cell in cells[1:4]:
                m = re.search(r"`?(\w+)\s*\+\s*(0x[0-9A-Fa-f]+)`?", cell) or re.fullmatch(r"`?\+\s*(0x[0-9A-Fa-f]+)`?", cell)
                if not m:
                    continue
                if m.re.groups == 2:
                    var, off = m.group(1), int(m.group(2), 16)
                    st = STRUCT_ALIASES.get(var.lower().replace("_", "")) or heading_struct
                    if var.lower() in ("gp",):
                        st = None
                else:
                    off, st = int(m.group(1), 16), heading_struct
                if st and off < 0x4000:
                    nm = re.findall(r"`([^`]+)`", cells[0])
                    out.append({"struct": st, "off": off, "pc_off": None, "size": None,
                                "name": (nm[0] if nm else cells[0])[:60], "status": _status_of(cells),
                                "source": "%s:%d" % (rel, n), "note": re.sub(r"\s+", " ", cells[-1])[:160]})
                break
    # constants named after a struct (kPedHealth = 0x580u)
    idx = ci.load(root)
    for rel, d in idx.items():
        if not rel.startswith(("src/", "tools/tests/")) or rel == "src/game/sa_wideids.h":
            continue
        for c in d["consts"]:
            v = c.get("value")
            if v is None or v >= 0x4000 or c["scope"] == "#define":
                continue
            for pre, st in CONST_PREFIX:
                rest = c["name"][len(pre):]
                if c["name"].startswith(pre) and rest[:1].isupper() and not NOT_FIELD.search(rest):
                    out.append({"struct": st, "off": v, "pc_off": None, "size": None, "name": c["name"],
                                "status": "constant in src", "source": "%s:%d" % (rel, c["line"]),
                                "note": (c.get("comment") or "")[:160]})
                    break
    return out


NOT_FIELD = re.compile(r"(Size|Stride|Count|Max|Min|Slots|Cap|Capacity|Mask|Bits?|Limit|Reserve|Entry|Base|Ptr|Ids?|Num|Index|"
                       r"Extra|Kinds?)$|Pool|Grp|Group|Reloc|^Gen|^Cols")


def wrong(value, kind, struct=""):
    k = (value, kind, struct if kind == "off" else "")
    if k in KNOWN_WRONG:
        return KNOWN_WRONG[k]
    if kind == "off":
        for b in STRUCT_BASES.get(struct, []):
            if (value, "off", b) in KNOWN_WRONG:
                return KNOWN_WRONG[(value, "off", b)]
    return None
