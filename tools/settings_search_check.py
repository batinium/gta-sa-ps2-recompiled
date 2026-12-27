#!/usr/bin/env python3
"""The search of the settings menu (src/ui/settings_search.cpp, docs/SETTINGS.md "Search"), without a window or a game run.

    python3 tools/settings_search_check.py [--exe build/sa]... [--rows NAME FILE]... [--find TEXT]

Builds tests/settings_search with this computer's C++ compiler and checks the rules: capitals, accents, the order of the results,
typing errors, old names. Then "what a player types -> the setting that must be among the first three" on the rows of every game that
is built here (`--dump-settings-json`: San Andreas and the Stories; Bully has none). --rows: a file with the answer of the control
command `menu searchrows`, for any game. --find shows the results for a text and checks nothing. Exits non-zero on a failure, 77 when no
game's rows were there to check.
"""
import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import f2_layout_check  # noqa: E402
import headless  # noqa: E402

SOURCES = ["tests/settings_search/settings_search_check.cpp", "src/ui/settings_search.cpp", "src/ui/settings_search_words.cpp"]
GAMES = (("San Andreas", "build/sa"), ("Vice City Stories", "build/stories/vcs"), ("Liberty City Stories", "build/stories/lcs/lcs"))
# rows of the menu's first page that are not in the registry (menu_host.h sessionRows, settings_menu.cpp)
FIRST_PAGE = [("page:Customize screen", "Customize screen"), ("game.saves_page", "Saves"), ("game.multiplayer_page", "Multiplayer"), ("game.achievements_page", "Achievements"), ("game.exit", "Quit the game")]


def menu_rows(settings):
    """A dump's visible rows as the lines the test reads."""
    def clean(text):
        return " ".join(str(text).split())
    out = ["\t".join((key, label, "", "", "", "0")) for key, label in FIRST_PAGE]
    for s in settings:
        if s["hidden"]:
            continue
        path = [p for p in (s["f2Category"], s["f2Sub"], s["f2Group"]) if p]
        out.append("\t".join((s["key"], clean(s.get("f2Label") or s["label"]), clean(s["help"]), "\x1f".join(clean(c["label"]) for c in s["choices"]),
                              "\x1f".join(path), "1" if s["f2Sub"] == "Advanced" or s["f2Category"] == "Support" else "0")))
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", action="append")
    ap.add_argument("--rows", nargs=2, action="append", default=[], metavar=("NAME", "FILE"))
    ap.add_argument("--find")
    args = ap.parse_args()
    test = headless.build_test("settings_search_check", SOURCES, deps=["src/ui/settings_search.h", "src/ui/settings_search_view.h", "src/ui/gametext.h", "src/util/str.h"])
    failed = subprocess.call([test]) != 0
    games = [(e, e) for e in args.exe] if args.exe else GAMES
    ran = 0
    with tempfile.TemporaryDirectory(prefix="settings_search_") as d:
        files = [tuple(r) for r in args.rows]
        for name, exe in games:
            path = os.path.join(headless.ROOT, exe + (".exe" if os.name == "nt" else ""))
            if not os.path.isfile(path):
                print("%s: NOT RUN, %s is not built" % (name, exe))
                continue
            files.append((name, os.path.join(d, "rows%d.txt" % len(files))))
            with open(files[-1][1], "w", encoding="utf-8", newline="\n") as f:
                f.write(menu_rows(f2_layout_check.dump(path)["settings"]))
        for name, path in files:
            ran += 1
            sys.stdout.flush()
            if args.find:
                print("-- " + name, flush=True)
                subprocess.call([test, "find", path, args.find])
            else:
                failed |= subprocess.call([test, "rows", name, path]) != 0
    if failed:
        return 1
    return 0 if ran else 77


if __name__ == "__main__":
    sys.exit(main())
