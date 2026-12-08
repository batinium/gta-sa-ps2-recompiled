#!/usr/bin/env python3
"""Every overlay screen of the game has an exit for touch and for a controller (docs/CONTROLS.md "Leaving a screen").

    python3 tools/overlay_exits_check.py            the audit table; exit 1 when an overlay has no exit

The rule (src/ui/overlay_exit.h): a screen that takes the input - a menu, a page, a panel, a prompt - declares itself with
`ui::overlay::declare({"id", ...})`, reads the shared keys (`ui::overlay::keys()`: Escape, B / Circle, Start) and draws a
touch-sized Back / Close button (`ui::touchmenu::headerButtons`, or the layout editor's own Done button). A phone has no F2
and a pad has no Escape, so a screen without all three is a dead end. This script reads the source tree as text and fails
when

  - a file draws an overlay (an ImGui window, or a foreground panel with an open flag) and neither declares it nor reads the keys;
  - a file that draws header buttons does not read the shared keys;
  - a declared overlay is missing from the table in docs/CONTROLS.md;
  - the live check (tools/overlay_exits_live.py) does not know it.

Adding an overlay therefore means: declare it, read the keys, draw the button, add its row to the docs table. The live
test then opens every declared overlay in a hidden run and closes it by a tap on its X, by B, by Start and by Escape.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")

# files that draw without being an overlay of their own, with the reason
ALLOW = {
    "src/ui/menu_touch_draw.cpp": "the shared header buttons themselves",
    "src/ui/menu_touch.h": "the shared header buttons' declaration",
    "src/ui/unified_menu_draw.cpp": "the trainer's rail and help panel: drawn by the trainer, which declares and reads the keys",
    "src/game/sa_record.cpp": "the recording indicator: a dot, takes no input",
    "src/android/smoke_main.cpp": "the graphics test app, not the game (its editor leaves with Done)",
    "src/platform/touch/touch_overlay.cpp": "the layout editor's panel: its name field is one input inside it (OK / Cancel / Done leave)",
    "src/ui/text_form.cpp": "a form inside the menus: Save / Cancel buttons (a pad: Start / Select), Escape and the shared keys; declared here",
    "src/game/sa_trainer.cpp": "the legacy trainer window and the declarations of the trainer, Mod Bay and CLEO list",
}


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


def sources():
    for base, _dirs, files in os.walk(SRC):
        for name in files:
            if name.endswith((".cpp", ".mm", ".h", ".inc")):
                yield os.path.join(base, name)


def audit():
    """(table rows, declared overlay ids, problems): what main() prints, for tools/check_platform_rules.py too."""
    declared = {}  # id -> file
    files = {}
    for path in sources():
        rel = os.path.relpath(path, ROOT).replace(os.sep, "/")
        text = read(path)
        files[rel] = text
        for m in re.finditer(r'overlay::declare\(\{\s*"([a-z_]+)"', text):
            declared[m.group(1)] = rel
    problems = []
    rows = []
    # the trainer's .inc files belong to sa_trainer.cpp: one unit
    unit = {}
    for rel in files:
        unit[rel] = rel
    for rel in files:
        if rel.endswith(".inc") and rel.startswith("src/game/sa_trainer"):
            unit[rel] = "src/game/sa_trainer.cpp"
    texts = {}
    for rel, text in files.items():
        texts.setdefault(unit[rel], "")
        texts[unit[rel]] += "\n" + text

    for rel, text in sorted(texts.items()):
        if rel in ("src/ui/overlay_exit.cpp", "src/ui/overlay_exit.h"):
            continue
        draws_window = "ImGui::Begin(" in text and "ImGuiWindowFlags_NoInputs" not in text.split("ImGui::Begin(")[1][:200]
        draws_header = "headerButtons(" in text
        has_open_flag = re.search(r"\bbool\s+g_(open|pageOpen)\b", text) is not None and "GetForegroundDrawList" in text
        has_declare = "overlay::declare(" in text
        has_keys = "overlay::keys()" in text
        if not (draws_window or draws_header or has_open_flag):
            continue
        if rel in ALLOW:
            rows.append((rel, "declared" if has_declare else "-", "ok" if has_declare else "allowed", "ok" if has_declare else "allowed"))
            continue
        status = []
        if (draws_window or has_open_flag) and not (has_declare or has_keys):
            status.append("draws an overlay with no declare() and no overlay::keys()")
        if draws_header and not has_keys:
            status.append("draws header buttons but never reads overlay::keys() (B / Start / Escape)")
        if (draws_window or has_open_flag) and has_keys and not draws_header and rel not in ALLOW:
            status.append("reads the keys but draws no Back / Close button (headerButtons)")
        rows.append((rel, "declared" if has_declare else "-", "keys" if has_keys else "NO KEYS", "button" if draws_header else "NO BUTTON"))
        problems += [rel + ": " + s for s in status]

    docs = read(os.path.join(ROOT, "docs", "CONTROLS.md"))
    live = read(os.path.join(ROOT, "tools", "overlay_exits_live.py")) if os.path.exists(os.path.join(ROOT, "tools", "overlay_exits_live.py")) else ""
    for oid, rel in sorted(declared.items()):
        if "`" + oid + "`" not in docs:
            problems.append("overlay '%s' (%s) is not in the Leaving a screen table of docs/CONTROLS.md" % (oid, rel))
        if '"%s"' % oid not in live and "'%s'" % oid not in live:
            problems.append("overlay '%s' is not covered by tools/overlay_exits_live.py" % oid)

    return rows, declared, problems


def main():
    rows, declared, problems = audit()
    print("%-34s %-9s %-8s %s" % ("file", "declared", "keys", "button"))
    for r in rows:
        print("%-34s %-9s %-8s %s" % r)
    print("declared overlays: " + ", ".join(sorted(declared)))
    if problems:
        print("\nOVERLAYS WITHOUT AN EXIT:")
        for p in problems:
            print("  - " + p)
        return 1
    print("every overlay has Escape, B / Circle, Start and a Back / Close button")
    return 0


if __name__ == "__main__":
    sys.exit(main())
