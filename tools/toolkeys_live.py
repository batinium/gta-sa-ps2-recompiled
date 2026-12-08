#!/usr/bin/env python3
"""Hidden-run check of the tool keys and the menus' input lock (docs/UX_MENUS.md section 3, docs/CONTROLS.md "Tool keys").

    python3 tools/toolkeys_live.py --exe build/sa --iso game.iso --data DATA [--port 49650]

One hidden, silent game (tools/gamectl.py HiddenGame, a scratch copy of the data). Checked:
  * settings (no game, `--dump-settings-json`): a new install has Chord tool keys and no report key; an sa.ini from before
    defaults.version 5 keeps Plain keys and F10; SA_TOOL_KEYS overrides;
  * the F3 debug overlay as the probe of the dispatcher: Chord (plain F3 does nothing, Ctrl+Shift+F3 steps the page), Plain
    (plain F3 steps it), Off (neither); `modkeys reserved` lists the tool keys only in Plain mode, F6 / F7 never, Esc / F5 / Insert
    always;
  * the menu lock (ui.menu_locks_input): with the F5 menu open or the F2 menu open, W / Shift / Space injected over the control
    channel reach the game's pad as nothing (`pad`); closed they move the stick; with the switch off the F5 menu leaves them to
    the game (the old behaviour);
  * the numpad in the F5 menu (kp2 moves the tab, as Down does).
Exit code 1 when a check fails.
"""
import argparse
import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import settings_roundtrip  # noqa: E402  (registry dumps)

check = gamectl.Checks("  ")


def fields(reply):
    return dict(re.findall(r"(\w+)=([^ |]*)", reply))


def reg(exe, ini_text, env=None):
    d = tempfile.mkdtemp(prefix="toolkeys_reg_")
    ini = os.path.join(d, "sa.ini")
    with open(ini, "w") as f:
        f.write(ini_text)
    return {s["key"]: s for s in settings_roundtrip.registry(exe, ini, env or {})}


def registry_checks(exe):
    KEY_F10 = 299
    new = reg(exe, "iso=/scratch/disc.iso\n")
    check(new["controls.tool_keys"]["value"] == 1, "a new install: Tool keys = Chord (%s)" % new["controls.tool_keys"]["value"])
    check(new["controls.report_key"]["value"] == 0, "a new install: no key for the report page (%s)" % new["controls.report_key"]["value"])
    check(new["controls.dbg_key"]["value"] == 292 and new["controls.perf_key"]["value"] == 293, "F3 / F4 keys exist with the old defaults")
    old = reg(exe, "defaults.version=4\ndisplay.scale=3\n")
    check(old["controls.tool_keys"]["value"] == 2, "an sa.ini from before version 5: Plain keys (%s)" % old["controls.tool_keys"]["value"])
    check(old["controls.report_key"]["value"] == KEY_F10, "an sa.ini from before version 5: report page on F10 (%s)" % old["controls.report_key"]["value"])
    kept = reg(exe, "defaults.version=4\ncontrols.tool_keys=1\ncontrols.report_key=0\n")
    check(kept["controls.tool_keys"]["value"] == 1 and kept["controls.report_key"]["value"] == 0, "a chosen Chord / cleared F10 survives")
    env = reg(exe, "iso=/scratch/disc.iso\n", {"SA_TOOL_KEYS": "0"})
    check(env["controls.tool_keys"]["value"] == 0, "SA_TOOL_KEYS=0 overrides (%s)" % env["controls.tool_keys"]["value"])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49650)
    ap.add_argument("--no-game", action="store_true", help="only the settings checks")
    a = ap.parse_args()
    registry_checks(a.exe)
    if a.no_game:
        sys.exit(1 if check.fails else 0)

    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CONTROL": "1"}, keep=a.keep, timeout=60.0) as g:
        if not g.wait(600.0):
            sys.exit("game did not answer")
        if not g.wait_player(420):
            sys.exit("the game never got a player ped")
        time.sleep(3)
        send = g.send

        def page():
            time.sleep(0.8)  # the state text follows on the next frame
            m = re.search(r"page=(\w+)", send("dbg state"))
            return m.group(1) if m else "?"

        def chord(key, mods=("ctrl", "shift")):
            for m in mods:
                send("key %s down" % m)
            send("press %s 120" % key)
            time.sleep(0.4)
            for m in mods:
                send("key %s up" % m)
            time.sleep(0.2)

        # ---- the dispatcher, probed with F3 ----
        for mode, plain_steps, chord_steps in ((1, False, True), (2, True, True), (0, False, False)):
            send("setting controls.tool_keys %d" % mode)
            send("dbg f3 off")
            time.sleep(0.2)
            before = page()
            send("press f3 120")
            time.sleep(0.4)
            after_plain = page()
            send("dbg f3 off")
            time.sleep(0.2)
            chord("f3")
            after_chord = page()
            name = {0: "Off", 1: "Chord", 2: "Plain"}[mode]
            check((after_plain != before) == plain_steps, "%s: plain F3 %s the page (%s -> %s)" % (name, "steps" if plain_steps else "does not step", before, after_plain))
            check((after_chord != before) == chord_steps, "%s: Ctrl+Shift+F3 %s the page (%s)" % (name, "steps" if chord_steps else "does not step", after_chord))
            res = send("modkeys reserved")
            check(("F5;" in res and "Insert;" in res and "Escape;" in res) or ("F5" in res and "Insert" in res), "%s: F5 / Insert / Esc reserved" % name)
            check(("F3;" in res) == (mode == 2), "%s: the tool keys are reserved only in Plain (%s)" % (name, "F3 listed" if "F3;" in res else "F3 not listed"))
            check("F6;" not in res and "F7;" not in res, "%s: F6 / F7 are not in the reserved list" % name)
        send("setting controls.tool_keys 1")
        send("dbg f3 off")

        # ---- the input lock ----
        def pad():
            p = send("pad").split()  # ok <context> <buttons hex> lx ly rx ry
            return int(p[2], 16), [int(x) for x in p[3:7]]

        def held():
            send("key w down")
            send("key shift down")
            send("key space down")
            time.sleep(0.5)
            r = pad()
            for k in ("w", "shift", "space"):
                send("key %s up" % k)
            time.sleep(0.2)
            return r

        send("trainer close")
        time.sleep(0.5)
        b, s = held()
        check(s[1] != 0 and b != 0xFFFF, "no menu: W moves the stick and Shift / Space press buttons (ly=%d buttons=%04x)" % (s[1], b))
        send("trainer open")
        time.sleep(0.8)
        check(fields(send("trainer menu")).get("open") == "1", "the F5 menu is open")
        b, s = held()
        check(s == [0, 0, 0, 0] and b == 0xFFFF, "F5 menu open: the game's pad is neutral (sticks %s, buttons %04x)" % (s, b))
        send("setting ui.menu_locks_input 0")
        time.sleep(0.3)
        b, s = held()
        check(s[1] != 0 or b != 0xFFFF, "F5 menu open, ui.menu_locks_input=0: the old behaviour, the game still gets keys (ly=%d buttons=%04x)" % (s[1], b))
        send("setting ui.menu_locks_input 1")
        # numpad: kp2 moves to the next tab like Down
        send("trainer open player")
        time.sleep(0.5)
        send("trainer close")
        time.sleep(0.5)
        send("press F5 120")
        time.sleep(0.6)
        first = fields(send("trainer menu")).get("tab")
        send("press kp2 120")
        time.sleep(0.5)
        second = fields(send("trainer menu")).get("tab")
        check(first != second, "numpad 2 moves to the next tab like Down (%s -> %s)" % (first, second))
        send("press kp8 120")
        time.sleep(0.5)
        check(fields(send("trainer menu")).get("tab") == first, "numpad 8 moves back (%s)" % fields(send("trainer menu")).get("tab"))
        send("trainer close")
        time.sleep(0.5)
        send("menu Display")
        time.sleep(0.8)
        b, s = held()
        check(s == [0, 0, 0, 0] and b == 0xFFFF, "F2 menu open: the game's pad is neutral (sticks %s, buttons %04x)" % (s, b))
        send("menu close")
        time.sleep(0.5)
        b, s = held()
        check(s[1] != 0, "F2 closed again: W moves the stick (ly=%d)" % s[1])
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
