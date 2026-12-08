#!/usr/bin/env python3
"""Find an existing helper before writing a new one.

    python3 tools/find_helper.py trim whitespace         ranked matches (file:line, signature, comment)
    python3 tools/find_helper.py read file --kind function
    python3 tools/find_helper.py kPedVehicle             names work too (functions, constants, #defines)
    python3 tools/find_helper.py --list-dups [--min 3]   the same name / the same body in several files
    python3 tools/find_helper.py --write-docs            regenerate docs/HELPERS.md
    python3 tools/find_helper.py ... --json

Searches the index of tools/codeindex.py (src/, launcher/, tools/, tests/; cached in build/cache/, refreshed for the
files that changed). Words are split from names (readFile -> read, file; rd32 -> rd, 32) and matched with synonyms
(trim ~ strip ~ whitespace, fmt ~ snprintf, readFile ~ slurp, rd32 ~ read32 ~ peek ...). Results are grouped by name: one
line per name with the number of files defining it, the best location (a shared header / module first), the signature
and the first sentence of the comment above it. A name defined in many files with no shared home is a duplicate: use
(or create) its home from docs/HELPERS.md instead of copying it once more.
"""
import argparse
import collections
import json
import math
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codeindex as ci  # noqa: E402

KIND_WEIGHT = {"function": 1.0, "method": 0.9, "decl": 1.0, "const": 0.75, "define": 0.75}


def first_sentence(doc, n=110):
    d = re.sub(r"\s+", " ", doc or "").strip()
    d = re.sub(r"^\[sa\]\s*", "", d)
    m = re.match(r"(.+?[.!?])(\s|$)", d)
    d = m.group(1) if m and len(m.group(1)) > 20 else d
    return d if len(d) <= n else d[:n - 3] + "..."


def score_entry(e, terms, term_syns):
    name = e["name"]
    low = name.lower()
    tags, exp = ci.tags_for(name, e["file"], "")
    tagset, expset = set(tags), set(exp)
    docw = set(ci.split_name(e.get("doc") or "")) if e.get("doc") else set()
    path = e["file"].lower()
    sigw = set(ci.split_name(e.get("sig") or ""))
    total = 0.0
    matched = 0
    for q, syn in zip(terms, term_syns):
        best = 0.0
        if q == low or q == low.split("::")[-1]:
            best = 10 if len(terms) == 1 else 7
        elif q in tagset:
            best = 6
        elif syn & tagset:
            best = 4
        elif len(q) >= 3 and q in low:
            best = 3
        elif syn & expset:
            best = 2
        if docw and (q in docw or syn & docw):
            best = max(best, 1.5) if best else 1.5
        if best == 0 and (q in sigw or syn & sigw):
            best = 1
        if best == 0 and q in path:
            best = 1
        if best:
            matched += 1
        total += best
    if not matched:
        return 0.0
    if len(terms) > 1:
        total *= (matched / len(terms)) ** 2  # a match on every word beats a perfect match on one
        if matched == len(terms):
            total += 3
    total *= KIND_WEIGHT.get(e["kind"], 0.8)
    if ci.is_shared_home(e["file"]) and not e.get("anon"):
        total += 2
    if e["file"].startswith("tests/") or "/tests/" in e["file"]:
        total -= 1
    if e.get("local"):
        total -= 1
    return total


def search(index, words, kind=None):
    terms = [w.lower() for w in words if w.strip()]
    # a camelCase query word also searches its parts (readFile -> readfile, read, file)
    extra = []
    for w in words:
        parts = ci.split_name(w)
        if len(parts) > 1:
            extra += [p for p in parts if p not in terms]
    term_syns = [ci.synonyms(t) for t in terms]
    joined = "".join(terms)
    alt = [joined] if len(terms) > 1 and joined in ci._SYN else None  # "load file" -> loadfile ~ slurp ~ readFile
    results = []
    for e in ci.entries(index):
        if kind and e["kind"] != kind and not (kind == "function" and e["kind"] in ("method", "decl")):
            continue
        s = score_entry(e, terms, term_syns)
        if alt:
            s = max(s, score_entry(e, alt, [ci.synonyms(alt[0])]) + 3)
        if s <= 0 and extra:
            s = 0.5 * score_entry(e, extra, [ci.synonyms(t) for t in extra])
        if s > 0:
            results.append((s, e))
    groups = collections.OrderedDict()
    for s, e in sorted(results, key=lambda x: (-x[0], x[1]["file"], x[1]["line"])):
        key = (e["name"], "data" if e["kind"] in ("const", "define") else "code")
        g = groups.setdefault(key, {"name": e["name"], "score": s, "kind": e["kind"], "items": []})
        g["items"].append(e)
    out = list(groups.values())
    for g in out:
        g["files"] = sorted({e["file"] for e in g["items"]})
        g["items"].sort(key=lambda e: (not (ci.is_shared_home(e["file"]) and not e.get("anon")),
                                       e["kind"] == "decl", e["file"].startswith("tests/"), e["file"], e["line"]))
        is_c = any(not e["file"].endswith(".py") for e in g["items"])
        g["home"] = ci.HELPER_HOME.get(g["name"]) if is_c else None
        g["score"] += min(2.0, 0.5 * math.log2(len(g["files"])))  # a name copied around is what a search is after
    out.sort(key=lambda g: (-g["score"], -len(g["files"]), g["name"]))
    return out


def homes_for(words):
    """[(home, what, exists)] of docs/HELPERS.md whose file stem or helper names a query word (or a synonym) names:
    `find_helper.py env switch` -> src/util/env.h first, before the file-local copies."""
    terms = set().union(*(ci.synonyms(w) for w in words)) if words else set()
    stem = lambda home: os.path.splitext(os.path.basename(home))[0].lower()  # noqa: E731
    return [(home, what, os.path.exists(os.path.join(ci.ROOT, home))) for home, what, names in ci.HOMES
            if terms & ({n.lower() for n in names.split()} | {stem(home)})]


def print_results(groups, limit, show_all):
    if not groups:
        print("no match. Nothing like it is indexed: write it in its shared home (docs/HELPERS.md), not file-local.")
        return
    for g in groups[:limit]:
        n = len(g["files"])
        values = sorted({e.get("value") for e in g["items"] if e.get("value") is not None})
        vnote = ""
        if g["kind"] in ("const", "define") and len(values) > 1:
            vnote = "  !! %d different values: %s" % (len(values), ", ".join("0x%X" % v for v in values[:6]))
        print("[%4.1f] %s  (%s, %d file%s)%s" % (g["score"], g["name"], g["kind"], n, "" if n == 1 else "s", vnote))
        items = g["items"] if show_all else g["items"][:3]
        for e in items:
            doc = first_sentence(e.get("doc"))
            local = " [file-local]" if e.get("anon") else ""
            print("    %s:%d  %s%s" % (e["file"], e["line"], e["sig"][:150], local))
            if doc:
                print("        // %s" % doc)
        if len(g["items"]) > len(items):
            more = sorted({"%s:%d" % (e["file"], e["line"]) for e in g["items"][len(items):]})
            print("    +%d more: %s%s" % (len(more), ", ".join(more[:6]), ", ..." if len(more) > 6 else ""))
        if n >= 3 or g["home"]:
            home = g["home"]
            exists = home and os.path.exists(os.path.join(ci.ROOT, home))
            if home:
                print("    -> home: %s%s" % (home, "" if exists else " (planned: create it there, do not copy)"))
            elif n >= 3:
                print("    -> %d copies and no shared home: see docs/HELPERS.md before adding another" % n)
    if len(groups) > limit:
        print("(%d more names; --limit N)" % (len(groups) - limit))


# ---- duplicates -----------------------------------------------------------------------------------------------------
CONVENTIONAL = {"main", "install", "usage", "parse_args", "run", "command", "registerSettings", "setUp", "tearDown",
                "__init__", "__repr__", "__str__", "__enter__", "__exit__", "operator()", "operator==", "operator<",
                "operator!=", "check", "audit", "report", "test", "selfTest", "init", "shutdown", "reset", "update",
                "draw", "tick", "frame", "begin", "end", "size", "clear", "load", "save", "apply", "status", "help"}


def same_name_groups(index, min_files=2, include_conventional=False):
    """{name: [(file, line, sig, anon)]} for free functions (not methods) defined in >= min_files files."""
    by = collections.defaultdict(list)
    for rel, d in index.items():
        for f in d["funcs"]:
            if f["kind"] != "function":
                continue
            if not include_conventional and f["name"] in CONVENTIONAL:
                continue
            by[f["name"]].append((rel, f["line"], f["sig"], f.get("anon", False)))
    return {n: v for n, v in by.items() if len({x[0] for x in v}) >= min_files}


def body_groups(index, min_tokens=30, min_files=2):
    """Functions with the same normalized body (identifiers / numbers / strings blanked) in >= min_files files."""
    by = collections.defaultdict(list)
    for rel, d in index.items():
        for f in d["funcs"]:
            if f.get("ntok", 0) >= min_tokens:
                by[(d["lang"], f["body_hash"])].append((rel, f["line"], f["name"], f["ntok"]))
    return {k: v for k, v in by.items() if len({x[0] for x in v}) >= min_files}


def func_codes(d, f):
    """the normalized token codes of function f of file scan d (its lines head .. end)"""
    import bisect
    nl = d.get("nlines")
    if nl is None or not len(nl):
        return []
    a = bisect.bisect_left(nl, f.get("head_line", f["line"]))
    b = bisect.bisect_right(nl, f.get("end", f["line"]))
    return list(d["ntoks"][a:b])


def shingles(codes, k=4):
    """the set of k-token runs of a token list (for body_similarity)"""
    return {tuple(codes[i:i + k]) for i in range(max(1, len(codes) - k + 1))} if codes else set()


def body_similarity(a, b):
    """Jaccard similarity (0..1) of two shingle sets: 1.0 = the same normalized body, > 0.7 = a near copy"""
    if not a or not b:
        return 0.0
    return len(a & b) / float(len(a | b))


def similar_bodies(index, codes, lang, min_sim=0.6, limit=3, skip=None, min_tokens=30, cache=None):
    """[(sim, rel, func)] of indexed functions of `lang` whose body is like `codes` (sizes within 2x), best first.
    skip(rel, func) -> True leaves a function out (the function itself). cache: a dict reused across calls."""
    cache = {} if cache is None else cache
    n = len(codes)
    if n < min_tokens:
        return []
    mine = shingles(codes)
    out = []
    for rel, d in index.items():
        if d["lang"] != lang:
            continue
        for f in d["funcs"]:
            t = f.get("ntok", 0)
            if t < n / 2.0 or t > n * 2.0 or (skip and skip(rel, f)):
                continue
            k = (rel, f["line"], f["name"])
            if k not in cache:
                cache[k] = shingles(func_codes(d, f))
            s = body_similarity(mine, cache[k])
            if s >= min_sim:
                out.append((s, rel, f))
    out.sort(key=lambda x: (-x[0], x[1], x[2]["line"]))
    return out[:limit]


def list_dups(index, min_files, as_json):
    names = same_name_groups(index, min_files)
    bodies = body_groups(index, 30, 2)
    if as_json:
        print(json.dumps({"same_name": {n: [{"file": f, "line": l, "sig": s} for f, l, s, _ in v] for n, v in names.items()},
                          "same_body": [[{"file": f, "line": l, "name": n, "tokens": t} for f, l, n, t in v]
                                        for v in bodies.values()]}, indent=1))
        return
    print("== same function name in >= %d files (free functions; entry points like main / install left out) ==" % min_files)
    for n, v in sorted(names.items(), key=lambda kv: (-len({x[0] for x in kv[1]}), kv[0])):
        files = sorted({x[0] for x in v})
        home = ci.HELPER_HOME.get(n)
        print("%3d  %-18s %s%s" % (len(files), n, ", ".join(os.path.basename(f) for f in files)[:160],
                                    ("  -> " + home) if home else ""))
    print("\n== same normalized body (>= 30 tokens) in >= 2 files ==")
    for v in sorted(bodies.values(), key=lambda v: (-len({x[0] for x in v}), -v[0][3])):
        print("%3d  %4d tok  %s" % (len({x[0] for x in v}), v[0][3], ", ".join("%s:%d %s" % (f, l, n) for f, l, n, _ in v[:5])
                                                                         + (" ..." if len(v) > 5 else "")))


# ---- docs/HELPERS.md ------------------------------------------------------------------------------------------------
def write_docs(index, path):
    names = same_name_groups(index, 4)
    lines = ["# Shared helpers: where they live", "",
             "Generated by `python3 tools/find_helper.py --write-docs` (do not edit by hand). Before writing a helper,",
             "search for it: `python3 tools/find_helper.py <words>`; before using a game address or struct offset:",
             "`python3 tools/guestfn.py <addr|name>` / `python3 tools/guestfield.py <struct> [offset]`. Rules:",
             "[HELPERS.md](HELPERS.md). The clone gate (`tools/check_duplicates.py`) fails on a new copy.",
             "", "## Homes", "", "| Home | What | Status |", "|---|---|---|"]
    for home, what, _ in ci.HOMES:
        exists = os.path.exists(os.path.join(ci.ROOT, home))
        st = "exists" if exists else ("planned: create it (header-only)" if home.endswith(".h") else "planned: create it")
        lines.append("| %s | %s | %s |" % (("`%s`" % home) if exists else home, what, st))
    lines += ["", "## Existing shared modules and what they export", ""]
    shared = sorted(r for r in index if ci.is_shared_home(r) and (r.startswith("src/util/") or r.startswith("launcher/core/")
                                                                  or r.startswith("tools/")))
    for r in shared:
        if r.endswith((".cpp", ".mm")) and os.path.splitext(r)[0] + ".h" in index:
            continue  # the header lists the API
        d = index[r]
        names_ = []
        for f in d["funcs"] + d["decls"]:
            if f.get("anon") or f["name"].startswith("_") or f["name"] in ("main",):
                continue
            if f["name"] not in names_:
                names_.append(f["name"])
        if names_:
            lines.append("- `%s`: %s" % (r, ", ".join("`%s`" % n for n in names_[:14]) + (", ..." if len(names_) > 14 else "")))
    other_headers = sorted(r for r in index if r.startswith("src/") and r.endswith(ci.HEADER_EXT) and not r.startswith("src/util/"))
    lines += ["", "Feature headers in `src/` export their module's API too (%d headers); search them with find_helper.py." %
              len(other_headers), "",
              "## Copied helpers (defined in >= 4 files): use the home, do not add a copy", "",
              "`tools/find_helper.py --list-dups` has the full list (and same-body copies under other names).", "",
              "| Helper | Files | Home |", "|---|---|---|"]
    for n, v in sorted(names.items(), key=lambda kv: (-len({x[0] for x in kv[1]}), kv[0])):
        files = {x[0] for x in v}
        home = ci.HELPER_HOME.get(n, "")
        hx = home and os.path.exists(os.path.join(ci.ROOT, home))
        lines.append("| `%s` | %d | %s |" % (n, len(files), (("`%s`" % home) if hx else home + " (planned)") if home else "-"))
    lines += ["", "## How to add a shared helper", "",
              "1. `python3 tools/find_helper.py <words>`: extend the existing home if there is one.",
              "2. Otherwise put it in the home from the table above (header-only standard C++ for `src/util/`, so the",
              "   launcher and tests can include it; Python helpers go in a `tools/` module, not a copy per tool).",
              "3. Give it a one-line comment above the definition: that is what find_helper.py shows.",
              "4. Replace copies in the files you already touch; do not mass-edit files other jobs own.",
              "5. Regenerate this file: `python3 tools/find_helper.py --write-docs`.", ""]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("wrote %s (%d homes, %d copied helpers)" % (os.path.relpath(path, ci.ROOT), len(ci.HOMES), len(names)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("words", nargs="*")
    ap.add_argument("--kind", choices=["function", "method", "decl", "const", "define"])
    ap.add_argument("--limit", type=int, default=12)
    ap.add_argument("--all", action="store_true", help="every location of each name")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--list-dups", action="store_true")
    ap.add_argument("--min", type=int, default=3, help="--list-dups: names defined in at least this many files")
    ap.add_argument("--write-docs", nargs="?", const=os.path.join(ci.ROOT, "docs", "HELPERS.md"), metavar="PATH")
    ap.add_argument("--root", default=ci.ROOT, help=argparse.SUPPRESS)
    ap.add_argument("--no-cache", action="store_true")
    ap.add_argument("--rebuild", action="store_true")
    a = ap.parse_args()
    index = ci.load(a.root, cache=not a.no_cache, rebuild=a.rebuild)
    if a.write_docs:
        write_docs(index, a.write_docs)
        return 0
    if a.list_dups:
        list_dups(index, a.min, a.json)
        return 0
    if not a.words:
        ap.print_help()
        return 2
    groups = search(index, a.words, a.kind)
    if a.json:
        print(json.dumps([{"name": g["name"], "score": round(g["score"], 2), "kind": g["kind"], "files": g["files"],
                           "home": g["home"], "items": [{"file": e["file"], "line": e["line"], "sig": e["sig"],
                                                         "doc": first_sentence(e.get("doc"), 200), "file_local": bool(e.get("anon"))}
                                                        for e in g["items"]]} for g in groups[:a.limit]], indent=1))
    else:
        for home, what, exists in homes_for(a.words):
            print("home: %s  %s%s" % (home, what, "" if exists else "  (planned: create it there, do not copy)"))
        print_results(groups, a.limit, a.all)
    return 0


if __name__ == "__main__":
    sys.exit(main())
