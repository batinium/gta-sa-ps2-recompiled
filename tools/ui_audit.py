#!/usr/bin/env python3
"""Clipping and help audit of the overlay menus, in hidden runs (the settings menu F2 and the trainer F5).

    python3 tools/ui_audit.py --exe build/sa --iso game.iso --data SCRATCH_DATA [--sizes 1280x720,1920x1080]
                              [--scales 50,100,150,300] [--shots DIR] [--only settings|trainer|keymap] [--tab ID] [--report FILE]
                              [--phone] [--live] [--env NAME=VALUE ...]

--tab ID: walk only that F5 hub tab (e.g. teleport; with --only trainer), not the whole hub.
--phone: a touch phone (SA_UI_TOUCH=1, SA_UI_DPI=163; sizes default 390x844,844x390: upright, then sideways).
--live: one game for every size (the window resized with `touch viewport`, as a phone turned) instead of one game per size.
--env: extra switches for the game (e.g. SA_F2_FIT=0 for a baseline of the old fixed F2 width).

For every window size one hidden game is started (PS2X_HIDDEN_WINDOW, its own control port, SA_DATA_DIR = a scratch copy of
a data folder with a save: never the one you play with). For every Menu size (ui.scale) every settings page and every
trainer page is opened and each row is stepped through with the keys; the theme notes each text it had to cut (an ellipsis,
or a wrapped block that did not fit: ui/theme.h noteClip) and `ui clipped` hands them over. Also checked: every row has a
help text (`menu rows`, `trainer rows`). Exit code 1 when a clip or an empty help was found.

The run needs a built game with the control channel (tools/gamectl.py) and a save that loads at start (the trainer pages need
a player). Nothing is written outside --shots and --report.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

RS = "\x1e"


def parse_records(reply):
    """'ok N<RS>rec<RS>rec' -> (head, [fields...])"""
    parts = reply.split(RS)
    head = parts[0]
    if "\t" in head:  # `menu rows`: "ok " and the first record without a separator
        head, first = head[:3], head[3:]
        parts = [head, first] + parts[1:]
    return head, [p.split("\t") for p in parts[1:] if p != ""]


def ui_game(exe, iso, data, port, size, log, extra=None):
    """The game run in place (its folder, `iso .`), SA_DATA_DIR = data as it is; stop: quit, 10 s, kill."""
    env = {"PS2X_CONTROL": "1", "PS2X_HIDDEN_WINDOW": size, "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1",
           "SA_NATIVE_PEDS": "1"}
    env.update(extra or {})
    return gamectl.HiddenGame(exe, iso, data, port, copy_data=False, copy_exe=False, args=[iso, "."], log=log,
                              stop="wait", grace=10, env=env)


def key(g, name, ms=60, gap=0.09):
    g.send("press %s %d" % (name, ms))
    time.sleep(gap)


def audit_settings(g, scale, shots, size, findings):
    g.send("menu close")
    time.sleep(0.3)
    g.send("menu Pages")  # no such page: the list of pages
    time.sleep(0.4)
    _, pages = parse_records(g.send("menu rows"))
    pages = [p[1] for p in pages if p[0] == "P"]
    g.send("ui clipped")
    for page in pages:
        g.send("menu close")
        time.sleep(0.15)
        g.send("menu expand " + page)  # every sub-category and Advanced open (the new F2 layout folds them)
        time.sleep(0.4)
        _, rows = parse_records(g.send("menu rows"))
        for r in rows:
            if r[0] != "H" and (len(r) < 4 or int(r[3]) == 0):
                findings.append((size, scale, "settings/" + page, "EMPTY HELP", r[1]))
        n = len([r for r in rows if r[0] != "H"])
        if shots:
            g.send("screenshot %s/settings_%s_s%d_%s.png" % (shots, page.replace(" ", "_").replace("&", "and"), scale, size))
        for _ in range(n):
            key(g, "Down")
        time.sleep(0.2)
        for rec in parse_records(g.send("ui clipped"))[1]:
            findings.append((size, scale, "settings/" + page, "CLIPPED", "%s (needs %s, room %s)" % tuple(rec[:3])))
    g.send("menu close")


def audit_keymap(g, scale, shots, size, findings):
    """F2 > Keyboard & mouse > Keyboard map (`keymap`): the picture and the list, a few keys selected, clipped text noted; the
    command's answers checked (the owner list is read from the same function as the page)."""
    where = "keymap"
    reply = g.send("keymap list")
    if not reply.startswith("ok mode=") or " | " not in reply:
        findings.append((size, scale, where, "COMMAND", reply[:60]))
    elif "F2;menu" not in reply:
        findings.append((size, scale, where, "OWNER", "F2 is not the menu key in `keymap list`"))
    if not g.send("keymap key F9").startswith("ok F9;"):
        findings.append((size, scale, where, "COMMAND", "keymap key F9"))
    g.send("keymap close")
    time.sleep(0.2)
    for view in ("picture", "list"):
        g.send("keymap open")
        time.sleep(0.4)
        g.send("keymap view " + view)
        time.sleep(0.3)
        g.send("ui clipped")
        for name in ("F9", "W", "Left Shift", "F12", "Left mouse"):
            g.send("keymap select " + name)
            time.sleep(0.15)
            if name == "F9" and shots:
                g.send("screenshot %s/keymap_%s_s%d_%s.png" % (shots, view, scale, size))
        for k in ("Right", "Down", "Down", "Left", "Up"):
            key(g, k)
        state = g.send("keymap state")
        if "open=1" not in state:
            findings.append((size, scale, where + "/" + view, "NOT OPEN", state[:60]))
        time.sleep(0.2)
        for rec in parse_records(g.send("ui clipped"))[1]:
            findings.append((size, scale, where + "/" + view, "CLIPPED", "%s (needs %s, room %s)" % tuple(rec[:3])))
        g.send("keymap close")
        time.sleep(0.2)


def reached_page(head):
    """`trainer rows` head 'ok DEPTH TITLE' -> (depth, title): the page the last goto really opened."""
    parts = head.split(" ", 2)
    depth = int(parts[1]) if len(parts) > 1 and parts[1].isdigit() else -1
    return depth, (parts[2] if len(parts) > 2 else "?")


TAB_ONLY = None  # --tab: the one hub tab to walk
MAX_TRAINER_PAGES = 150  # a guard: the F5 hub has about 60 pages


def hub_tabs(g):
    """The F5 hub's tabs in order."""
    g.send("trainer open")
    time.sleep(0.4)
    g.send("trainer tab player")
    time.sleep(0.4)
    tabs = []
    for _ in range(40):
        tab = dict(re.findall(r"(\w+)=([^ ]*)", g.send("trainer menu"))).get("tab", "")
        if not tab or tab in tabs:
            break
        tabs.append(tab)
        g.send("trainer tab next")
        time.sleep(0.4)
    return tabs


def audit_trainer(g, scale, shots, size, findings):
    """Every trainer page once: per hub tab, a breadth-first walk from the tab's page, keyed by the page a goto reached.

    `trainer goto A/B` starts at the current tab's page, and with the tab list focused the keys move the tab, so every goto is
    made on its tab with the page focused (`trainer tab ID`, `trainer tab content`). Pages link to each other (Vehicle > Tuning
    garage, ...), so a path can reach a page already walked, and a sub row that opens no page of its own (a warning, another
    menu) leaves the goto on its parent: both reach a page already in `visited` (or the wrong depth) and are skipped with their
    rows, so nested paths no longer multiply."""
    g.send("menu close")
    time.sleep(0.3)
    visited = set()  # (tab, title) of every page walked (one page reached by two paths is walked once)
    queue = [(tab, "/", 1) for tab in hub_tabs(g) if not TAB_ONLY or tab == TAB_ONLY] or [("", "/", 1)]  # (tab, goto path, the depth it should reach)
    g.send("ui clipped")
    while queue and len(visited) < MAX_TRAINER_PAGES:
        tab, path, want_depth = queue.pop(0)
        if tab:
            g.send("trainer tab " + tab)
            time.sleep(0.3)
            g.send("trainer tab content")
            time.sleep(0.2)
        g.send("trainer goto " + path)
        time.sleep(0.5)
        for _ in range(3):  # the rows are dumped by the next drawn frame
            g.send("trainer rows")
            time.sleep(0.25)
            head, recs = parse_records(g.send("trainer rows"))
            depth, title = reached_page(head)
            if depth == want_depth:
                break
        if "open=1" not in g.send("trainer menu"):  # the row opened another menu (All settings: F2)
            g.send("menu close")
            continue
        if depth != want_depth or (tab, title) in visited:
            continue
        visited.add((tab, title))
        n = len(recs)
        name = "trainer/" + "/".join(x for x in (tab, path.strip("/")) if x) if (tab or path != "/") else "trainer/Main"
        for r in recs:
            if len(r) >= 4 and r[3].isdigit() and int(r[3]) == 0:
                findings.append((size, scale, name, "EMPTY HELP", r[1]))
            if r[0] == "S":
                sub = (path.rstrip("/") + "/" + r[1]) if path != "/" else r[1]
                queue.append((tab, sub, depth + 1))
        if shots:
            g.send("screenshot %s/%s_s%d_%s.png" % (shots, name.replace("/", "_").replace(" ", "_").replace("(", "").replace(")", ""), scale, size))
        steps = n if n <= 30 else 12
        g.send("ui clipped")
        for _ in range(steps):
            key(g, "Down")
        if n > 30:
            key(g, "PageDown")
            key(g, "Up")
        time.sleep(0.2)
        for rec in parse_records(g.send("ui clipped"))[1]:
            findings.append((size, scale, name, "CLIPPED", "%s (needs %s, room %s)" % tuple(rec[:3])))
        # the help line of the highlighted row
        h = g.send("trainer help")
        if h.strip() in ("ok", "ok "):
            findings.append((size, scale, name, "EMPTY HELP", "(highlighted row, %s)" % title))
    print("trainer %s %d%%: %d pages walked" % (size, scale, len(visited)), flush=True)
    g.send("trainer close")


def check_keymap(g, findings):
    """Key layout: the binding rows show the keys really in use (Modern PC: the bindings; PS2 layout: its fixed keys)."""
    def values():
        g.send("menu close")
        time.sleep(0.2)
        g.send("menu expand Controls")
        time.sleep(0.4)
        return {r[1]: r[2] for r in parse_records(g.send("menu rows"))[1] if r[0] == "S"}

    g.send("setting controls.keymap 0")
    modern = values()
    g.send("setting controls.keymap 1")
    legacy = values()
    g.send("setting controls.keymap 0")
    g.send("menu close")
    expect = {"Fire / attack": ("mouse", "Ctrl"), "Fire when targeting (L1)": ("X", "Q"),
              "Look behind": ("B", "V"), "Cycle weapon left / look left": ("Q", "1")}
    for label, (m, l) in expect.items():
        mv, lv = modern.get(label, "?"), legacy.get(label, "?")
        if m not in mv or l not in lv:
            findings.append(("-", 0, "settings/Controls", "KEYMAP", "%s: modern '%s' (want %s), PS2 '%s' (want %s)" % (label, mv, m, lv, l)))
        else:
            print("ok   %-34s modern %-12s PS2 layout %s" % (label, mv, lv))


RUN_OPTIONS = [  # name, argparse keywords
    ("--phone", {"action": "store_true", "help": "a touch phone: SA_UI_TOUCH=1 SA_UI_DPI=163"}),
    ("--live", {"action": "store_true", "help": "one game, the window resized live for each size (touch viewport)"}),
    ("--env", {"nargs": "*", "default": [], "help": "NAME=VALUE switches for the game (e.g. SA_F2_FIT=0)"}),
]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49600, keep=False, required=False, data_help="a scratch copy of a data folder with a save")
    ap.add_argument("--sizes", help="window sizes (default 1280x720,1920x1080,1024x768,800x480; --phone: 390x844,844x390)")
    ap.add_argument("--scales", default="50,100,150,300")
    ap.add_argument("--shots")
    ap.add_argument("--only", choices=["settings", "trainer", "keymap"])
    ap.add_argument("--report")
    ap.add_argument("--tab", help="walk only this F5 hub tab (e.g. teleport)")
    ap.add_argument("--attach", type=int, help="use the hidden game already listening on this control port (one size, no start / stop)")
    ap.add_argument("--boot", type=int, default=45, help="seconds to let the save load")
    for name, extra in RUN_OPTIONS:
        ap.add_argument(name, **extra)
    a = ap.parse_args()
    global TAB_ONLY
    TAB_ONLY = a.tab
    if a.port == 47615:
        sys.exit("port 47615 is the one you play with: pick another")
    sizes = (a.sizes or ("390x844,844x390" if a.phone else "1280x720,1920x1080,1024x768,800x480")).split(",")
    extra = dict(kv.split("=", 1) for kv in a.env)
    if a.phone:
        extra.update({"SA_UI_TOUCH": "1", "SA_UI_DPI": "163"})
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    findings = []
    live = None  # --live: the one game every size uses
    for i, size in enumerate(sizes):
        if a.attach:
            g = gamectl.HiddenGame.__new__(gamectl.HiddenGame)
            g.port, g.proc, g.timeout = a.attach, None, 30.0
            if len(sizes) > 1:  # several sizes on the attached game: the window resized live
                g.send("touch viewport %s %s" % tuple(size.split("x")))
                time.sleep(2.5)
        elif live is not None:
            g = live
            g.send("touch viewport %s %s" % tuple(size.split("x")))
            time.sleep(2.5)
        else:
            g = ui_game(os.path.abspath(a.exe), a.iso, a.data, a.port + i, size, "ui_audit_%s.log" % size, extra)
        try:
            if not a.attach and g is not live:
                if not g.wait(600):
                    raise RuntimeError("the game did not answer")
                time.sleep(a.boot)
                if a.live:
                    live = g
            if i == 0 and a.only in (None, "settings"):
                check_keymap(g, findings)
            for scale in [int(x) for x in a.scales.split(",")]:
                g.send("setting ui.scale %d" % scale)
                time.sleep(0.3)
                if a.only in (None, "settings"):
                    audit_settings(g, scale, a.shots, size, findings)
                if a.only in (None, "trainer"):
                    audit_trainer(g, scale, a.shots, size, findings)
                if a.only in (None, "keymap"):
                    audit_keymap(g, scale, a.shots, size, findings)
                print("done %s scale %d: %d findings so far" % (size, scale, len(findings)), flush=True)
            g.send("setting ui.scale 100")
        finally:
            if g is not live or i == len(sizes) - 1 or sys.exc_info()[0] is not None:  # --live: the last size (or a failure) stops it
                g.stop()
    lines = ["%-9s %3d%%  %-34s %-10s %s" % f for f in findings]
    out = "\n".join(lines) if lines else "no clipped text, no empty help"
    print(out)
    if a.report:
        with open(a.report, "w") as f:
            f.write(out + "\n")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
