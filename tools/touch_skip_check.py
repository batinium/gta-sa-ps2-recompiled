#!/usr/bin/env python3
"""Hidden check of the touch controls' Skip button in cutscenes and of the freeze watch while the app is away (docs/CONTROLS.md).

    python3 tools/touch_skip_check.py --exe build/release/ps2EntryRunner --iso game.iso --data DATA [--shots DIR] [--missions 11,12]
                                      [--only new,freeze] [--window WxH] [--save outside] [--port 47990]

Missions need a save (--save outside --only missions): a new game's own first mission still runs.

One hidden game as a phone. new: a new game's opening scene shows Skip and the top row and nothing else, right- and
left-handed, on a tablet, an unfolded foldable and upright; a tap beside it does nothing, a tap on it ends the scene, and the buttons for
walking are back. missions: each mission is started and every scene in it skipped with the button; the lines say which kind it was
(cutscene: CUTSCENE.NM, script: a script's skip point). freeze: the game stands still longer than the watch allows, once in the background
(no report) and once in front (a report). Exit code 1 on a failure.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import end_mission, guest_bytes, scripts, start_mission  # noqa: E402

LOAD_STATUS, SCENE_NAME = 0x0066C070, 0x0066CBB0  # sa_addr.h kCutsceneLoadStatus, kCutsceneName
SIZES = (("tablet", 1600, 1200), ("fold", 2208, 1768), ("upright", 1080, 2420), ("phone", 2420, 1080))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47990)
    ap.add_argument("--shots")
    ap.add_argument("--missions", default="11,12")
    ap.add_argument("--window", default="2420x1080", help="the hidden window, 1080x2420: a phone held upright")
    ap.add_argument("--only", default="new,freeze", help="new, missions, freeze")
    a = ap.parse_args()
    only = a.only.split(",")
    fails = []

    def ok(good, what):
        print(("ok   " if good else "FAIL ") + what, flush=True)
        if not good:
            fails.append(what)

    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="touchskip_", save=a.save, keep=a.keep,
                           env={"PS2X_CONTROL": "1", "SA_UI_TOUCH": "1", "SA_UI_DPI": "400", "PS2X_HIDDEN_WINDOW": a.window,
                                "PS2X_CAPTURE_SIZE": a.window})

    def touch():
        return dict(re.findall(r"(\w+)=([^ ]*)", g.send("touch")))

    def shot(name):
        if a.shots:
            os.makedirs(a.shots, exist_ok=True)
            g.send("screenshot " + os.path.join(os.path.abspath(a.shots), name + ".png"), 120)

    def until(test, limit):
        end = time.time() + limit
        while time.time() < end:
            if test():
                return True
            time.sleep(0.2)
        return False

    def scene():
        return touch().get("context") == "scene"

    def name():
        return guest_bytes(g, SCENE_NAME, 8).split(b"\0")[0].decode("latin1")

    def tap(where, held=0.15):
        g.send("touch down 0 " + where)
        time.sleep(held)
        g.send("touch up 0 " + where)

    def crashes():
        return [d for r, ds, _ in os.walk(g.work) if os.path.basename(r) == "crashes" for d in ds]

    with g:
        if not g.wait(600):
            sys.exit("the game did not answer")
        print("state:", g.send("touch"), flush=True)
        if "new" in only:
            t0 = time.time()
            while time.time() - t0 < 240 and not scene():
                g.send("press Shift 100")
                time.sleep(1.0)
            ok(scene(), "new game: the opening scene shows Skip")
            time.sleep(3)
            print("state:", g.send("touch"), flush=True)
            shot("new_right")
            g.send("touch hand left")
            time.sleep(0.5)
            shot("new_left")
            g.send("touch hand right")
            for name, w, h in SIZES:
                g.send("touch viewport %d %d" % (w, h))
                time.sleep(2)
                ok(scene(), name + ": Skip is there")
                shot("new_" + name)
            tap("0.5 0.5")
            time.sleep(1.5)
            ok(scene(), "a tap beside Skip skips nothing")
            tap("@SKIP")
            ok(until(lambda: not scene(), 15), "a tap on Skip ends the scene")
            until(lambda: " foot " in " %s " % g.send("ctx"), 60)
            time.sleep(4)
            for _ in range(6):  # what follows it: more scenes of the start
                if not scene():
                    break
                shot("new_next")
                tap("@SKIP")
                time.sleep(4)
            t = touch()
            print("state:", t, flush=True)
            shot("new_after")
            ok(t.get("context") == "on_foot" and t.get("visible") == "1", "after it: the buttons for walking")
        else:
            g.boot()
        for number in [int(m) for m in a.missions.split(",") if m] if "missions" in only else []:
            if not start_mission(g, number):
                ok(False, "mission %d started" % number)
                continue
            seen, end = [], time.time() + 100
            while time.time() < end and len(seen) < 4:
                if scene():
                    kind = "cutscene" if int.from_bytes(guest_bytes(g, LOAD_STATUS, 4), "little") == 2 else "script"
                    time.sleep(1.0)
                    if not scene():
                        continue
                    if kind == "cutscene":
                        kind += " " + name()
                    shot("mission%d_%d_%s" % (number, len(seen), kind.split()[-1]))
                    was = name()
                    # the game's pad (sa_addr.h kPad0: Cross now) while the finger is down
                    g.send("touch down 0 @SKIP")
                    t0, crossed = time.time(), 0
                    while time.time() - t0 < 0.06 or (scene() and not crossed and time.time() - t0 < 0.3):
                        crossed += guest_bytes(g, 0x00700B60, 2) != b"\0\0"
                    g.send("touch up 0 @SKIP")
                    done = until(lambda: not scene() or name() != was, 12)  # the next cutscene may follow at once
                    seen.append(kind)
                    ok(done, "mission %d: Skip ends a scene (%s) after %.1f s (Cross seen %d times)" % (number, kind, time.time() - t0, crossed))
                time.sleep(0.3)
            print("mission %d: %s; scripts %s" % (number, seen, [n for n, v in scripts(g).items() if v[3]]), flush=True)
            ok(bool(seen), "mission %d had a scene to skip" % number)
            shot("mission%d_after" % number)
            print("state:", g.send("touch"), flush=True)
            end_mission(g)
        if "freeze" in only:
            time.sleep(3)
            before = len(crashes())
            print(g.send("appaway on"), flush=True)
            g.send("freezetest 13")
            time.sleep(15)
            print(g.send("appaway off"), flush=True)
            time.sleep(4)
            ok(len(crashes()) == before, "13 s still in the background: no report")
            g.send("freezetest 13")
            time.sleep(17)
            ok(len(crashes()) == before + 1, "13 s still in front: a report")
            shot("freeze_after")
    print("failed: %d" % len(fails), flush=True)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
