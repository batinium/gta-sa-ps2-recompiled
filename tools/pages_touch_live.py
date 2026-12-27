#!/usr/bin/env python3
"""Every page over the game takes a finger, also after the system took a finger away, on a running hidden game (all three games).
Start the game as a phone first and stand in the world, on foot (the buttons for walking lie under the pages):

    SA_UI_TOUCH=1 SA_UI_DPI=163 PS2X_HIDDEN_WINDOW=844x390 PS2X_CAPTURE_SIZE=844x390 PS2X_HIDDEN=1 PS2X_CONTROL=1 ... GAME DISC
    python3 tools/pages_touch_live.py --port PORT [--shots DIR]

For each screen the game declares (`overlay list`, ui/overlay_exit.h):
  1. it has the fingers: the touch controls are in the context "panel" or "settings", not one with buttons of the game;
  2. a tap on its X closes it;
  3. a finger that the system takes away (a call, the notification shade, a fold: SDL_EVENT_FINGER_CANCELED) does not make it
     deaf: the next tap on the X closes it;
     The lost finger itself presses nothing (it lies on the X here);
  4. the layout editor opened over it is not covered by it;
  5. the editor and the settings over it are left with B, Esc and Start, and it is still there: the press was theirs.
Every tap is a whole one (`touch down` and `touch up`, both with their place: without it the command refuses, and the finger stays down).
Exits non-zero on a failure.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

# no X of their own in the header, or not a page: tools/overlay_exits_live.py and tools/touch_check.py have them
OTHERS = {"touch_editor", "settings_search"}
NO_X = {"textform"}  # a form has Save and Cancel instead: only 4 and 5
TAKEN, FINGER = 7, 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--shots")
    ap.add_argument("--only", help="ids, with commas")
    a = ap.parse_args()
    failures = []

    def send(line):
        return gamectl.send_ok(line, a.port)

    def check(good, what):
        print(("ok   " if good else "FAIL ") + what, flush=True)
        if not good:
            failures.append(what)

    shot = gamectl.Shots(send)
    shot.folder = a.shots
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)

    def finger(what, n, place):
        send("touch %s %d %.4f %.4f" % ((what, n) + place))

    def tap(place, n=FINGER):
        finger("down", n, place)
        time.sleep(0.15)
        finger("up", n, place)
        time.sleep(0.6)

    def is_open(page):
        return page in re.search(r"open=(\S+)", send("overlay state")).group(1).split(",")

    def cross():
        """the place of the X once it stands still; None: no page is drawn"""
        last = None
        for _ in range(12):
            m = re.search(r"xclose=([\d.]+),([\d.]+)", send("overlay state"))
            now = (float(m.group(1)), float(m.group(2))) if m else None
            if now and now == last:
                return now
            last = now
            time.sleep(0.2)
        return last

    def context():
        return re.search(r"context=(\S+)", send("touch")).group(1)

    pages = [p.split("=")[0] for p in send("overlay list").split()[1:]]
    pages = [p for p in pages if p not in OTHERS and (not a.only or p in a.only.split(","))]

    def close_all():
        for p in pages + ["touch_editor"]:
            if is_open(p):
                send("overlay close " + p)
                time.sleep(0.4)
        if is_open("settings"): # a page may go back to it
            send("overlay close settings")
        time.sleep(0.4)

    def opened(page):
        close_all()
        send("overlay open " + page)
        time.sleep(0.8)
        return is_open(page) and (page in NO_X or cross())

    close_all()
    ground = context()
    check(ground not in ("panel", "settings"), "nothing open: the game's own buttons (%s)" % ground)
    for page in pages:
        x = opened(page)
        if not x:
            check(False, page + ": opens")
            continue
        shot(page)
        check(context() in ("panel", "settings"), "%s: has the fingers (context %s)" % (page, context()))
        if page not in NO_X:
            tap(x)
            check(not is_open(page), page + ": a tap on its X closes it")
            if (x := opened(page)):  # on the X itself: were the lost finger a tap, the page would be gone
                finger("down", TAKEN, x)
                time.sleep(0.3)
                finger("cancel", TAKEN, x)
                time.sleep(0.6)
                check(is_open(page), page + ": a finger that is taken away presses nothing")
            if (x := opened(page)):
                finger("down", TAKEN, x)
                time.sleep(0.3)
                finger("cancel", TAKEN, x)
                time.sleep(0.3)
                tap(x)
                check(not is_open(page), page + ": a finger was taken away, the next tap on the X closes it")
        if page != "settings" and opened(page):
            send("touch edit on")
            time.sleep(0.8)
            shot(page + "_editor")
            check(cross() is None, page + ": not drawn over the layout editor")
            send("touch edit off")
            time.sleep(0.5)
            for over in ("touch_editor", "settings"):
                for key in ("b", "esc", "start"):
                    if not is_open(page) and not opened(page):
                        break
                    send("overlay open " + over)
                    time.sleep(0.6)
                    send("overlay press " + key)
                    time.sleep(0.6)
                    check(not is_open(over) and is_open(page), "%s: comes back when %s is left with %s" % (page, over, key))
    close_all()
    check(context() not in ("panel", "settings"), "all closed: the game's own buttons again (%s)" % context())
    print("\n%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
