#!/usr/bin/env python3
"""Checks the platform rules (docs/PLATFORM_RULES.md): shared logic stays in src/, platform folders stay thin shims.

    python3 tools/check_platform_rules.py          report, exit 1 on a violation
    python3 tools/check_platform_rules.py --json   the same as JSON

Plain text checks of the source tree (no build, no network), meant to be stable:
  1. shim size: a Java / Kotlin / Objective-C / Swift file in a platform folder (android/, ios/, src/ios/, launcher's
     platform code excluded) longer than SHIM_LINES lines;
  2. duplicated layout data: a touch control id from src/platform/touch/layouts/*.json (e.g. "WEAPON_PREV") as a string
     in a platform folder;
  3. raw input: SDL's keyboard / mouse / gamepad / finger reads (case SDL_EVENT_..., SDL_Get...State) in src/ outside
     src/platform/ (all input goes through the platform layer and its input router);
  4. layout schema: every layouts/*.json parses, has no duplicate keys, no duplicate control / group / context ids;
  5. tests: every subsystem folder under src/platform/ has a desktop test folder tests/<name>/;
  6. offline manifest: launcher/data/offline_manifest.json agrees with the tools' pins and the generated docs/OFFLINE_SETUP.md /
     launcher/model/offline_data.h (tools/gen_offline_setup.py --check).
  7. duplicates (tools/check_duplicates.py): no new clone, no new copy of an existing helper (same name / same body),
     no new env-flag parser, no new hard-coded game address in src/game / src/debug (baseline:
     tools/duplicates_baseline.json, it only shrinks). --no-duplicates (or SA_DUPCHECK=0) skips this rule (e.g. for a quick look).
  8. <cmath>: a .cpp of src/, launcher/ or games/ that calls std::hypot, std::sqrt ... has the header, itself or through our own headers. Apple's
     and Windows' library bring it along by chance, the Linux AppImage's (libstdc++) does not: the game did not compile there.
  9. swallowed statement: an `if (...)` line without a body whose next line, not indented deeper, is another if / for / while /
     return: that line became its body (a leftover debug line switched a guard of the renderer off for a month; no compiler warns).
The platform folders and the grandfathered files, with the reason, are in tools/games/<game>.json (platform_dirs, platform_allow); the list should only shrink.
"""
import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import games  # noqa: E402  each game's lists (tools/games/*.json)
from parked import is_parked  # noqa: E402  tools/parked_paths.txt: folders not yet ported onto the shared code
SHIM_LINES = 400
PLATFORM_DIRS = games.check_list("platform_dirs", root=ROOT)
SHIM_EXT = (".java", ".kt", ".m", ".mm", ".swift")

# path (relative, '/') -> why it may break a rule for now; the lists are each game's own. Shrink them; do not grow them.
ALLOW = games.check_list("platform_allow", {}, ROOT)

RAW_INPUT = re.compile(r"case\s+SDL_EVENT_(FINGER|KEY|MOUSE|GAMEPAD|JOYSTICK)_|\bSDL_Get(KeyboardState|MouseState|GamepadButton|GamepadAxis)\s*\(")
RAW_INPUT_OK = ("src/platform/", "src/android/")  # the platform layer and Android's native shim


def rel(path):
    return os.path.relpath(path, ROOT).replace(os.sep, "/")


def files_under(folder, exts):
    base = os.path.join(ROOT, folder)
    if not os.path.isdir(base):
        return []
    out = []
    for dirpath, dirnames, filenames in os.walk(base):
        dirnames[:] = [d for d in dirnames if d not in ("build", ".gradle", ".cxx", "generated", "DerivedData")]
        out += [os.path.join(dirpath, f) for f in filenames if f.endswith(exts)]
    return sorted(f for f in out if not is_parked(rel(f), "platform_rules"))  # parked folders (tools/parked_paths.txt) wait for their port stage


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def no_dup_pairs(pairs):
    keys = [k for k, _ in pairs]
    dups = sorted({k for k in keys if keys.count(k) > 1})
    if dups:
        raise ValueError("duplicate keys: " + ", ".join(dups))
    return dict(pairs)


def strip_comments(text):
    return "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("//"))


MATH = re.compile(r"\bstd::(hypot|sqrt|cbrt|sin|cos|tan|asin|acos|atan2?|floor|ceil|trunc|l?l?round|fmod|pow|exp2?|log(?:2|10)?|fabs|isfinite|isnan|isinf|copysign)\s*\(")
BRINGS_MATH = re.compile(r"(?m)^\s*#\s*include\s*<(cmath|math\.h|complex|random)>")  # in libstdc++
OWN_INCLUDE = re.compile(r'(?m)^\s*#\s*include\s*"([^"]+)"')
INCLUDE_ROOTS = ("src", "launcher", "games", "third_party/PS2Recomp/ps2xRuntime/include", "third_party/PS2Recomp/ps2xRuntime/host_include", "")


def brings_math(path, known):
    """Does the file, or a header of ours that it includes, include <cmath>?"""
    if path not in known:
        known[path] = False  # a circle of headers ends here
        text = read(path)
        near = [os.path.join(d, name) for name in OWN_INCLUDE.findall(text) for d in [os.path.dirname(path)] + [os.path.join(ROOT, r) for r in INCLUDE_ROOTS]]
        known[path] = bool(BRINGS_MATH.search(text)) or any(brings_math(os.path.normpath(p), known) for p in near if os.path.isfile(p))
    return known[path]


def missing_math(folders=("src", "launcher", "games")):
    known = {}
    for path in (f for folder in folders for f in files_under(folder, (".cpp",))):
        found = MATH.search(strip_comments(read(path)))
        if found and not brings_math(path, known):
            yield rel(path), "calls std::%s without <cmath>: it does not compile on Linux" % found[1]


BARE_IF = re.compile(r"^([ \t]*)(?:else )?if (?:constexpr )?\(.*\)[ \t]*(?://.*)?\n(?:[ \t]*(?://.*)?\n)*([ \t]*)(?:if|for|while|return)\b", re.M)
CODE_DIRS = ("src", "games", "launcher", "third_party/PS2Recomp/ps2xRuntime/src", "third_party/PS2Recomp/ps2xRuntime/include",
             "third_party/PS2Recomp/ps2xRuntime/host_include")


def swallowed(text):
    """The line numbers of an `if (...)` whose body is, by its indentation, the next statement and not meant to be."""
    out = []
    for m in BARE_IF.finditer(text):
        line = re.sub(r"//.*", "", re.sub(r'"(\\.|[^"\\])*"|\'(\\.|[^\'\\])\'', "", m.group(0).split("\n")[0]))
        depth = [line.count("(", 0, i) - line.count(")", 0, i) for i in range(line.find("(") + 1, len(line.rstrip()) + 1)]
        whole = depth[-1] == 0 and 0 not in depth[:-1]  # the condition's bracket closes at the line's end: no body on it
        if whole and len(m.group(2).expandtabs(4)) <= len(m.group(1).expandtabs(4)):
            out.append(text.count("\n", 0, m.start()) + 1)
    return out


def check(duplicates=True):
    problems = []

    def add(rule, path, message):
        problems.append({"rule": rule, "path": path, "message": message})

    # 4. the layout schema (and the ids rule 2 looks for)
    control_ids = set()
    for path in sorted(glob.glob(os.path.join(ROOT, "src/platform/touch/layouts/*.json"))):
        try:
            data = json.loads(strip_comments(read(path)), object_pairs_hook=no_dup_pairs)
        except ValueError as e:
            add("schema", rel(path), str(e))
            continue
        if data.get("schema") != "sa-touch-layout" or not isinstance(data.get("version"), int):
            add("schema", rel(path), 'needs "schema": "sa-touch-layout" and an integer "version"')
        for section in ("controls", "groups", "contexts"):
            ids = [item.get("id") for item in data.get(section, [])]
            dups = sorted({i for i in ids if ids.count(i) > 1})
            if dups:
                add("schema", rel(path), "%s: duplicate ids %s" % (section, ", ".join(map(str, dups))))
        control_ids |= {c.get("id") for c in data.get("controls", []) if c.get("id")}

    # 1. + 2. platform folders: thin shims, no layout data
    id_pattern = re.compile(r'"(%s)"' % "|".join(sorted(map(re.escape, control_ids)))) if control_ids else None
    for folder in PLATFORM_DIRS:
        for path in files_under(folder, SHIM_EXT):
            r = rel(path)
            if r in ALLOW:
                continue
            text = read(path)
            lines = text.count("\n") + 1
            if lines > SHIM_LINES:
                add("shim-size", r, "%d lines (a platform shim stays under %d: move the logic to src/)" % (lines, SHIM_LINES))
            if id_pattern:
                m = id_pattern.search(text)
                if m:
                    add("layout-data", r, "touch control id %s: the layout lives in src/platform/touch/layouts/" % m.group(0))

    # 3. raw input outside the platform layer
    for path in files_under("src", (".cpp", ".h", ".mm", ".m")):
        r = rel(path)
        if r.startswith(RAW_INPUT_OK) or r in ALLOW:
            continue
        for n, line in enumerate(read(path).splitlines(), 1):
            if line.lstrip().startswith("//"):
                continue
            if RAW_INPUT.search(line):
                add("raw-input", "%s:%d" % (r, n), "reads SDL input directly: go through platform.h / platform/input_router.h")

    # 8. <cmath> where its functions are called
    for path, message in missing_math():
        add("cmath", path, message)

    # 9. an if that took the next statement as its body
    for folder in CODE_DIRS:
        for path in files_under(folder, (".cpp", ".h", ".mm", ".m", ".inl")):
            for n in swallowed(read(path)):
                add("swallowed", "%s:%d" % (rel(path), n), "this if has no body of its own: the next statement became it (braces, or indent it)")

    # 5. a desktop test per platform subsystem
    pdir = os.path.join(ROOT, "src/platform")
    for name in sorted(os.listdir(pdir)) if os.path.isdir(pdir) else []:
        if os.path.isdir(os.path.join(pdir, name)) and not os.path.isdir(os.path.join(ROOT, "tests", name)):
            add("tests", "src/platform/" + name, "no desktop test folder tests/%s/" % name)
    # 5. [exit] every overlay screen has Back / Close, B / Start / Esc (tools/overlay_exits_check.py)
    try:
        import overlay_exits_check as oec
        for message in oec.audit()[2]:
            add("overlay-exit", "src/", message)
    except Exception as e:  # a broken checker must not hide the other rules
        add("overlay-exit", "tools/overlay_exits_check.py", "not run: %s" % e)
    # 6. [dup] duplicates and game addresses (tools/check_duplicates.py)
    if duplicates and os.environ.get("SA_DUPCHECK", "1") != "0":
        try:
            import check_duplicates as cdup
            for p in cdup.check(ROOT)[0]:
                add(p["rule"], p["path"], p["message"])
        except Exception as e:  # a broken checker must not hide the other rules
            add("dup", "tools/check_duplicates.py", "not run: %s" % e)

    # 6. [offline] the manual-setup manifest (launcher/data/offline_manifest.json) agrees with the pins the tools download by and
    #    with docs/OFFLINE_SETUP.md and launcher/model/offline_data.h (tools/gen_offline_setup.py --check)
    try:
        import gen_offline_setup as gos
        entries = gos.load()
        for message in gos.problems_in(entries) or gos.pins_problems(entries):
            add("offline-manifest", "launcher/data/offline_manifest.json", message)
        for path, text in ((gos.DOC, gos.doc_text(entries)), (gos.HEADER, gos.header_text(entries))):
            if gos.read(path) != text:
                add("offline-manifest", rel(path), "out of date: run python3 tools/gen_offline_setup.py")
    except Exception as e:
        add("offline-manifest", "tools/gen_offline_setup.py", "not run: %s" % e)

    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--no-duplicates", action="store_true", help="leave rule 7 out")
    a = ap.parse_args()
    problems = check(not a.no_duplicates)
    if a.json:
        print(json.dumps({"ok": not problems, "problems": problems, "allowed": ALLOW}))
    else:
        for p in problems:
            print("[%s] %s: %s" % (p["rule"], p["path"], p["message"]))
        print("platform rules: %s (%d grandfathered file(s) in ALLOW)" %
              ("ok" if not problems else "%d problem(s)" % len(problems), len(ALLOW)))
    sys.exit(0 if not problems else 1)


if __name__ == "__main__":
    main()
