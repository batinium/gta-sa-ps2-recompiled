#!/usr/bin/env python3
"""The Look choice (PS2 / PC-like / My own; src/settings/look.h, docs/SETTINGS.md "Look"), checked without a game run.

    python3 tools/look_check.py [--exe build/sa]

Builds tests/look/look_check.cpp with this computer's C++ compiler and runs it: each look sets exactly its table, My own comes
back, raised distances are not lowered, environment locks are respected, an old sa.ini changes nothing, the launcher's side
(sa.ini as text) and the game's side (the real settings registry) read each other's files. --exe also reads
`sa --dump-settings-json` (no window, no disc): the game's rows have the table's defaults, every value a look sets is one the row
offers, and the two old preset rows are hidden but still there. Exits non-zero on a failure.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import f2_layout_check  # noqa: E402
import headless  # noqa: E402

SOURCES = ["tests/look/look_check.cpp", "src/settings/look.cpp", "src/settings/look_registry.cpp", "src/settings/settings.cpp",
           "src/settings/profiles.cpp", "src/platform/touch/touch_json.cpp"]
OLD_INI = "defaults.version=2\niso=/x.iso\ndisplay.scale=30\n"
LOOK_VALUES = {"graphics.motion_blur": (0, 1), "graphics.heat_haze": (0, 1), "graphics.glow": (0, 1), "graphics.film_grain": (0, 1),
               "display.aniso": (0, 2, 8), "display.msaa": (1, 4), "graphics.lod_distance": (100, 125),
               "graphics.view_distance": (100, 125), "graphics.foliage_distance": (100,), "graphics.light_distance": (100, 300),
               "graphics.distant_lights": (0,), "graphics.dither": (1,)}


def headless_tests():
    exe = headless.build_test("look_check", SOURCES, includes=("tests",), incremental=False)
    failed = subprocess.call([exe]) != 0
    with tempfile.TemporaryDirectory(prefix="look_check_") as d:
        env = {k: v for k, v in os.environ.items() if not re.match(r"SA_|PS2X_", k)}
        for name, ini, text, extra in (("old", "old.ini", OLD_INI, {}), ("new", "new.ini", "", {}), ("again", "new.ini", None, {}),
                                       ("card", "card.ini", "", {}), ("locked", "locked.ini", "", {"SA_HEAT_HAZE": "0"})):
            path = os.path.join(d, ini)
            if text is not None:
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text)
            print("-- registry: " + name, flush=True)
            failed |= subprocess.call([exe, "registry", name, path], env=dict(env, **extra)) != 0
    return failed


def game(exe):
    rows = {s["key"]: s for s in f2_layout_check.dump(exe)}
    with open(os.path.join(headless.ROOT, "src", "settings", "look.cpp"), encoding="utf-8") as f:
        table = re.findall(r'\{"([a-z_.]+)", "([A-Z0-9_]+)", (\d+), (\d+)(?:, (\d+), (\d+))?\}', f.read())
    bad = []
    if sorted(t[0] for t in table) != sorted(LOOK_VALUES):
        bad.append("the table in look.cpp and this check list different settings")
    for key, env, default, _, legacy, _ in table:
        s = rows.get(key)
        if not s:
            bad.append("no row " + key)
            continue
        if (s["default"], s["env"], s["legacyDefault"]) != (int(default), env, int(legacy or -1)):
            bad.append("%s: default / env / old default %s differ from the table" % (key, (s["default"], s["env"], s["legacyDefault"])))
        offered = [c["value"] for c in s["choices"]] or [0, 1]
        bad += ["%s: a look sets %d, the row offers %s" % (key, v, offered) for v in LOOK_VALUES.get(key, ()) if v not in offered]
    if "graphics.look" not in rows or rows["graphics.look"]["hidden"] or (rows["graphics.look"]["f2Category"], rows["graphics.look"]["f2Sub"]) != ("Graphics", "Quality and speed"):
        bad.append("the Look row is not in Graphics > Quality and speed")
    for k in ("presets.authentic", "presets.balanced"):
        if not rows.get(k, {}).get("hidden"):
            bad.append(k + " must be registered and hidden")
    for b in bad:
        print("FAIL " + b)
    print("look: %d rows of the game checked, %d findings" % (len(table), len(bad)))
    return bool(bad)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", help="also check this game's settings registry")
    a = ap.parse_args()
    failed = headless_tests()
    if a.exe:
        failed |= game(a.exe)
    print("look_check: " + ("FAILED" if failed else "passed"))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
