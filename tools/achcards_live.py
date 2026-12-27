#!/usr/bin/env python3
"""Hidden-run check of the achievement pop-ups (src/core/achievements/card.*, docs/UX_MENUS.md "Achievement pop-ups"): one silent
hidden game (tools/gamectl.py HiddenGame), screenshots of the demo cards (`achcard demo ...`) on foot with the HUD up, in a
car with the radar, with the touch overlay on, in a portrait phone window, at 4K, with a long German-length text and with
`many`; the card's place and state are read back with `achcard state`.

    python3 tools/achcards_live.py --exe build/sa --iso DISC.iso --data DATA_DIR --shots DIR [--port 47971]

Each shot waits until `achcard state` says the card is in place (slide 1). Exits non-zero when a card was not drawn or
sat outside the window. The screenshots are for the eye (never commit them).
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

FAILS = []


def state(g):
    r = g.send("achcard state")
    return {k: v for k, v in re.findall(r"(\w+)=([^ ]*)", r)}


def settle(g, tries=40):
    """Waits for a card that is drawn and slid in; returns its state (rect as 4 floats in 'r')."""
    for _ in range(tries):
        s = state(g)
        if s.get("drawn") == "1" and float(s.get("slide", "0")) >= 0.999:
            s["r"] = [float(v) for v in s["rect"].split(",")]
            return s
        time.sleep(0.1)
    return None


def take(g, shots, name, demo, w, h, wait_pending=False):
    g.send("achcard clear")
    time.sleep(0.3)
    g.send("achcard demo " + demo)
    s = settle(g)
    ok = s is not None
    print(("ok   " if ok else "FAIL ") + name + (" " + str(s.get("rect")) + " rule=" + s.get("rule") if ok else " card never drawn"))
    if not ok:
        FAILS.append(name)
    elif not (s["r"][0] >= -1 and s["r"][1] >= -1 and s["r"][2] <= w + 1 and s["r"][3] <= h + 1):
        FAILS.append(name + " outside the window")
        print("FAIL " + name + " outside the window")
    elif float(s.get("rownow", "0")) > 0.0 and s["r"][1] < float(s["rownow"]) - 0.5:
        # the touch overlay's top row (touch::topRowReserve, `rownow`) is under the card: the place kept from an earlier card made
        # without the overlay (the first live check's 09_touch_16x9: the same demo card twice, `touch on` between them)
        FAILS.append(name + " over the touch top row")
        print("FAIL " + name + " card top %.1f is above the touch top row's bottom %.1f (rowused %s)" % (s["r"][1], float(s["rownow"]), s.get("rowused")))
    g.send("screenshot " + os.path.join(shots, name + ".png"))
    return s


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47971)
    ap.add_argument("--shots", required=True)
    ap.add_argument("--boot-timeout", type=float, default=900.0)
    a = ap.parse_args()
    os.makedirs(a.shots, exist_ok=True)
    env = {"PS2X_CONTROL": "1", "PS2X_HIDDEN_WINDOW": "1280x720"}
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, timeout=a.boot_timeout) as g:
        g.boot(timeout=a.boot_timeout)
        if not g.wait_player():
            sys.exit("no player ped")
        time.sleep(3)
        g.send("menu close")
        print("tp:", g.send("trainer tp 2480 -1665 13.4", 30.0))  # Grove Street, outdoors: the radar is on
        time.sleep(5)
        # 1. on foot, HUD visible, 16:9 desktop window
        g.send("touch viewport 1280 720")
        time.sleep(2)
        take(g, a.shots, "01_foot_16x9", "unlock", 1280, 720)
        take(g, a.shots, "02_foot_long_german", "long", 1280, 720)
        take(g, a.shots, "03_foot_progress", "progress", 1280, 720)
        take(g, a.shots, "04_foot_signedin", "signedin", 1280, 720)
        take(g, a.shots, "05_foot_locked", "locked", 1280, 720)
        take(g, a.shots, "06_foot_offline", "offline", 1280, 720)
        # 4:3 window
        g.send("touch viewport 1024 768")
        time.sleep(2)
        take(g, a.shots, "07_foot_4x3", "unlock", 1024, 768)
        # in a car with the radar
        g.send("touch viewport 1280 720")
        print("veh:", g.send("trainer veh 411 drive", 60.0))
        time.sleep(4)
        take(g, a.shots, "08_car_16x9", "unlock", 1280, 720)
        # the touch overlay comes up while a card stands there: the card moves under its top row
        g.send("touch off")
        time.sleep(2)
        g.send("achcard clear")
        time.sleep(0.3)
        g.send("achcard demo unlock")
        settle(g)
        g.send("touch on")
        time.sleep(0.7)
        s = state(g)
        if s.get("drawn") != "1" or float(s["rect"].split(",")[1]) < float(s["rownow"]) - 0.5 or float(s["rownow"]) <= 0:
            FAILS.append("touch on while a card stands: card at %s, the top row to %s" % (s.get("rect"), s.get("rownow")))
        time.sleep(1.5)
        take(g, a.shots, "09_touch_16x9", "unlock", 1280, 720)
        take(g, a.shots, "10_touch_progress", "progress", 1280, 720)
        # a portrait phone
        g.send("touch viewport 390 844")
        time.sleep(2.5)
        take(g, a.shots, "11_portrait_unlock", "unlock", 390, 844)
        take(g, a.shots, "12_portrait_long_german", "long", 390, 844)
        take(g, a.shots, "13_portrait_locked", "locked", 390, 844)
        # a phone held sideways
        g.send("touch viewport 844 390")
        time.sleep(2.5)
        take(g, a.shots, "14_phone_landscape_unlock", "unlock", 844, 390)
        take(g, a.shots, "15_phone_landscape_long", "long", 844, 390)
        # 4K, no touch overlay
        g.send("touch off")
        g.send("touch viewport 3840 2160")
        time.sleep(3)
        take(g, a.shots, "16_4k_unlock", "unlock", 3840, 2160)
        # many: the queue, a few frames of it
        g.send("touch viewport 1280 720")
        time.sleep(2)
        g.send("achcard clear")
        g.send("achcard demo many")
        time.sleep(0.2)
        t0 = time.time()
        seen = []
        while time.time() - t0 < 30:
            s = state(g)
            if s.get("title") not in (None, "-") and (not seen or seen[-1] != s["started"]):
                seen.append(s["started"])
                if len(seen) in (1, 5):
                    time.sleep(0.5)
                    g.send("screenshot " + os.path.join(a.shots, "17_many_%d.png" % len(seen)))
            if s.get("active") == "0" and s.get("pending") == "0" and seen:
                break
            time.sleep(0.1)
        print("many: %d cards shown in %.1f s (8 pushed)" % (len(seen), time.time() - t0))
        if len(seen) != 8:
            FAILS.append("many: %d of 8 cards shown" % len(seen))
        # the setting off: nothing is queued
        g.send("setting ui.achievement_popups 0")
        r = g.send("achcard demo unlock")
        print("setting off:", r)
        if not r.startswith("error"):
            FAILS.append("demo with the setting off was accepted")
        g.send("setting ui.achievement_popups 1")
    print("FAILS: %s" % FAILS if FAILS else "all ok")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
