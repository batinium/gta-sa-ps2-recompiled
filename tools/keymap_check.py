#!/usr/bin/env python3
"""The keyboard map's rules (tests/keymap/keymap_check.cpp, src/game/sa_keymap_core.*, docs/CONTROLS.md "Keyboard map"): builds the
plain C++ owner resolution and key layout with this computer's C++ compiler - no SDL, no game, no settings (the inputs are written in
the test) - and runs it: who owns each key under the Tool keys modes Off / Chord / Plain, mod clashes, the picture's cells and the
step from key to key.

    python3 tools/keymap_check.py

The live half (the registries, the page) is `keymap` over the control channel, checked in a hidden run by
`python3 tools/ui_audit.py --only keymap`.

Also here (a text check, no compiler, about a second): `python3 tools/keymap_check.py --texts` fails when a launcher text
(launcher/lang/en.lang), an F2 help text (string literals under src/) or a player doc names a plain tool key (F3 / F4 / F8 / F9 /
F10 / F12 without Ctrl+Shift+ in front) and does not say that it is the old mode. The tool keys of a new install are chords
(controls.tool_keys, docs/CONTROLS.md "Tool keys"); a text must show the key the player really has (the launcher and the
settings help read it from the live setting) or name the chord; a plain key is named only as "the old Plain F-keys mode".
Exits non-zero on a failure.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import headless  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# a tool key of this port written without its chord (Ctrl+Shift+F9 has a "+" in front and is fine); F2 and F5 are menu keys, not tools
PLAIN_KEY = re.compile(r"(?<![+\w])F(3|4|8|9|10|12)(?![\w])")
# a text that carries one of these says which mode it talks about: the chord, the plain mode, the old default, the setting
MODE_WORDS = re.compile(r"Ctrl\+Shift|Alt\+Shift|Ctrl\+Alt|[Cc]hord|[Pp]lain|old mode|defaults\.version|Tool keys|SA_TOOL_KEYS|tool_keys")
# player docs: every file of docs/ except the ones about mods (their F-keys are the mods' own: examples, scripts), the agent / internal
# notes and the trailer's shot list (a production plan, not a player text)
DOC_SKIP = re.compile(r"^docs/(MOD|CLEO|AGENT|trailer/|PS2RECOMP|SA_PATCHES|HELPERS|PLATFORM_RULES|RELEASING)|^docs/.*(DEEP|AUDIT)")
# string literals that are NOT texts shown to a player: the key tables of the keymap / toolkeys code, csv header comments
SRC_SKIP = {"src/game/sa_keymap_core.cpp"}


def paragraphs(text):
    """(first line number, text) of each block of a markdown file: a blank-line separated paragraph, a table row, a list item, a
    heading. Fenced code is left out."""
    out, cur, start, fence = [], [], 0, False
    lines = text.split("\n")

    def flush():
        nonlocal cur
        if cur:
            out.append((start, " ".join(cur)))
        cur = []

    for i, line in enumerate(lines, 1):
        if line.lstrip().startswith("```"):
            flush()
            fence = not fence
            continue
        if fence:
            continue
        row = line.lstrip().startswith("|") or line.lstrip().startswith("#")
        item = re.match(r"\s*([-*]|\d+\.)\s", line) is not None
        if not line.strip() or row or item:
            flush()
        if line.strip():
            if not cur:
                start = i
            cur.append(line.strip())
        if row:
            flush()
    flush()
    return out


def unquoted(text):
    """`text` without inline code spans (`press F9`, `keymap key F9`: control commands, not a key the player presses)."""
    return re.sub(r"`[^`]*`", " ", text)


def text_problems():
    problems = []
    files = subprocess.check_output(["git", "ls-files"], cwd=ROOT, text=True).split("\n")

    def say(where, text):
        problems.append("%s: names a plain tool key and not the old mode: %s" % (where, text.strip()[:110]))

    for f in files:
        path = os.path.join(ROOT, f)
        if f == "launcher/lang/en.lang":  # the template: every text of the launcher, one per line (translations: i18n.py)
            for i, line in enumerate(open(path, encoding="utf-8").read().split("\n"), 1):
                if line.startswith("#") or line.startswith("@"):
                    continue
                t = line.split("\t")[0]
                if PLAIN_KEY.search(t) and not MODE_WORDS.search(t):
                    say("%s:%d" % (f, i), t)
        elif (f == "README.md" or (f.startswith("docs/") and f.endswith(".md") and not DOC_SKIP.search(f))
              or (f.startswith(".github/") and f.endswith((".md", ".yml", ".yaml")))):
            if not os.path.isfile(path):
                continue
            for n, para in paragraphs(open(path, encoding="utf-8").read()):
                t = unquoted(para)
                if PLAIN_KEY.search(t) and not MODE_WORDS.search(para):
                    say("%s:%d" % (f, n), t)
        elif f.startswith("src/") and f.endswith((".cpp", ".h", ".inc", ".mm")) and f not in SRC_SKIP:
            if not os.path.isfile(path):  # moved or deleted, not yet committed
                continue
            for i, line in enumerate(open(path, encoding="utf-8", errors="replace").read().split("\n"), 1):
                code = re.sub(r"//.*", "", line)
                for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', code):
                    if PLAIN_KEY.search(m.group(1)) and not MODE_WORDS.search(m.group(1)):
                        say("%s:%d" % (f, i), m.group(1))
    return problems


if __name__ == "__main__":
    if "--texts" in sys.argv[1:]:
        found = text_problems()
        for p in found:
            print("FAIL  " + p)
        print("tool-key texts: %s" % ("%d plain key(s) without the old mode" % len(found) if found else "all passed"))
        sys.exit(1 if found else 0)
    code = subprocess.call([sys.executable, os.path.abspath(__file__), "--texts"])
    headless.run_check(__doc__, "keymap_check", ["tests/keymap/keymap_check.cpp", "src/game/sa_keymap_core.cpp"],
                       label="keymap-check", deps=["src/game/sa_keymap_core.h", "src/platform/platform.h",
                                                  "src/core/mods/control_keys.h", "src/core/input/modern_keys.h"])
