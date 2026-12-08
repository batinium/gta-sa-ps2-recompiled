#!/usr/bin/env python3
"""Hidden-run check of F5 > Mods > Mod keys (docs/MODS.md "Mod keys", src/game/sa_modkeys.*): the `modkeys` list for the mods
given, the page in the menu (its rows match the list, the game's own keys page), on a desktop window or a phone held upright.

    python3 tools/modkeys_live.py --exe build/sa --iso game.iso --data DATA --mods MOD_DIR ... [--phone] [--shots DIR]
                                  [--port 49400] [--expect KEY ...]

One hidden, silent game (tools/gamectl.py HiddenGame: a scratch copy of the data dir; the mod folders are copied into the
copy's mods/, the originals are only read). Checked: `modkeys` answers ok and lists at least one key when mods are given
(each --expect KEY among them, e.g. F12); `modkeys reserved` has F2 / F5 (F10 is free since the tool keys are chords); the Mods tab has a "Mod keys" row; the page
opens with the "Mod keys" summary, "The game's own keys" and every key of the list as a row; the game's keys page opens;
--phone: the page is a bottom sheet (place=bottom). Exit code 1 when a check fails.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

check = gamectl.Checks("  ")


def page_labels(reply):
    """`trainer rows`: the labels of the visible page ("ok DEPTH TITLE", then kind TAB label TAB value TAB help length per row,
    each part ended by 0x1E)."""
    return [p.split("\t")[1] for p in reply.split("\x1e")[1:] if p.count("\t") >= 2]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49400, mods=True)
    ap.add_argument("--phone", action="store_true", help="a 390x844 touch window (an upright phone)")
    ap.add_argument("--shots", help="folder for the screenshots")
    ap.add_argument("--settle", type=float, default=3.0, help="seconds in the street before the checks (scripts start testing keys)")
    ap.add_argument("--expect", nargs="*", default=[], help="keys the list must have (key names as the game spells them)")
    a = ap.parse_args()
    if a.port == 47615:
        sys.exit("port 47615 is the one you play with: pick another (49400-49419)")
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game runs there" % a.port)
    env = {"PS2X_CONTROL": "1", "PS2X_HIDDEN_WINDOW": "390x844" if a.phone else "1280x720"}
    if a.phone:
        env.update({"SA_UI_TOUCH": "1", "SA_UI_DPI": "163"})
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    tag = "phone" if a.phone else "desk"
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=a.mods, env=env, keep=a.keep, timeout=60.0) as g:
        if not g.wait(600):
            sys.exit("the game did not answer")
        if not g.wait_player(420):
            sys.exit("no player (does the data dir have a save that loads?)")
        time.sleep(a.settle)

        def shot(name):
            if a.shots:
                path = os.path.join(a.shots, "%s_%s.png" % (tag, name))
                g.send("screenshot " + path)
                time.sleep(0.4)
                print("  shot", path, flush=True)

        lst = g.send("modkeys")
        print("modkeys:", lst[:1500], flush=True)
        check(lst.startswith("ok"), "modkeys answers ok")
        items = [p.split(";") for p in lst.split(" | ")[1:]]
        keys = [i[0] for i in items if i]
        if a.mods:
            check(len(keys) > 0, "the mods given have keys (%d rows)" % len(keys))
        for k in a.expect:
            check(k in keys, "the list has %s" % k)
        res = g.send("modkeys reserved")
        print("reserved:", res[:800], flush=True)
        for k in ("F2", "F5"):  # F10 is a free key now: the tool keys are chords (defaults.version 5)
            check((" | %s;" % k) in res, "the game's keys have %s" % k)

        g.send("trainer open mods")
        time.sleep(0.6)
        g.send("trainer tab content")
        time.sleep(0.8)
        home = page_labels(g.send("trainer rows"))
        time.sleep(0.3)
        home = page_labels(g.send("trainer rows")) or home  # the dump is of the frame after the first ask
        check("Mod keys" in home, "the Mods tab has a Mod keys row")
        g.send("trainer goto Mod keys")
        time.sleep(1.5)
        g.send("trainer rows")
        time.sleep(0.4)
        rows = page_labels(g.send("trainer rows"))
        print("page rows:", rows[:40], flush=True)
        m = g.send("trainer menu")
        print("menu:", m[:400], flush=True)
        check("Mod keys" in rows and "The game's own keys" in rows, "the page opens with its summary and the game's keys row")
        missing = [k for k in keys if k not in rows]
        check(not missing, "every key of the list is a row of the page (missing: %s)" % missing[:8])
        if a.phone:
            f = dict(re.findall(r"(\w+)=([^ |]*)", m))
            check(f.get("place") == "bottom", "phone upright: a bottom sheet (place=%s)" % f.get("place"))
        shot("01_mod_keys")
        g.send("trainer goto Mod keys/The game's own keys")
        time.sleep(1.2)
        g.send("trainer rows")
        time.sleep(0.4)
        gk = page_labels(g.send("trainer rows"))
        print("game keys rows:", gk[:30], flush=True)
        check("F2" in gk and "F5" in gk, "the game's own keys page lists F2 and F5")
        shot("02_game_keys")
        g.send("trainer close")
    print("%d failed" % len(check.fails) if check.fails else "all passed")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
