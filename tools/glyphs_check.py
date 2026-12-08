#!/usr/bin/env python3
"""Hidden check of the button prompts' device detection (src/game/sa_glyphs.cpp `frame`, docs/CONTROLS.md "Button prompts").

    python3 tools/glyphs_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/>

Starts the game hidden (own control port, a copy of the data dir) and drives Auto with the control channel's `glyphs sim`
(one frame of real mouse use / of a gamepad button; hidden runs have neither):
  - a gamepad press makes the game text name the gamepad, and it STAYS there for seconds while nothing else is used
    (the old detector read the last takeMouseMotion value, stale in menus, and flipped back to the keyboard next frame)
  - mouse use switches back to the keyboard; the next gamepad press switches to the gamepad again
  - the rewritten text follows (xbox: `(A)`), and so do the settings menu / trainer footers (padPrompts)
  - a fixed setting (`setting controls.prompts`) is not touched by any of it
Exits non-zero on a failure.
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47964, keep=False)
    a = ap.parse_args()
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="glyphs_check_", unset=("SA_PROMPTS", "SA_GLYPHS"),
                           skip=("mods*", "recordings"), stop="kill", grace=1.0, quit_timeout=30.0)
    c = g.send
    check = gamectl.Checks("  ")
    fails = check.fails

    def field(name):
        return [t.split("=")[1] for t in c("glyphs").split() if t.startswith(name + "=")][0]

    with g:
        if not g.wait(600.0):
            sys.exit("game did not answer")
        time.sleep(3)
        c("glyphs on")
        c("setting controls.prompts 0")
        c("glyphs last keyboard")
        time.sleep(0.5)
        check(field("last") == "keyboard", "idle: stays keyboard (%s)" % field("last"))
        c("glyphs sim pad")
        time.sleep(0.5)
        check(field("last") == "xbox", "a gamepad press switches Auto to the gamepad (%s)" % field("last"))
        check(field("active") == "xbox", "the prompts follow (%s)" % field("active"))
        txt = c("glyphs text xbox Press ~k~ ~x~ ~o~")
        check("(LB)" in txt and "(A)" in txt and "(B)" in txt, "xbox text: %s" % txt)
        time.sleep(4)
        check(field("last") == "xbox", "4 s later, nothing used: still the gamepad (%s)" % field("last"))
        c("glyphs sim mouse")
        time.sleep(0.5)
        check(field("last") == "keyboard", "mouse use switches back to the keyboard (%s)" % field("last"))
        time.sleep(2)
        check(field("last") == "keyboard", "and stays (%s)" % field("last"))
        c("glyphs sim pad")
        time.sleep(0.5)
        check(field("last") == "xbox", "the next gamepad press switches again (%s)" % field("last"))
        time.sleep(2)
        check(field("last") == "xbox", "and stays (%s)" % field("last"))
        # a controller plugged in switches Auto without a press, and unplugged switches back (pad2 = a stand-in pad)
        c("glyphs last keyboard")
        c("pad2 on")
        time.sleep(0.7)
        check(field("last") == "xbox", "pad plugged in: Auto names the pad before any press (%s)" % field("last"))
        c("pad2 off")
        time.sleep(0.7)
        check(field("last") == "keyboard", "pad unplugged: back to the keyboard (%s)" % field("last"))
        # touch: the on-screen controls are PS2 symbols, so the text keeps the game's own tokens (no "(GAS)" / "(BRAKE)")
        txt = c("glyphs text touch Press ~x~ to brake, ~q~ to accelerate")
        check("(" not in txt and "~x~" in txt and "~q~" in txt, "touch text keeps the symbols: %s" % txt)
        txt = c("glyphs text keyboard Press ~x~")
        check("~x~" not in txt and "(" in txt, "keyboard text names a key: %s" % txt)
        c("setting controls.prompts 2")
        c("glyphs sim mouse")
        time.sleep(0.5)
        check(field("active") == "xbox", "Xbox setting: mouse use does not change it (%s)" % field("active"))
        c("setting controls.prompts 0")
    print("FAIL: %d" % len(fails) if fails else "all ok")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
