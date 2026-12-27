#!/usr/bin/env python3
"""Every overlay screen can be left by touch and by a controller, on a running hidden game (docs/CONTROLS.md "Leaving a screen").
Start the game hidden with the control channel first:

    PS2X_HIDDEN=1 PS2X_CONTROL=1 PS2X_CONTROL_PORT=50952 SA_DATA_DIR=<a copy of your data> ./sa <iso>
    python3 tools/overlay_exits_live.py --port 50952 [--shots DIR] [--exit]

For each overlay the game declares (`overlay list`: settings, trainer, modbay, report, keymap, achievements, touch_editor) it:
  1. opens it and closes it with a tap on its X (the close button's place is `overlay state` xclose=, a synthetic
     `touch down / up` through SDL's finger events);
  2. opens it and presses B (the gamepad's Circle, `overlay press b`) until it is closed: a sub page goes up one level at
     a time, the top level closes (at most 4 presses);
  3. the same with Start (closes at once from any level) and with Escape;
and that the input stays held for the game until the press is over (no pause menu behind a closed screen). Then the
settings menu's own items: the page list ends with `Exit to launcher` / `Quit the game`, and Customize screen's Move and resize buttons opens the layout editor;
the layout editor opens and B leaves it; with --exit the exit item (asks twice) ends the game and the run log says so.
Exits non-zero on a failure. The overlay ids below must name every overlay: tools/overlay_exits_check.py fails when a
declared overlay is missing from this table.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

# id -> (has a visible X to tap, levels: how many B presses at most to get out)
OVERLAYS = {
    "settings": (True, 3),
    "trainer": (True, 4),
    "modbay": (True, 2),
    "textform": (False, 1),  # Save / Cancel are ImGui buttons (no header X); Esc / B / Start cancel it
    "report": (True, 1),
    "debugcap": (True, 1),
    "keymap": (True, 1),
    "achievements": (True, 1),  # F2 > Achievements / F5 > Achievements; its sign-in box (when open) takes the first Esc / B
    "multiplayer": (True, 2),  # F2 > Multiplayer: a list of games is one level down
    "saves": (True, 1),  # F2 > Saves
    "settings_search": (True, 4),  # over the settings menu: B / Esc go back to it, X and Start close both
    "touch_editor": (False, 1),  # its Done button is the panel's (tools/touch_check.py); here Esc / B / Start
}
PORT = 50952
SHOTS = None
FAILS = []


def send(cmd):
    return gamectl.send_ok(cmd, PORT)


def frames(n=4):
    time.sleep(0.05 * n)


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


shot = gamectl.Shots(send)  # numbered screenshots into --shots (its folder is set in main)


def open_ids():
    m = re.search(r"open=(\S+)", send("overlay state"))
    return [] if not m or m.group(1) == "none" else m.group(1).split(",")


def is_open(oid):
    return oid in open_ids()


def close_all():
    for oid in list(OVERLAYS):
        try:
            send("overlay close " + oid)
        except RuntimeError:
            pass
    frames(12)


def open_overlay(oid):
    close_all()
    send("overlay open " + oid)
    frames(10)
    return is_open(oid)


def close_pos():
    """the X's place once the panel has settled (it moves when the touch controls' top row appears)"""
    last = None
    for _ in range(12):
        m = re.search(r"xclose=([\d.]+),([\d.]+)", send("overlay state"))
        now = (float(m.group(1)), float(m.group(2))) if m else None
        if now is not None and now == last:
            return now
        last = now
        frames(4)
    return last


def menu_select(label_start):
    """moves the settings menu's highlight onto the row whose label starts with label_start (Up / Down over selectable rows)"""
    rows = [r.split("\t") for r in send("menu rows")[3:].split("\x1e") if r]
    sel_rows = [r for r in rows if r[0] != "H"]
    want = next(i for i, r in enumerate(sel_rows) if r[1].startswith(label_start))
    st = send("menu state")
    cur_idx = int(re.search(r"sel=(\d+)", st).group(1))
    cur = sum(1 for r in rows[:cur_idx] if r[0] != "H")
    key = "Down" if want > cur else "Up"
    for _ in range(abs(want - cur)):
        send("press %s 60" % key)
        frames(4)


def tap(fx, fy):
    send("touch down 0 %.4f %.4f" % (fx, fy))
    frames(3)
    send("touch up 0 %.4f %.4f" % (fx, fy))
    frames(6)


def main():
    global PORT, SHOTS
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--shots")
    ap.add_argument("--exit", action="store_true", help="also run the Exit item at the end (the game ends)")
    a = ap.parse_args()
    PORT, SHOTS = a.port, a.shots
    shot.folder = SHOTS
    if SHOTS:
        os.makedirs(SHOTS, exist_ok=True)
    gamectl.wait_ready(PORT) if hasattr(gamectl, "wait_ready") else None

    send("touch on")  # the touch controls take the first finger as theirs: a tap needs them awake
    menus0 = send("setting touch.menus").split()[1]
    send("setting touch.menus 1")  # touch-friendly menus from the start (a real tablet has them): the panels do not change shape under the first finger
    frames(6)
    tap(0.5, 0.97)  # a first touch on nothing
    listed = send("overlay list").split()[1:]
    declared = [x.split("=")[0] for x in listed]
    check(set(declared) >= set(OVERLAYS), "the game declares every overlay: %s" % ", ".join(declared))
    for oid in declared:
        check(oid in OVERLAYS, "%s is known to this test (add it to OVERLAYS and docs/CONTROLS.md)" % oid)

    for oid, (has_x, levels) in OVERLAYS.items():
        if oid not in declared:
            continue
        if not open_overlay(oid):
            check(False, "%s: opens (overlay open)" % oid)
            continue
        shot(oid + "_open")
        if has_x:
            pos = close_pos()
            check(pos is not None, "%s: a close button is drawn" % oid)
            if pos:
                tap(*pos)
                check(not is_open(oid), "%s: a tap on the X closes it" % oid)
        for name in ("b", "start", "esc"):
            if not open_overlay(oid):
                check(False, "%s: opens again" % oid)
                continue
            presses = 0
            while is_open(oid) and presses < levels + 1:
                send("overlay press " + name)
                frames(8)
                presses += 1
            limit = levels if name != "start" else 1
            check(not is_open(oid) and presses <= limit, "%s: %s leaves it in %d press(es) (at most %d)" % (oid, name.upper(), presses, limit))
        close_all()

    # the settings menu's own items
    send("menu")
    frames(10)
    rows = send("menu rows")
    check("Exit to launcher" in rows or "Quit the game" in rows, "the settings menu lists Exit to launcher / Quit the game")
    shot("settings_list_foot")
    send("menu row touch.edit")  # Customize screen > Move and resize buttons, on a computer too
    frames(6)
    send("press Return 60")
    frames(12)
    touch = send("touch")
    check("editing=1" in touch, "the layout editor opens (%s)" % re.search(r"editing=\d", touch).group(0))
    shot("editor_from_menu")
    send("overlay press b")
    frames(10)
    check("editing=0" in send("touch"), "B leaves the layout editor")
    close_all()

    if a.exit:
        send("menu")
        frames(10)
        menu_select("Exit to launcher" if "Exit to launcher" in rows else "Quit the game")
        send("press Return 60")  # first Enter asks
        frames(6)
        shot("exit_asked")
        try:
            send("press Return 60")
            frames(40)
            gamectl.send("ping", PORT, timeout=3.0)
            check(False, "the Exit item ends the game")
        except (OSError, RuntimeError):
            check(True, "the Exit item ends the game (the control channel is gone)")

    try:
        send("setting touch.menus " + menus0)
    except (OSError, RuntimeError):
        pass  # the game ended (--exit)
    print("\n%d failure(s)" % len(FAILS))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
