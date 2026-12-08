#!/usr/bin/env python3
"""Clone gate: fails when NEW duplicated code, a new copy of an existing helper, or a new hard-coded game address
appears. Existing ones are listed in tools/duplicates_baseline.json, which may only shrink.

    python3 tools/check_duplicates.py            report, exit 1 on a new problem (also run by check_platform_rules.py)
    python3 tools/check_duplicates.py --json
    python3 tools/check_duplicates.py --update   rewrite the baseline (orchestrator only, after a merge; refuses to grow
                                                 it unless --allow-growth)

Rules (scope: hand-written code, the files of tools/codeindex.py):
  clone       a clone class (normalized tokens: identifiers -> I, numbers -> N, strings -> S; window 60 tokens for
              C / C++, 50 for Python) of >= 120 tokens in >= 2 places or >= 60 tokens in >= 4 places that is not in the
              baseline, or a baselined class that gained copies.
              src/game/sa_addr.h is left out of this rule (a table of one constant per line; CLONE_EXEMPT).
              A different-data table is left out too (shape_exempt; --list-shape-exempt): every copy has <= 2 branch /
              loop keywords and no two copies share more than 35% of their raw names / numbers / strings (table rows,
              enum -> name switches, field lists of other structs). A pasted copy keeps its values and stays a clone.
  same-name   a file-local helper (static / anonymous namespace / a Python module function) defined under a name that
              another file already defines (e.g. a 20th `fmt`, a new `inRam`). Entry-point names (main, install, ...)
              are exempt; the helper's designated home (docs/HELPERS.md) is always allowed.
  same-body   a function whose normalized body (>= 30 tokens) equals a function in another file (a renamed copy).
  env-helper  a new small bool function / lambda that wraps getenv (another `env != '0'` parser): use src/util/env.h
              (sa_env::defaultOn / off / nonZero / is1 / flag / flagExact / intOr / strOr ...), the only place that
              parses an environment variable.
  env-inline  a getenv value tested inline outside src/util/env.h (`e && e[0] == '0'`, `getenv(X)[0]`, `atoi(getenv(..))`,
              `strcmp(e, ..)`, `std::string(e) != "0"` on the value of a getenv call): read it with the sa_env rule it has
              (defaultOn / off / is1 / intOr / doubleOr / optInt / equalsAny ...). Counted per file; a file may not gain
              one. A path or name read without a test takes sa_env::rawValue / nonEmpty.
  address     in src/game and src/debug: a guest address literal (0x00100000..0x01FFFFFF, 6+ hex digits) or a 32 MB
              RAM bound (0x02000000 / 32 * 1024 * 1024) that is new in its file. Designated headers (ADDRESS_HOMES) are
              exempt. Values known to be WRONG (tools/guestdb.py KNOWN_WRONG) or STALE (the original base of a
              relocated table) are called out by name.
  dup-reason  a baselined entry without a reason in tools/duplicates_reasons.json (a sentence of >= 3 words, or
              "to migrate: <home>"); a baselined env helper (never allowed).
  dup-ok-reason / dup-ok-stale
              a `dup-ok` marker without a reason sentence, or one that skips no finding at all.
A deliberate copy is skipped when a `dup-ok: <reason>` comment sits in it or on one of the 3 lines above it.
Baseline: generated from the tree (`--update`); it names classes by window hashes, not line numbers, so unrelated
edits do not break it. A refactor that removes copies makes entries stale: the report says so ("shrink the baseline").
--update rewrites tools/duplicates_reasons.json too (reasons of the entries that stay kept, gone ones dropped); with
--allow-growth it needs --reason, recorded for the new entries.

    python3 tools/check_duplicates.py --list-reasons [SECTION|migrate|missing]   the baselined entries and their reasons
    python3 tools/check_duplicates.py --list-dup-ok                              every dup-ok marker, its reason, stale?
"""
import argparse
import collections
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codeindex as ci  # noqa: E402
import find_helper as fh  # noqa: E402

ROOT = ci.ROOT
BASELINE = os.path.join(ROOT, "tools", "duplicates_baseline.json")
WINDOW = {"c": 60, "py": 50}
BIG_TOKENS, BIG_COPIES = 120, 2
WIDE_TOKENS, WIDE_COPIES = 60, 4
MAX_OCC = 40          # a window found in more places than this is boilerplate (include lists, table rows)
BODY_MIN_TOKENS = 30
ADDRESS_SCOPE = ("src/game/", "src/debug/")
ADDRESS_HOMES = ("src/game/sa_addr.h", "src/game/sa_wideids.h")  # the only files that may define game addresses
ENV_HOME = "src/util/env.h"
# Left out of the clone rule only: a data table of one `constexpr ... = 0x..u; // what, source` line per constant, so
# runs of declarations look alike by construction. Its same-name / same-body / address rules still apply.
CLONE_EXEMPT = ("src/game/sa_addr.h",)
KEYS_PER_CLASS = 8
_M = (1 << 61) - 1
_B = 1000003


# ---- clone classes --------------------------------------------------------------------------------------------------
def window_hashes(codes, w, salt):
    n = len(codes)
    if n < w:
        return []
    bw = pow(_B, w, _M)
    pre = [0] * (n + 1)
    h = 0
    for i, c in enumerate(codes):
        h = (h * _B + c + 1) % _M
        pre[i + 1] = h
    return [((pre[i + w] - pre[i] * bw) % _M) ^ salt for i in range(n - w + 1)]


def clone_classes(index):
    files = sorted(index)
    H = {}
    occ = {}
    for fi, rel in enumerate(files):
        d = index[rel]
        w = WINDOW.get(d["lang"], 60)
        if rel in CLONE_EXEMPT:
            H[fi] = []
            continue
        hs = window_hashes(d["ntoks"], w, 0 if d["lang"] == "c" else 0x5A5A5A5A)
        H[fi] = hs
        for i, h in enumerate(hs):
            e = occ.get(h)
            if e is None:
                occ[h] = (fi, i)
            elif isinstance(e, tuple):
                occ[h] = [e, (fi, i)]
            elif len(e) <= MAX_OCC:
                e.append((fi, i))
    pairs = []
    for h, L in occ.items():
        if isinstance(L, tuple) or len(L) > MAX_OCC:
            continue
        for a in range(len(L)):
            fa, ia = L[a]
            ha = H[fa]
            w = WINDOW.get(index[files[fa]]["lang"], 60)
            for b in range(a + 1, len(L)):
                fb, ib = L[b]
                hb = H[fb]
                if fa == fb and abs(ia - ib) < w:
                    continue
                if ia > 0 and ib > 0 and ha[ia - 1] == hb[ib - 1]:
                    continue  # not the start of the run
                n = 0
                while ia + n < len(ha) and ib + n < len(hb) and ha[ia + n] == hb[ib + n]:
                    if fa == fb and ia + n >= ib:
                        break
                    n += 1
                pairs.append((fa, ia, fb, ib, n, w))
    parent = {}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[ra] = rb

    by_file = collections.defaultdict(list)
    for fa, ia, fb, ib, n, w in pairs:
        na, nb = (fa, ia, ia + n + w - 1), (fb, ib, ib + n + w - 1)
        for x in (na, nb):
            if x not in parent:
                parent[x] = x
                by_file[x[0]].append(x)
        union(na, nb)
    for f, ns in by_file.items():
        ns.sort(key=lambda x: x[1])
        cur = ns[0]
        for x in ns[1:]:
            if x[1] < cur[2]:
                ov = min(cur[2], x[2]) - x[1]
                if ov * 2 >= min(x[2] - x[1], cur[2] - cur[1]):
                    union(cur, x)
            if x[2] > cur[2]:
                cur = x
    classes = collections.defaultdict(lambda: {"nodes": set(), "maxtok": 0, "keys": set()})
    for fa, ia, fb, ib, n, w in pairs:
        r = find((fa, ia, ia + n + w - 1))
        c = classes[r]
        c["nodes"].add((fa, ia, ia + n + w - 1))
        c["nodes"].add((fb, ib, ib + n + w - 1))
        c["maxtok"] = max(c["maxtok"], n + w - 1)
        c["keys"].update(H[fa][ia:ia + n])
    out = []
    for c in classes.values():
        byf = collections.defaultdict(list)
        for f, a, b in c["nodes"]:
            byf[f].append([a, b])
        members = []
        for f, rs in byf.items():
            rs.sort()
            merged = []
            for a, b in rs:
                if merged and a <= merged[-1][1]:
                    merged[-1][1] = max(merged[-1][1], b)
                else:
                    merged.append([a, b])
            lines = index[files[f]]["nlines"]
            for a, b in merged:
                members.append((files[f], lines[a], lines[min(b, len(lines) - 1)], a, b))
        members.sort()
        out.append({"tokens": c["maxtok"], "copies": len(members), "files": sorted({m[0] for m in members}),
                    "members": members, "keys": ["%015x" % k for k in sorted(c["keys"])[:KEYS_PER_CLASS]]})
    out.sort(key=lambda c: (-c["tokens"] * (c["copies"] - 1), c["files"]))
    return out


def big_enough(c):
    return (c["tokens"] >= BIG_TOKENS and c["copies"] >= BIG_COPIES) or \
        (c["tokens"] >= WIDE_TOKENS and c["copies"] >= WIDE_COPIES)


def over_threshold(c):
    """A class the clone rule counts: big enough and not a different-data table (shape_exempt)."""
    return big_enough(c) and not c.get("shape")


# ---- shape exemption: the same token shape over different data --------------------------------------------------------
# The normalized tokens (I / N / S) make every table row, argparse option, test row and enum -> name switch look alike.
# A class big enough for the rule is left out of it when it is a table of DIFFERENT data, not copied code:
#   1. no copy has more than SHAPE_MAX_BRANCHES branch / loop keywords (SHAPE_BRANCH_C / _PY; switch, case, return and
#      break are allowed: a case -> value map is a table), and
#   2. no two copies share more than SHAPE_MAX_SHARED of their names and values: the multiset Jaccard index of the RAW
#      identifiers (keywords left out), numbers and strings of the two copies.
# A pasted copy keeps its names and values (shared ~0.6 - 1.0, even with a renamed local or two) and stays a clone; so
# does a copy with branches. Classes left out: `--list-shape-exempt`.
SHAPE_MAX_BRANCHES = 2
SHAPE_MAX_SHARED = 0.35
SHAPE_BRANCH_C = frozenset("if else for while do goto continue try catch throw".split())
SHAPE_BRANCH_PY = frozenset("if elif else for while try except with lambda def yield raise".split())
_BRANCH_CODES = {"c": frozenset(ci.token_code(k) for k in SHAPE_BRANCH_C),
                 "py": frozenset(ci.token_code(k) for k in SHAPE_BRANCH_PY)}


def _shape_values(toks, lang):
    """the raw names (keywords left out), numbers and strings of a token run, as a multiset"""
    kw = ci.C_KEYWORDS if lang == "c" else ci.PY_KEYWORDS
    return collections.Counter(t.s for t in toks if t.k in ("num", "str") or (t.k == "id" and t.s not in kw))


def shared_fraction(a, b):
    """multiset Jaccard index of two Counters (1.0 when both are empty: nothing tells them apart)"""
    u = sum((a | b).values())
    return sum((a & b).values()) / u if u else 1.0


def shape_exempt(c, index, root, tokens=None):
    """-> '' (a clone) or the reason the class is a different-data table (rules above). tokens: {rel: [Tok]} cache."""
    tokens = {} if tokens is None else tokens
    for rel, _, _, a, b in c["members"]:
        d = index[rel]
        codes = _BRANCH_CODES.get(d["lang"], _BRANCH_CODES["c"])
        if sum(1 for x in d["ntoks"][a:b + 1] if x in codes) > SHAPE_MAX_BRANCHES:
            return ""
    vals = []
    for rel, _, _, a, b in c["members"]:
        if rel not in tokens:
            try:
                with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
                    tokens[rel] = ci.tokenize(f.read(), index[rel]["lang"])
            except OSError:
                return ""
        toks = tokens[rel]
        if len(toks) != len(index[rel]["ntoks"]):
            return ""  # the file changed after it was indexed
        vals.append(_shape_values(toks[a:b + 1], index[rel]["lang"]))
    worst = max(shared_fraction(vals[i], vals[j]) for i in range(len(vals)) for j in range(i + 1, len(vals)))
    if worst > SHAPE_MAX_SHARED:
        return ""
    return "different-data table: <= %d branches per copy, copies share <= %.0f%% of names / values (max %.0f%%)" % (
        SHAPE_MAX_BRANCHES, SHAPE_MAX_SHARED * 100, worst * 100)


def mark_shapes(classes, index, root):
    tokens = {}
    for c in classes:
        if big_enough(c):
            c["shape"] = shape_exempt(c, index, root, tokens)
    return classes


# ---- the other rules: current state ---------------------------------------------------------------------------------
def same_name_state(index):
    """{name: {file: [line, file_local]}} for helper names defined in >= 2 files of ONE language (entry points left
    out). A C++ `encode` and a Python `encode` are not copies of each other: neither can call the other, so a name
    counts only among the files of its own language (a name with >= 2 C / C++ files and >= 2 Python files lists both)."""
    by = collections.defaultdict(lambda: collections.defaultdict(dict))
    for rel, d in index.items():
        for f in d["funcs"]:
            if f["kind"] != "function" or f["name"] in fh.CONVENTIONAL or f["name"].startswith("operator"):
                continue
            if d["lang"] == "py" and (f.get("ntok", 0) < 25 or len(f["name"]) < 4):
                continue
            local = bool(f.get("anon")) or d["lang"] == "py"
            key = f["name"] if local else f["qual"]
            by[key][d["lang"]].setdefault(rel, [f["line"], local])
            if not local:
                by[f["name"]][d["lang"]].setdefault(rel, [f["line"], local])
    out = {}
    for k, langs in by.items():
        files = {}
        for fs in langs.values():
            if len(fs) >= 2:
                files.update(fs)
        if files:
            out[k] = files
    return out


def body_state(index):
    return {"%s:%s" % k: sorted({x[0] for x in v}) for k, v in fh.body_groups(index, BODY_MIN_TOKENS, 2).items()}


ENV_LAMBDA = re.compile(r"auto\s+(\w+)\s*=\s*\[[^\]]*\]\s*\([^)]*(?:char|string)[^)]*\)\s*(?:->\s*bool\s*)?\{[^{}]{0,400}?getenv")


def env_state(index, root):
    """Small bool functions / lambdas that parse an env switch. Until src/util/env.h exists only the GENERIC parsers
    (taking the variable name as a parameter: envOff(name), envFlag(name, def)) count; once it exists every
    per-feature `fooOn()` that reads getenv itself counts too."""
    per_feature = os.path.exists(os.path.join(root, ENV_HOME))
    out = {}
    for rel, d in index.items():
        if d["lang"] != "c" or rel == ENV_HOME:  # the home itself is where getenv belongs
            continue
        for f in d["funcs"]:
            if f.get("calls_getenv") and re.search(r"\bbool\b", f.get("ret") or "") and f.get("ntok", 0) < 120:
                params = f["sig"][f["sig"].find("(") + 1:]
                if per_feature or re.search(r"\b(char|string|string_view)\b", params):
                    out["%s::%s" % (rel, f["name"])] = f["line"]
        if any(f.get("calls_getenv") for f in d["funcs"]):
            text = _read(os.path.join(root, rel))
            for m in ENV_LAMBDA.finditer(text):
                out["%s::%s" % (rel, m.group(1))] = text.count("\n", 0, m.start()) + 1
    return out


GETENV_CALL = re.compile(r"(?<![\w:.])(?:std::|SDL_)?getenv\s*\(")
GETENV_VAR = re.compile(r"(?:const\s+)?char\s*\*\s*(?:const\s+)?(\w+)\s*=\s*$")
ENV_INLINE_SKIP = (ENV_HOME, "tests/env_switch/")


def _value_tested(v, after):
    """the text after a `char *v = getenv(..)` tests or parses v's characters"""
    V = re.escape(v)
    return re.search(r"\b%s\s*\[|\*%s\s*(?:==|!=|<|>)\s*'|\b%s\s*(?:==|!=)\s*'|\b(?:std::)?(?:ato(?:i|l|ll|f)|strto\w+|strn?cmp|"
                     r"strcasecmp|_stricmp|sscanf)\s*\(\s*%s\b|std::string(?:_view)?\s*\(\s*%s\s*\)\s*(?:==|!=)" % (V, V, V, V, V),
                     after) is not None


def env_inline_lines(text):
    """line numbers of the getenv calls whose value is tested / parsed inline (see the env-inline rule)"""
    code = re.sub(r"//[^\n]*", lambda m: " " * len(m.group(0)), text)
    out = []
    for m in GETENV_CALL.finditer(code):
        depth, j = 0, m.end() - 1
        while j < len(code):
            if code[j] == "(":
                depth += 1
            elif code[j] == ")":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        tail = code[j + 1:j + 3].lstrip()
        head = code[max(0, m.start() - 40):m.start()]
        line_start = code.rfind("\n", 0, m.start()) + 1
        tested = tail.startswith("[") or re.search(r"(?:ato(?:i|l|ll|f)|strto\w+|strn?cmp|sscanf|std::string)\s*\(\s*$", head)
        if not tested:
            vm = GETENV_VAR.search(code[line_start:m.start()]) or \
                re.search(r"if\s*\(\s*(?:const\s+)?char\s*\*\s*(\w+)\s*=\s*$", code[line_start:m.start()])
            if vm:
                tested = _value_tested(vm.group(1), code[j + 1:j + 600])
        if tested:
            out.append(code.count("\n", 0, m.start()) + 1)
    return out


def env_inline_state(index, root):
    """{file: [lines]} of getenv values tested inline outside src/util/env.h (C / C++ files of the index)"""
    out = {}
    for rel, d in index.items():
        if d["lang"] != "c" or rel.startswith(ENV_INLINE_SKIP):
            continue
        text = _read(os.path.join(root, rel))
        if "getenv" not in text:
            continue
        lines = env_inline_lines(text)
        if lines:
            out[rel] = lines
    return out


def address_state(index):
    out = {}
    for rel, d in index.items():
        if not rel.startswith(ADDRESS_SCOPE) or rel in ADDRESS_HOMES:
            continue
        cnt = collections.Counter(k for k, _ in d.get("addrlits", []))
        if cnt:
            out[rel] = dict(sorted(cnt.items()))
    return out


_read = ci.text_or_empty  # a source file's text, "" when unreadable


_lines_cache = {}


def has_marker(root, rel, a, b):
    if rel not in _lines_cache:
        _lines_cache[rel] = _read(os.path.join(root, rel)).split("\n")
    lines = _lines_cache[rel]
    return any("dup-ok" in lines[i] for i in range(max(0, a - 4), min(len(lines), b)))


def enclosing(index, rel, line):
    best = None
    for f in index[rel]["funcs"]:
        if f["line"] <= line <= f.get("end", f["line"]) or f.get("head_line", f["line"]) <= line <= f.get("end", 0):
            if best is None or f["line"] > best["line"]:
                best = f
    return best


def members_text(index, members, n=5):
    t = "; ".join(where(index, x[0], x[1], x[2]) for x in members[:n])
    return t + ("; and %d more" % (len(members) - n) if len(members) > n else "")


def where(index, rel, a, b=None):
    f = enclosing(index, rel, (a + b) // 2 if b else a)  # the function holding most of the range
    loc = "%s:%d" % (rel, a) + (("-%d" % b) if b and b != a else "")
    return loc + ((" in %s()" % f["name"]) if f else "")


# ---- known-bad values -----------------------------------------------------------------------------------------------
def bad_value_note(key, root):
    """'WRONG ...' / 'STALE ...' for a literal key, or ''."""
    if key == "ram32":
        return "32 MB is not the guest RAM size: use PS2_RAM_SIZE (256 MB of address space)"
    if key == "0x00100000":
        return "the guest RAM floor of a copied inRam(): use the shared guest view (src/game/sa_guest.h)"
    try:
        import guestdb as db
        v = int(key, 16)
        w = db.wrong(v, "addr")
        if w:
            return "WRONG: " + w
        t = db.table_of(v, root)
        if t:
            return "STALE: original base of relocated table '%s': use %s" % (t[0], t[3].split(" = ")[0])
    except Exception:
        pass
    return ""


# ---- the gate -------------------------------------------------------------------------------------------------------
def current_state(index, root):
    classes = mark_shapes(clone_classes(index), index, root)
    return {
        "classes": classes,
        "same_name": same_name_state(index),
        "same_body": body_state(index),
        "env_helpers": env_state(index, root),
        "env_inline": env_inline_state(index, root),
        "addresses": address_state(index),
    }


def make_baseline(state, note):
    big = [c for c in state["classes"] if over_threshold(c)]
    return {
        "version": 1,
        "note": note,
        "params": {"window": WINDOW, "big": [BIG_TOKENS, BIG_COPIES], "wide": [WIDE_TOKENS, WIDE_COPIES],
                   "body_min_tokens": BODY_MIN_TOKENS, "keys_per_class": KEYS_PER_CLASS},
        "clones": [{"tokens": c["tokens"], "copies": c["copies"], "files": c["files"],
                    "where": ["%s:%d-%d" % (m[0], m[1], m[2]) for m in c["members"]][:6], "keys": c["keys"]} for c in big],
        "same_name": {k: sorted(v) for k, v in sorted(state["same_name"].items())},
        "same_body": dict(sorted(state["same_body"].items())),
        "env_helpers": sorted(state["env_helpers"]),
        "env_inline": {k: len(v) for k, v in sorted(state["env_inline"].items())},
        "addresses": dict(sorted(state["addresses"].items())),
    }


def changed_files(root):
    """Files this branch / working tree changed (vs the merge base with main, plus untracked): the 'new' side of a
    duplicate whose other copies are older. Empty outside git."""
    import subprocess

    def git(*args):
        try:
            r = subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True, timeout=20)
            return r.stdout.split("\n") if r.returncode == 0 else []
        except Exception:
            return []
    base = (git("merge-base", "HEAD", "main") or [""])[0].strip()
    out = set(git("diff", "--name-only", base or "HEAD")) | set(git("ls-files", "-o", "--exclude-standard"))
    return {f for f in out if f}


def pick_new(files, changed):
    """The files to blame among `files` (a sorted list) for a duplicate not in the baseline."""
    new = [f for f in files if f in changed]
    return new if new and len(new) < len(files) else (new[-1:] if new else files[1:])


def compare(state, base, index, root, changed=None):
    """-> (problems, notes). problems: [{rule, path, message}]"""
    problems, notes = [], []
    changed = changed_files(root) if changed is None else changed

    def add(rule, path, msg):
        problems.append({"rule": "dup-" + rule, "path": path, "message": msg})

    # clones
    key_to = {}
    for i, b in enumerate(base.get("clones", [])):
        for k in b["keys"]:
            key_to[k] = i
    seen = set()
    for c in state["classes"]:
        if not over_threshold(c):
            continue
        hit = {key_to[k] for k in c["keys"] if k in key_to}
        if hit:
            seen |= hit
            bfiles = set().union(*(base["clones"][i]["files"] for i in hit))
            bcopies = sum(base["clones"][i]["copies"] for i in hit)
            new_members = [m for m in c["members"] if m[0] not in bfiles]
            if new_members or c["copies"] > bcopies:
                cand = [m for m in new_members if m[0] in changed] or new_members or \
                    [m for m in c["members"] if m[0] in changed] or c["members"][-1:]
                m = cand[0]
                if has_marker(root, m[0], m[1], m[2]):
                    continue
                add("clone", "%s:%d" % (m[0], m[1]),
                    "one more copy (%d places, baseline %d) of a %d-token clone that already exists at %s. Call / extend "
                    "that code (or its shared home) instead of copying it." %
                    (c["copies"], bcopies, c["tokens"], members_text(index, [x for x in c["members"] if x is not m])))
            continue
        if any(has_marker(root, m[0], m[1], m[2]) for m in c["members"]):
            continue
        cand = [x for x in c["members"] if x[0] in changed]
        m = cand[-1] if cand else c["members"][-1]
        others = [x for x in c["members"] if x is not m]
        add("clone", "%s:%d" % (m[0], m[1]),
            "new duplicated code: %d tokens in %d places: %s. Move it into one function (a shared helper: "
            "tools/find_helper.py, docs/HELPERS.md) and call it." % (c["tokens"], c["copies"],
                                                                      members_text(index, [m] + others)))
    stale = len(base.get("clones", [])) - len(seen)
    if stale > 0:
        notes.append("%d baselined clone class(es) are gone: shrink the baseline (orchestrator: --update)" % stale)

    # same name
    bsn = base.get("same_name", {})
    for name, files in sorted(state["same_name"].items()):
        old = set(bsn.get(name, []))
        blame = set(files) - old if old else set(pick_new(sorted(files), changed))
        for rel, (line, local) in sorted(files.items()):
            if rel in old or rel not in blame:
                continue
            simple = name.split("::")[-1]
            if ci.HELPER_HOME.get(simple) == rel:
                continue
            others = [r for r in files if r != rel and r in old] or [r for r in files if r != rel]
            if not others:
                continue
            if has_marker(root, rel, line, line + 1):
                continue
            ex = []
            for r in others[:4]:
                ex.append("%s:%d" % (r, files[r][0]))
            home = ci.HELPER_HOME.get(simple)
            add("same-name", "%s:%d" % (rel, line),
                "`%s` is already defined in %d other file(s): %s%s. Reuse it%s; a new file-local copy drifts "
                "(tools/find_helper.py %s)." % (simple, len(files) - 1, ", ".join(ex), " ..." if len(others) > 4 else "",
                                                 (" via its home %s" % home) if home else " (or move it to a shared header)",
                                                 simple))
    stale_names = [n for n, fs in bsn.items() if len(set(fs) & set(state["same_name"].get(n, {}))) < len(fs)]
    if stale_names:
        notes.append("%d same-name entries lost a copy (good): shrink the baseline" % len(stale_names))

    # same body
    bsb = base.get("same_body", {})
    for key, files in sorted(state["same_body"].items()):
        old = set(bsb.get(key, []))
        new = [f for f in files if f not in old] if old else pick_new(files, changed)
        if not new or len(files) < 2:
            continue
        lang, h = key.split(":", 1)
        fns = [(rel, f) for rel in files for f in index[rel]["funcs"] if f.get("body_hash") == h]
        for rel in new:
            mine = [f for r, f in fns if r == rel]
            if not mine or ci.HELPER_HOME.get(mine[0]["name"]) == rel:
                continue
            if has_marker(root, rel, mine[0].get("head_line", mine[0]["line"]), mine[0]["line"] + 1):
                continue
            ex = ["%s:%d %s()" % (r, f["line"], f["name"]) for r, f in fns if r != rel][:4]
            add("same-body", "%s:%d" % (rel, mine[0]["line"]),
                "%s() has the same body (%d normalized tokens) as %s: a renamed copy. Call the existing one." %
                (mine[0]["name"], mine[0].get("ntok", 0), ", ".join(ex)))

    # env helpers
    old_env = set(base.get("env_helpers", []))
    existing = sorted(old_env)
    for key, line in sorted(state["env_helpers"].items()):
        if key in old_env:
            continue
        rel, name = key.split("::", 1)
        if rel == ENV_HOME or has_marker(root, rel, line, line + 1):
            continue
        add("env-helper", "%s:%d" % (rel, line),
            "%s() is one more getenv flag parser%s. Environment variables are read and parsed ONLY in %s (namespace "
            "sa_env: defaultOn / off / nonZero / is1 / flag / flagExact / equalsAny / intOr / strOr ...): call the rule "
            "the switch has always had instead of `std::getenv` + your own test; the copies disagreed on '', '00', "
            "'false'.%s" % (name, (" (%d baselined, e.g. %s)" % (len(existing), ", ".join(e.replace("::", " ") for e in existing[:3])))
                             if existing else "", ENV_HOME,
                             "" if os.path.exists(os.path.join(root, ENV_HOME)) else " (planned: create it rather than another copy)"))

    # env values tested inline (per file count; a baseline from before the rule has no "env_inline": notes only)
    if "env_inline" in base:
        bi = base["env_inline"]
        for rel, lines in sorted(state["env_inline"].items()):
            if len(lines) <= bi.get(rel, 0):
                continue
            line = lines[-1]
            if has_marker(root, rel, line, line + 1):
                continue
            add("env-inline", "%s:%d" % (rel, line),
                "a getenv value tested inline (%d here, baseline %d). Read environment variables through %s (sa_env: "
                "defaultOn / off / is1 / nonZero / flagExact / intOr / intClamped / doubleOr / optInt / optDouble / "
                "equalsAny / startsWith; rawValue / nonEmpty for a path), with the rule the switch has always had" %
                (len(lines), bi.get(rel, 0), ENV_HOME))
    elif state["env_inline"]:
        notes.append("env-inline: %d getenv values tested inline in %d files, not in the baseline yet (the next --update "
                     "adds them): %s" % (sum(len(v) for v in state["env_inline"].values()), len(state["env_inline"]),
                                         ", ".join(sorted(state["env_inline"])[:6])))

    # addresses
    ba = base.get("addresses", {})
    for rel, cnt in sorted(state["addresses"].items()):
        old = ba.get(rel, {})
        lits = index[rel].get("addrlits", [])
        for key, n in sorted(cnt.items()):
            if n <= old.get(key, 0):
                continue
            lines = [ln for k, ln in lits if k == key]
            line = lines[-1] if lines else 0
            if has_marker(root, rel, line, line + 1):
                continue
            bad = bad_value_note(key, root)
            if key.startswith("0x"):
                msg = ("new game address literal %s (%d here, baseline %d). Look it up (tools/guestfn.py %s) and take it "
                       "from %s (add it there with its source if missing), not as a literal" %
                       (key, n, old.get(key, 0), key, " / ".join(ADDRESS_HOMES)))
            else:
                msg = "new %s (%d here, baseline %d)" % (key, n, old.get(key, 0))
            if bad:
                msg += ". " + bad
            add("address", "%s:%d" % (rel, line), msg)
    return problems, notes


def baselined_bad(base, root):
    """Known-bad values that are still in the tree (baselined): reported, not failed."""
    out = []
    for rel, cnt in sorted(base.get("addresses", {}).items()):
        for key in cnt:
            note = bad_value_note(key, root)
            if note:
                out.append("%s: %s (%s)" % (rel, key, note))
    return out


def load_baseline(path):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


# ---- why each baselined entry may stay (tools/duplicates_reasons.json) -----------------------------------------------
# Every entry of the baseline carries a short reason: a data table, platform code that cannot compile here, a test
# stand-in, a reviewed false positive ... or "to migrate: <where it goes>". The gate fails on an entry without one, so
# nothing is grandfathered silently; --update keeps the reasons of the entries that stay and drops the rest.
REASON_SECTIONS = ("same_name", "same_body", "env_inline", "addresses")  # {entry key: reason}; clones: a list
MIGRATE = "to migrate"
MIN_REASON_WORDS = 3


def reasons_path(bpath):
    return os.path.join(os.path.dirname(bpath), "duplicates_reasons.json")


def load_reasons(path):
    r = load_baseline(path) or {}
    r.setdefault("clones", [])
    for s in REASON_SECTIONS:
        r.setdefault(s, {})
    return r


def reason_ok(text):
    """a reason is a short sentence: at least 3 words"""
    return len(re.findall(r"[A-Za-z][A-Za-z'-]+", text or "")) >= MIN_REASON_WORDS


def clone_reason(reasons, clone):
    """the reason of a baselined clone class: the reason entry sharing one of its window keys"""
    keys = set(clone.get("keys", []))
    for r in reasons.get("clones", []):
        if keys & set(r.get("keys", [])):
            return r.get("reason", "")
    return ""


def baseline_entries(base, reasons):
    """[(section, key, reason, label)] for every entry of the baseline (env_helpers: none may be baselined)."""
    out = []
    for c in base.get("clones", []):
        out.append(("clones", (c.get("keys") or [""])[0], clone_reason(reasons, c),
                    "%d-token clone x%d: %s" % (c.get("tokens", 0), c.get("copies", 0), ", ".join(c.get("where", [])[:3]))))
    for s in REASON_SECTIONS:
        for k, v in sorted(base.get(s, {}).items()):
            files = sorted(v) if isinstance(v, (list, dict)) else []
            label = k if s in ("env_inline", "addresses") else "%s: %s" % (k, ", ".join(files[:3]) + (" ..." if len(files) > 3 else ""))
            out.append((s, k, reasons.get(s, {}).get(k, ""), label))
    for e in base.get("env_helpers", []):
        out.append(("env_helpers", e, "", e))
    return out


def reason_problems(base, reasons, path_rel="tools/duplicates_reasons.json"):
    """dup-reason: a baselined entry without a reason sentence (an env helper may never be baselined)."""
    out = []
    for s, k, r, label in baseline_entries(base, reasons):
        if s == "env_helpers":
            out.append({"rule": "dup-reason", "path": path_rel, "message": "env helper %s is baselined: env switches are "
                        "parsed only in %s, no exceptions" % (k, ENV_HOME)})
        elif not reason_ok(r):
            out.append({"rule": "dup-reason", "path": path_rel,
                        "message": "baselined %s entry has no reason (%s): add a short sentence under \"%s\" (why it may "
                                   "stay: data table, platform-only code, test stand-in, reviewed false positive ...) or "
                                   "\"%s: <its home>\", or remove the copy" % (s, label, s, MIGRATE)})
    return out


def reason_counts(base, reasons):
    ents = [e for e in baseline_entries(base, reasons) if e[0] != "env_helpers"]
    mig = sum(1 for e in ents if e[2].lower().startswith(MIGRATE))
    return {"entries": len(ents), "to_migrate": mig, "kept": len(ents) - mig,
            "missing": sum(1 for e in ents if not reason_ok(e[2]))}


def carry_reasons(old_reasons, new_base, old_base=None, growth_reason=""):
    """The reasons file for a freshly written baseline: entries that stay keep their reason, gone ones are dropped,
    entries that are new or grew against old_base (only with --allow-growth) take growth_reason when they have none."""
    old_base = old_base or {}
    out = {"version": 1, "about": old_reasons.get("about", "why each entry of tools/duplicates_baseline.json may stay "
                                                           "(tools/check_duplicates.py fails on an entry without one)"),
           "clones": []}
    old_keys = {k for c in old_base.get("clones", []) for k in c["keys"]}
    for c in new_base.get("clones", []):
        grew = not (set(c["keys"]) & old_keys)
        r = clone_reason(old_reasons, c) or (growth_reason if grew else "")
        out["clones"].append({"where": c["where"][:2], "keys": c["keys"], "reason": r})
    for s in REASON_SECTIONS:
        out[s] = {}
        for k, v in sorted(new_base.get(s, {}).items()):
            ov = old_base.get(s, {}).get(k)
            grew = ov is None or (isinstance(v, (list, dict)) and bool(set(v) - set(ov))) or \
                (isinstance(v, int) and isinstance(ov, int) and v > ov)
            out[s][k] = old_reasons.get(s, {}).get(k) or (growth_reason if grew else "")
    return out


def write_json(path, obj):
    with open(path, "w", encoding="utf-8") as f:
        json.dump(obj, f, indent=1, sort_keys=False, ensure_ascii=False)
        f.write("\n")


# ---- skip markers -----------------------------------------------------------------------------------------------------
# A `dup` + `-ok: <reason>` comment skips a deliberate copy. The reason must be a sentence (>= 3 words), and the marker
# must sit on something the gate would report (a stale marker hides the next real copy pasted next to it).
DUP_OK = re.compile(r"dup-ok\b\s*(:?)\s*(.*)")


def dup_ok_markers(index, root):
    """[(rel, line, reason)] of the dup-ok markers in comments of the indexed files (strings and docstrings left out)"""
    out = []
    for rel in sorted(index):
        text = _read(os.path.join(root, rel))
        if "dup-ok" not in text:
            continue
        py = rel.endswith(".py")
        in_block = False
        for n, line in enumerate(text.split("\n"), 1):
            at = line.find("dup-ok")
            if py:
                hash_at = line.find("#")
                comment = 0 <= hash_at < at and line.count('"', 0, hash_at) % 2 == 0 and line.count("'", 0, hash_at) % 2 == 0
            else:
                before = line[:at] if at >= 0 else line
                comment = at >= 0 and (in_block or "//" in before or "/*" in before)
                # block comment state for the next line
                s = line
                while True:
                    if in_block:
                        e = s.find("*/")
                        if e < 0:
                            break
                        in_block, s = False, s[e + 2:]
                    else:
                        b, l2 = s.find("/*"), s.find("//")
                        if b < 0 or (0 <= l2 < b):
                            break
                        in_block, s = True, s[b + 2:]
            if at < 0 or not comment:
                continue
            m = DUP_OK.match(line[at:])
            reason = m.group(2).replace("*/", "").strip() if m and m.group(1) else ""
            out.append((rel, n, reason))
    return out


def finding_spans(state, index):
    """{rel: [(first, last)]}: the lines a dup-ok marker must fall in to skip a finding of `state` (no baseline)"""
    spans = collections.defaultdict(list)
    for c in state["classes"]:
        if over_threshold(c):
            for m in c["members"]:
                spans[m[0]].append((m[1] - 3, m[2]))
    for files in state["same_name"].values():
        for rel, (line, _) in files.items():
            spans[rel].append((line - 3, line + 1))
    for key, files in state["same_body"].items():
        h = key.split(":", 1)[1]
        for rel in files:
            for f in index[rel]["funcs"]:
                if f.get("body_hash") == h:
                    spans[rel].append((f.get("head_line", f["line"]) - 3, f["line"] + 1))
    for key, line in state["env_helpers"].items():
        spans[key.split("::", 1)[0]].append((line - 3, line + 1))
    for rel, lines in state["env_inline"].items():
        spans[rel] += [(ln - 3, ln + 1) for ln in lines]
    for rel in state["addresses"]:
        spans[rel] += [(ln - 3, ln + 1) for _, ln in index[rel].get("addrlits", [])]
    return spans


def marker_report(index, root, state):
    """[(rel, line, reason, active)]: every dup-ok marker, whether it skips a finding"""
    spans = finding_spans(state, index)
    return [(rel, n, r, any(a <= n <= b for a, b in spans.get(rel, ()))) for rel, n, r in dup_ok_markers(index, root)]


def marker_problems(markers):
    out = []
    for rel, n, r, active in markers:
        if not reason_ok(r):
            out.append({"rule": "dup-ok-reason", "path": "%s:%d" % (rel, n),
                        "message": "a dup-ok marker without a reason sentence (%r): write `dup-ok: <why this copy must "
                                   "stay>` (>= %d words) or remove the copy" % (r, MIN_REASON_WORDS)})
        elif not active:
            out.append({"rule": "dup-ok-stale", "path": "%s:%d" % (rel, n),
                        "message": "a dup-ok marker that skips nothing (no clone / same-name / same-body / env / address "
                                   "finding at it): remove it, or it hides the next copy pasted here (reason: %s)" % r})
    return out


def check(root=ROOT, baseline=None, cache=True, index=None):
    """-> (problems, notes, stats). Used by tools/check_platform_rules.py."""
    t0 = time.time()
    bpath = baseline or os.path.join(root, "tools", "duplicates_baseline.json")
    base = load_baseline(bpath)
    index = index if index is not None else ci.load(root, cache=cache)
    state = current_state(index, root)
    if base is None:
        return ([{"rule": "dup-baseline", "path": "tools/duplicates_baseline.json",
                  "message": "missing or unreadable: python3 tools/check_duplicates.py --update"}], [], {})
    problems, notes = compare(state, base, index, root)
    reasons = load_reasons(reasons_path(bpath))
    problems += reason_problems(base, reasons, os.path.relpath(reasons_path(bpath), root))
    problems += marker_problems(marker_report(index, root, state))
    rc = reason_counts(base, reasons)
    if rc["to_migrate"]:
        notes.append("%d of %d baselined entries are marked '%s' (--list-reasons)" % (rc["to_migrate"], rc["entries"], MIGRATE))
    big = [c for c in state["classes"] if over_threshold(c)]
    stats = {"files": len(index), "tokens": sum(len(d["ntoks"]) for d in index.values()), "classes": len(state["classes"]),
             "classes_over_threshold": len(big), "shape_exempt": sum(1 for c in state["classes"] if c.get("shape")),
             "baseline_classes": len(base.get("clones", [])),
             "baseline_entries": rc["entries"], "to_migrate": rc["to_migrate"], "reasons_missing": rc["missing"],
             "seconds": round(time.time() - t0, 1)}
    return problems, notes, stats


def growth(old, new):
    """Entries of `new` that `old` does not have (an --update that adds these grows the baseline)."""
    g = []
    oldkeys = {k for c in old.get("clones", []) for k in c["keys"]}
    g += ["clone %s" % ", ".join(c["where"][:2]) for c in new["clones"] if not (set(c["keys"]) & oldkeys)]
    for n, fs in new["same_name"].items():
        # the helper's designated home joining its copies is where they move to, not growth
        extra = set(fs) - set(old.get("same_name", {}).get(n, [])) - {ci.HELPER_HOME.get(n.split("::")[-1])}
        if extra:
            g.append("same-name %s: %s" % (n, ", ".join(sorted(extra))))
    for k, fs in new["same_body"].items():
        extra = set(fs) - set(old.get("same_body", {}).get(k, []))
        if extra:
            g.append("same-body %s" % ", ".join(sorted(extra)))
    g += ["env-helper %s" % e for e in new["env_helpers"] if e not in old.get("env_helpers", [])]
    if "env_inline" in old:  # the first --update with the rule records today's leftovers (not growth)
        g += ["env-inline %s" % rel for rel, n in new.get("env_inline", {}).items() if n > old["env_inline"].get(rel, 0)]
    for rel, cnt in new["addresses"].items():
        for k, n in cnt.items():
            if n > old.get("addresses", {}).get(rel, {}).get(k, 0):
                g.append("address %s %s" % (rel, k))
    return g


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--update", action="store_true", help="rewrite the baseline from the tree")
    ap.add_argument("--allow-growth", action="store_true", help="with --update: accept new entries (needs --reason)")
    ap.add_argument("--reason", default="", help="with --update --allow-growth: the reason recorded for every new entry "
                                                 "(a sentence; '%s: <home>' when it is to be removed later)" % MIGRATE)
    ap.add_argument("--list-reasons", nargs="?", const="all", metavar="SECTION",
                    help="every baselined entry with its reason (SECTION: clones, same_name, same_body, env_inline, "
                         "addresses, migrate, missing)")
    ap.add_argument("--list-dup-ok", action="store_true", help="every dup-ok marker with its reason and whether it skips a finding")
    ap.add_argument("--note", default="", help="with --update: where the baseline was generated from")
    ap.add_argument("--baseline", default=None)
    ap.add_argument("--root", default=ROOT)
    ap.add_argument("--no-cache", action="store_true")
    ap.add_argument("--list-classes", type=int, metavar="N", help="print the N biggest current clone classes")
    ap.add_argument("--list-shape-exempt", action="store_true",
                    help="the clone classes left out as different-data tables (shape_exempt), with their copies")
    ap.add_argument("--known-bad", action="store_true", help="list WRONG / STALE values still in the tree (baselined)")
    a = ap.parse_args()
    root = os.path.abspath(a.root)
    bpath = a.baseline or os.path.join(root, "tools", "duplicates_baseline.json")
    t0 = time.time()
    index = ci.load(root, cache=not a.no_cache)
    rpath = reasons_path(bpath)
    if a.list_reasons:
        base = load_baseline(bpath) or {}
        reasons = load_reasons(rpath)
        sec = a.list_reasons
        n = 0
        for s, k, r, label in baseline_entries(base, reasons):
            if sec not in ("all", s) and not (sec == "migrate" and r.lower().startswith(MIGRATE)) and \
                    not (sec == "missing" and not reason_ok(r)):
                continue
            print("[%s] %s\n    %s" % (s, label, r or "(NO REASON)"))
            n += 1
        rc = reason_counts(base, reasons)
        print("%d listed; baseline: %d entries, %d kept with a reason, %d '%s', %d without a reason" %
              (n, rc["entries"], rc["kept"], rc["to_migrate"], MIGRATE, rc["missing"]))
        return 0
    if a.list_dup_ok:
        ms = marker_report(index, root, current_state(index, root))
        for rel, n, r, active in ms:
            print("%s:%d  %s%s" % (rel, n, r or "(NO REASON)", "" if active else "   [STALE: skips nothing]"))
        bad = marker_problems(ms)
        print("%d dup-ok marker(s), %d without a reason, %d stale" %
              (len(ms), sum(1 for p in bad if p["rule"] == "dup-ok-reason"), sum(1 for p in bad if p["rule"] == "dup-ok-stale")))
        return 1 if bad else 0
    if a.list_shape_exempt:
        ex = [c for c in current_state(index, root)["classes"] if c.get("shape")]
        for c in ex:
            print("%5d tok x%d  %s\n    %s" % (c["tokens"], c["copies"], " | ".join("%s:%d-%d" % m[:3] for m in c["members"][:6]),
                                             c["shape"]))
        print("%d clone class(es) left out as different-data tables" % len(ex))
        return 0
    if a.update or a.list_classes:
        state = current_state(index, root)
        if a.list_classes:
            for c in state["classes"][:a.list_classes]:
                print("%5d tok x%d%s  %s" % (c["tokens"], c["copies"],
                                             " *" if over_threshold(c) else " s" if c.get("shape") else "  ",
                                             " | ".join("%s:%d-%d" % m[:3] for m in c["members"][:4])))
            if not a.update:
                return 0
        new = make_baseline(state, a.note or "generated %s" % time.strftime("%Y-%m-%d"))
        old = load_baseline(bpath)
        g = growth(old, new) if old is not None else []
        if g and not a.allow_growth:
            print("refusing to grow the baseline (%d new entr%s; fix them, or --allow-growth --reason '...' after review):" %
                  (len(g), "y" if len(g) == 1 else "ies"))
            for x in g[:40]:
                print("  " + x)
            return 1
        if g and not reason_ok(a.reason):
            print("--allow-growth needs --reason '<a sentence>' (recorded in %s for the %d new entr%s; '%s: <home>' "
                  "when they are to be removed later)" % (os.path.relpath(rpath, root), len(g), "y" if len(g) == 1 else "ies",
                                                          MIGRATE))
            for x in g[:40]:
                print("  " + x)
            return 1
        old_reasons = load_reasons(rpath)
        new_reasons = carry_reasons(old_reasons, new, old, a.reason if g else "")
        write_json(bpath, new)
        write_json(rpath, new_reasons)
        rc = reason_counts(new, new_reasons)
        print("wrote %s: %d clone classes, %d same-name helpers, %d same-body groups, %d env helpers, %d files with "
              "address literals (%.1f s)" % (os.path.relpath(bpath, root), len(new["clones"]), len(new["same_name"]),
                                             len(new["same_body"]), len(new["env_helpers"]), len(new["addresses"]),
                                             time.time() - t0))
        print("wrote %s: %d reasons (%d '%s'), %d entries still without one (the gate fails until they have one)" %
              (os.path.relpath(rpath, root), rc["entries"] - rc["missing"], rc["to_migrate"], MIGRATE, rc["missing"]))
        return 0
    problems, notes, stats = check(root, bpath, index=index)
    if a.json:
        print(json.dumps({"ok": not problems, "problems": problems, "notes": notes, "stats": stats}, indent=1))
    else:
        for p in problems:
            print("[%s] %s: %s" % (p["rule"], p["path"], p["message"]))
        for n in notes:
            print("note: " + n)
        if a.known_bad:
            base = load_baseline(bpath) or {}
            for x in baselined_bad(base, root):
                print("known bad (baselined): " + x)
        print("duplicates: %s (%d files, %d clone classes, %d over the threshold (+%d different-data tables left out), "
              "%d baselined; %d baselined entries, %d '%s'; %.1f s)" %
              ("ok" if not problems else "%d problem(s)" % len(problems), stats.get("files", 0), stats.get("classes", 0),
               stats.get("classes_over_threshold", 0), stats.get("shape_exempt", 0), stats.get("baseline_classes", 0), stats.get("baseline_entries", 0),
               stats.get("to_migrate", 0), MIGRATE, time.time() - t0))
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
