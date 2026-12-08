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
     tools/duplicates_baseline.json, it only shrinks). SA_DUPCHECK=0 skips this rule (e.g. for a quick look).
Grandfathered files are listed in ALLOW with the reason; the list should only shrink.
"""
import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
SHIM_LINES = 400
PLATFORM_DIRS = ["android", "ios", "src/ios"]
SHIM_EXT = (".java", ".kt", ".m", ".mm", ".swift")

# path (relative, '/') -> why it may break a rule for now. Shrink this list; do not grow it.
ALLOW = {
    "android/app/src/main/java/io/github/batinium/sarecomp/TouchControls.java":
        "retired Java touch overlay, kept as a fallback until the native controls are verified on phones",
    "android/app/src/main/java/io/github/batinium/sarecomp/TouchLayout.java":
        "retired Java touch layout (the fallback's), to be deleted with TouchControls.java",
    "android/app/src/test/java/io/github/batinium/sarecomp/TouchLayoutCheck.java":
        "the retired Java layout's check, to be deleted with TouchLayout.java",
}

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
    return sorted(out)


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


def check():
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
    if os.environ.get("SA_DUPCHECK", "1") != "0":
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
    a = ap.parse_args()
    problems = check()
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
