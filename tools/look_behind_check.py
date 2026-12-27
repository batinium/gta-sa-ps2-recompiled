#!/usr/bin/env python3
"""Hidden check of looking behind on foot (public issue 68, src/game/sa_controls.cpp FOOTBEHIND): the look-behind button turns the view round while it
is down and gives the held view back when it is let go, for the touch controls, the keyboard with the mouse, a controller and with the steady camera.

    python3 tools/look_behind_check.py --exe build/sa --iso SA.iso --data DIR
"""
import math
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

CAMERA, R3 = 0x6FEEB0, "0004"  # TheCamera's matrix (sa_addr.h kCameraMatrix): right, forward; the pad report's bit
BEHIND_BUTTON = (0.7568, 0.929)  # LOOK_BACK of the Modern touch layout at 1024x768


def heading(g):
    """where the picture looks, in degrees"""
    x, y = struct.unpack("<2f", bytes.fromhex(g.send("peek 0x%X 8" % (CAMERA + 16)).split()[1]))
    return math.degrees(math.atan2(y, x))


def apart(a, b):
    return abs((a - b + 180) % 360 - 180)


def main():
    p = gamectl.hidden_parser(__doc__.split("\n")[0], 47984, save="outside")
    a = p.parse_args()
    check = gamectl.Checks("  ")
    env = {"SA_UI_TOUCH": "1", "PS2X_HIDDEN_WINDOW": "1024x768"}
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, prefix="behind_", save=a.save) as g:
        g.boot()
        g.send("trainer god 1")
        g.send("trainer tp 2495 -1670 13.4")
        time.sleep(6)
        g.send("setting touch.layout 0")
        time.sleep(1)

        def look(name, down, up, hold=lambda: None):
            hold()
            time.sleep(0.4)
            before = heading(g)
            down()
            time.sleep(0.8)
            held = heading(g)
            up()
            time.sleep(0.8)
            after = heading(g)
            check(apart(before, held) > 150 and apart(before, after) < 5, "%s: %.0f degrees round while held, %.1f off after it" % (name, apart(before, held), apart(before, after)))

        spot = "%.4f %.4f" % BEHIND_BUTTON
        finger = (lambda: g.send("touch down 1 " + spot), lambda: g.send("touch up 1 " + spot))
        look("touch", *finger)
        g.send("touch down 1 0.6 0.5")  # turn the view off CJ's back
        for x in (0.63, 0.66, 0.7):
            g.send("touch move 1 %.2f 0.5" % x)
        g.send("touch up 1 0.7 0.5")
        look("touch, view turned by a drag", *finger)
        look("B with the mouse", lambda: g.send("key b down"), lambda: g.send("key b up"), lambda: g.send("mouse 0 0 400"))
        pad = (lambda: g.send("padhold " + R3), lambda: g.send("padhold 0"))
        g.send("setting controls.steady_camera 1")
        time.sleep(1)
        look("steady camera, R3", *pad)
        g.send("setting controls.steady_camera 0")
        g.send("trainer tp 2495 -1670 13.4")  # the pad's own camera stands behind CJ
        time.sleep(4)
        look("controller, R3", *pad)
    print("FAILED %d" % len(check.fails) if check.fails else "all ok")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
