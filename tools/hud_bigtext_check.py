#!/usr/bin/env python3
"""Hidden-run check of the big centred HUD messages ("MISSION PASSED!"): every letter must stay in the middle of the screen.

    python3 tools/hud_bigtext_check.py --port 47951 --log RUN.log [--shots DIR]

Needs a hidden game (PS2X_HIDDEN=1 PS2X_CONTROL=1 PS2X_CONTROL_PORT=...) whose output goes to RUN.log, a loaded game with
the HUD layout "Screen edges" (display.hud = 2, the default), and runs the script command that prints the message
(`native 01E3 M_PASS 10000 8000 1`, text_1number_styled). The HUD classifier's log (`hud log N`, SA_HUD_LOG) lists the
anchor of every 2D draw: a glyph of the message (33 px high in the 640x448 layout) that is anchored to the right edge
(anchor 03 = GSHwAnchorRight, the mission timers' rule) is the old bug ("mission passe        d!"). Exit code 1 when one is found.
Screenshots of the message at --shots are for the eye (they are not compared).
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--log", required=True, help="the game's output (stdout / stderr) file")
    ap.add_argument("--shots")
    a = ap.parse_args()
    send = lambda c: gamectl.send(c, a.port)
    send("menu close")
    mark = os.path.getsize(a.log)
    send("hud log 6000")
    send("native 01E3 M_PASS 10000 8000 1")
    time.sleep(0.8)
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
        send("screenshot " + os.path.join(a.shots, "mission_passed.png"))
    time.sleep(0.8)
    send("hud log 0")
    with open(a.log, "r", errors="replace") as f:
        f.seek(mark)
        text = f.read()
    big = bad = 0
    for m in re.finditer(r"\[sa-hud\].*bbox=\((\d+),(\d+)\)-\((\d+),(\d+)\) el=(\w+) anchor=([0-9a-f]+)", text):
        x0, y0, x1, y1, el, anchor = int(m[1]), int(m[2]), int(m[3]), int(m[4]), m[5], int(m[6], 16)
        if el in ("text", "other") and y1 - y0 >= 29 and 130 < y0 < 330:  # a glyph of the big message
            big += 1
            if anchor & 0x07 == 3 and x0 >= 440:  # GSHwAnchorRight in the middle band
                bad += 1
    print("big-message glyph draws: %d, anchored to the right edge: %d" % (big, bad))
    if big == 0:
        print("FAIL: no big message was drawn (is a game loaded, hud layout 2?)")
        return 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
