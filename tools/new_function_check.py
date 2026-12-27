#!/usr/bin/env python3
"""Before you hand back: every NEW function, constant and game-address literal of your change, each with the closest
existing helper (tools/find_helper.py's index), so you see "use X instead" before the reviewer does.

    python3 tools/new_function_check.py                 the merge base with main .. the working tree (your commits,
                                                        uncommitted edits and new files)
    python3 tools/new_function_check.py --committed     the merge base .. HEAD only
    python3 tools/new_function_check.py --base REV      another base (default: git merge-base HEAD main)
    python3 tools/new_function_check.py --json

For each new function: FAIL when its name is already defined in another file (a file-local helper name the clone gate
counts: tools/check_duplicates.py same-name) or its normalized body equals a function elsewhere (a renamed copy); else
the closest names (find_helper search on the name's words) and the most similar bodies (>= 60 % of 4-token runs).
For each new constant: another constant of the same name (other value: !!) or a named address of the same value.
For each new guest-address literal (0x00100000..0x01FFFFFF): the named constant to use (src/game/sa_addr.h /
sa_wideids.h); FAIL in src/game / src/debug when that name exists.
Exit 1 on a FAIL. A deliberate copy carries `dup-ok: <reason>` (as for the gate). Report line for hand-backs:
`new functions: <N new, M FAIL> (tools/new_function_check.py)`.
"""
import argparse
import collections
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codeindex as ci  # noqa: E402
import find_helper as fh  # noqa: E402
import check_duplicates as cd  # noqa: E402

ROOT = ci.ROOT
SIMILAR = 0.6       # print bodies at least this alike
NEAR_COPY = 0.9     # call it a near copy (a warning)


def git(root, *args, check=False):
    r = subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True, timeout=60)
    if check and r.returncode != 0:
        raise RuntimeError("git %s: %s" % (" ".join(args), r.stderr.strip()))
    return r.stdout if r.returncode == 0 else None


def merge_base(root, main="main"):
    out = git(root, "merge-base", "HEAD", main)
    return out.strip() if out else "HEAD"


def changed(root, base, committed):
    """[rel] of in-scope files changed from base (committed: to HEAD; else to the working tree + untracked)"""
    out = git(root, "diff", "--name-only", "--diff-filter=AMR", base, *(["HEAD"] if committed else [])) or ""
    files = set(x for x in out.split("\n") if x)
    if not committed:
        files |= set(x for x in (git(root, "ls-files", "-o", "--exclude-standard") or "").split("\n") if x)
    return sorted(f for f in files if (ci.in_scope(f) or in_games(f)) and os.path.isfile(os.path.join(root, f)))


def in_games(rel):
    """a game's own code: counted and shown, never a failure (the duplicate gate does not cover games/)"""
    return (rel.startswith(ci.GAMES_DIR + "/") and rel.endswith(ci.C_EXT + ci.PY_EXT)
            and not any(x in "/" + rel for x in ci.EXCLUDE_PARTS))


HUNK = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@", re.M)


def added_lines(root, base, rel, committed, is_new):
    """the line numbers of rel (new side) that the diff adds"""
    if is_new:
        return None  # every line
    out = git(root, "diff", "-U0", base, *(["HEAD"] if committed else []), "--", rel) or ""
    lines = set()
    for m in HUNK.finditer(out):
        start, n = int(m.group(1)), int(m.group(2) if m.group(2) is not None else 1)
        lines.update(range(start, start + n))
    return lines


def scan_text(text, rel):
    return ci.scan_py(text, rel) if rel.endswith(ci.PY_EXT) else ci.scan_c(text, rel)


def old_text(root, base, rel):
    return git(root, "show", "%s:%s" % (base, rel))


def new_text(root, rel, committed):
    if committed:
        return git(root, "show", "HEAD:%s" % rel) or ""
    with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
        return f.read()


def diff_items(old, new, added):
    """(functions, constants, literals) of `new` that `old` does not have, on lines the diff adds"""
    on = lambda ln: added is None or ln in added  # noqa: E731
    ofn = collections.Counter(f["qual"] for f in old["funcs"]) if old else collections.Counter()
    funcs = []
    for f in new["funcs"]:
        if ofn[f["qual"]] > 0:
            ofn[f["qual"]] -= 1
            continue
        if on(f["line"]) or on(f.get("head_line", f["line"])):
            funcs.append(f)
    oc = collections.Counter(c["name"] for c in old["consts"]) if old else collections.Counter()
    consts = []
    for c in new["consts"]:
        if oc[c["name"]] > 0:
            oc[c["name"]] -= 1
            continue
        if not c.get("local") and on(c["line"]):
            consts.append(c)
    ol = collections.Counter(k for k, _ in (old.get("addrlits", []) if old else []))
    lits = []
    seen = collections.Counter()
    for k, ln in new.get("addrlits", []):
        seen[k] += 1
        if seen[k] > ol[k] and on(ln):
            lits.append((k, ln))
    return funcs, consts, lits


def named_addresses(index):
    """{value: [(name, rel, line)]} of the constants of the designated address headers"""
    out = collections.defaultdict(list)
    for rel in cd.ADDRESS_HOMES:
        for c in index.get(rel, {}).get("consts", []):
            if c.get("value") is not None:
                out[c["value"]].append((c["name"], rel, c["line"]))
    return out


def is_byte_size(value_text):
    """`1u << 20` and `64 * 1024 * 1024` are KB / MB sizes; nobody writes a guest address that way"""
    return re.search(r"<<\s*[1-3]0\b|\b1024\b", value_text or "") is not None


def counted_name(f, lang):
    """the clone gate's same-name rule counts this function (free function, not an entry point)"""
    if f["kind"] != "function" or f["name"] in fh.CONVENTIONAL or f["name"].startswith("operator"):
        return False
    return not (lang == "py" and (f.get("ntok", 0) < 25 or len(f["name"]) < 4))


def check_function(index, rel, lang, d, f, cache, marker, hints=True):
    """-> (fails, infos) for one new function; hints=False leaves out the similar / closest hints (slow, never a failure)"""
    fails, infos = [], []
    name = f["name"]
    home = ci.HELPER_HOME.get(name)
    others = [(r, g) for r, dd in index.items() if dd["lang"] == lang
              for g in dd["funcs"] if g["name"] == name and g["kind"] == "function" and r != rel]
    if counted_name(f, lang) and others and home != rel:
        where = ", ".join("%s:%d" % (r, g["line"]) for r, g in others[:4]) + (" ..." if len(others) > 4 else "")
        fails.append("same name: `%s` is already defined in %d other file(s): %s%s" %
                     (name, len({r for r, _ in others}), where, (" (home: %s)" % home) if home else ""))
    elif home and home != rel and os.path.exists(os.path.join(ROOT, home)) and counted_name(f, lang):
        fails.append("`%s` belongs in its home %s (docs/HELPERS.md): use / extend it there" % (name, home))
    if f.get("ntok", 0) >= cd.BODY_MIN_TOKENS:
        same = [(r, g) for r, dd in index.items() if dd["lang"] == lang for g in dd["funcs"]
                if g.get("body_hash") == f.get("body_hash") and not (r == rel and g["line"] == f["line"])]
        if same and not (home == rel):
            fails.append("same body (%d normalized tokens) as %s: a renamed copy, call it" %
                         (f["ntok"], ", ".join("%s:%d %s()" % (r, g["line"], g["name"]) for r, g in same[:4])))
    if marker and fails:
        infos.insert(0, "dup-ok marker: %s" % marker)
        infos += ["(skipped by the marker) " + x for x in fails]
        fails = []
    if not hints:
        return fails, infos
    codes = fh.func_codes(d, f)
    sim = fh.similar_bodies(index, codes, lang, SIMILAR, 3, cache=cache,
                            skip=lambda r, g: (r == rel and g["line"] == f["line"]) or g.get("body_hash") == f.get("body_hash"))
    for s, r, g in sim:
        infos.append("%s body: %d%% like %s:%d %s()" % ("NEAR COPY" if s >= NEAR_COPY else "similar", round(s * 100), r,
                                                       g["line"], g["qual"]))
    words = ci.split_name(name) or [name]
    tops = []
    for g in fh.search(index, words, "function"):
        # helpers of the same language in other files (the file's own functions are not what you would reuse)
        mine = [e for e in g["items"] if e["file"] != rel and e["file"].endswith(ci.PY_EXT) == (lang == "py")]
        if mine:
            e = mine[0]
            n = len({x["file"] for x in mine})
            tops.append("%s (%s:%d%s)" % (g["name"], e["file"], e["line"], ", %d files" % n if n > 1 else ""))
        if len(tops) == 3:
            break
    if tops:
        infos.append("closest by name: " + "; ".join(tops))
    return fails, infos


def marker_at(text_lines, a, b):
    for i in range(max(0, a - 4), min(len(text_lines), b)):
        if "dup-ok" in text_lines[i]:
            m = cd.DUP_OK.search(text_lines[i])
            return (m.group(2) if m else "").strip() or "(no reason)"
    return ""


def run(root=ROOT, base=None, committed=False, index=None, files=None, hints=True):
    """-> {"base", "items": [{kind, path, name, fails, infos}], "fails": n}"""
    base = base or merge_base(root)
    if git(root, "rev-parse", "--verify", "--quiet", base + "^{commit}") is None:
        raise ValueError("no such revision: %s" % base)
    index = index if index is not None else ci.load(root)
    names = named_addresses(index)
    cache = {}
    items = []
    for rel in (files if files is not None else changed(root, base, committed)):
        lang = "py" if rel.endswith(ci.PY_EXT) else "c"
        ot = old_text(root, base, rel)
        nt = new_text(root, rel, committed)
        old = scan_text(ot, rel) if ot is not None else None
        new = scan_text(nt, rel)
        tl = nt.split("\n")
        funcs, consts, lits = diff_items(old, new, added_lines(root, base, rel, committed, ot is None))
        d = index.get(rel) or new
        for f in funcs:
            g = next((x for x in d["funcs"] if x["qual"] == f["qual"] and x["line"] == f["line"]), f)
            mk = marker_at(tl, g.get("head_line", g["line"]), g["line"] + 1)
            if not mk:  # an overload: one note for the name covers them (check_duplicates reports a name once per file)
                mk = next((m for x in d["funcs"] if x["qual"] == g["qual"] and x is not g
                           for m in [marker_at(tl, x.get("head_line", x["line"]), x["line"] + 1)] if m), "")
            fails, infos = check_function(index, rel, lang, d if g is not f else new, g, cache, mk, hints)
            if in_games(rel):
                fails, infos = [], infos + fails
            items.append({"kind": "function", "path": "%s:%d" % (rel, f["line"]), "name": f["qual"], "fails": fails, "infos": infos})
        for c in consts:
            fails, infos = [], []
            same = [e for e in ci.entries(index) if e["kind"] in ("const", "define") and e["name"] == c["name"] and e["file"] != rel]
            for e in same[:3]:
                differs = e.get("value") is not None and c.get("value") is not None and e["value"] != c["value"]
                infos.append("%ssame name: %s:%d %s" % ("!! other value: " if differs else "", e["file"], e["line"], e["sig"][:100]))
            v = c.get("value")
            if v is not None and ci.ADDR_LO <= v < ci.ADDR_HI and rel not in cd.ADDRESS_HOMES and not is_byte_size(c["value_text"]):
                hits = [x for x in names.get(v, []) if x[0] != c["name"] or x[1] != rel]
                if hits:
                    msg = "0x%08X is already named %s" % (v, ", ".join("%s (%s:%d)" % h for h in hits[:3]))
                    (fails if rel.startswith(cd.ADDRESS_SCOPE) and not marker_at(tl, c["line"], c["line"] + 1) else infos).append(msg)
            items.append({"kind": "constant", "path": "%s:%d" % (rel, c["line"]), "name": c["name"], "fails": fails, "infos": infos})
        for key, ln in lits:
            fails, infos = [], []
            if rel in cd.ADDRESS_HOMES:
                continue
            bad = cd.bad_value_note(key, root)
            if key.startswith("0x"):
                hits = names.get(int(key, 16), [])
                if hits:
                    msg = "use %s instead of the literal" % ", ".join("%s (%s:%d)" % h for h in hits[:3])
                    (fails if rel.startswith(cd.ADDRESS_SCOPE) and not marker_at(tl, ln, ln + 1) else infos).append(msg)
                else:
                    infos.append("unnamed: look it up (tools/guestfn.py %s), add it to src/game/sa_addr.h with its source" % key)
            if bad:
                (fails if rel.startswith(cd.ADDRESS_SCOPE) and not marker_at(tl, ln, ln + 1) else infos).append(bad)
            items.append({"kind": "address", "path": "%s:%d" % (rel, ln), "name": key, "fails": fails, "infos": infos})
    return {"base": base, "items": items, "fails": sum(1 for i in items if i["fails"])}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    # dup-ok: an argparse option list has the token shape of every tools script's options (baselined false positive)
    ap.add_argument("--base", help="the base revision (default: git merge-base HEAD main)")
    ap.add_argument("--committed", action="store_true", help="base .. HEAD only (not the working tree)")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--quiet", action="store_true", help="only FAIL items and the summary")
    ap.add_argument("--root", default=ROOT)
    ap.add_argument("files", nargs="*", help="only these files (relative to the root)")
    a = ap.parse_args()
    root = os.path.abspath(a.root)
    try:
        r = run(root, a.base, a.committed, files=a.files or None, hints=a.json or not a.quiet)
    except ValueError as e:
        print("new_function_check: " + str(e), file=sys.stderr)
        return 2
    if a.json:
        print(json.dumps(r, indent=1))
        return 1 if r["fails"] else 0
    for it in r["items"]:
        if a.quiet and not it["fails"]:
            continue
        print("%s NEW %s %s%s" % ("FAIL" if it["fails"] else "    ", it["kind"], it["path"],
                                   ("  " + it["name"] + ("()" if it["kind"] == "function" else "")) if it["kind"] != "address" else "  " + it["name"]))
        for x in it["fails"]:
            print("        FAIL " + x)
        if not a.quiet:
            for x in it["infos"]:
                print("        " + x)
            if not it["fails"] and not it["infos"]:
                print("        nothing like it indexed")
    counts = collections.Counter(i["kind"] for i in r["items"])
    print("new_function_check: %d new function(s), %d constant(s), %d address literal(s) since %s; %s" %
          (counts["function"], counts["constant"], counts["address"], r["base"][:10],
           "ok" if not r["fails"] else "%d FAIL (reuse the named helper, or `dup-ok: <reason>` for a deliberate copy)" % r["fails"]))
    return 1 if r["fails"] else 0


if __name__ == "__main__":
    sys.exit(main())
