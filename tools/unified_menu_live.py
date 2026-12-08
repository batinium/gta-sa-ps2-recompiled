#!/usr/bin/env python3
"""Hidden-run check of the unified menu (docs/TRAINER.md "One menu"): every tab opens, the keys, the rail
(keyboard, pad, touch), the description panel, mods and CLEO operations through the menu.
Starts the game hidden on its own control port with a scratch copy of the data (never your
running game, no window); two test mods are made in the copy.

    python3 tools/unified_menu_live.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \
        [--shots DIR] [--size 1280x960] [--scale 100] [--port 47951] [--only tabs,keys,nav,rail,pad,touch,mods,cleo]

Exits non-zero on a failure. Screenshots (never committed) go to --shots.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

PORT = 47951
check = gamectl.Checks()
FAILS = check.fails
SHOTS = None

TAB_ROW = {  # a row each tab must show
    "player": "God mode", "vehicle": "Spawn a vehicle", "weapons": "Ammo", "world": "Weather", "teleport": "All places",
    "coop": "Player 2", "experimental": "Missions", "mods": "Rescan the mods folder", "cleo": "Reload all scripts",
    "tools": "Report a problem", "settings": "All settings (F2)",
}


def cmd(c, timeout=30.0):
    return gamectl.send(c, PORT, timeout)




def frames(n=6):
    time.sleep(0.06 * n)


shot = gamectl.Shots(cmd)  # numbered screenshots into --shots (its folder is set in main)


def menu():
    r = cmd("trainer menu")
    d = {k: v for k, v in re.findall(r"(\w+)=([^ ]*)", r)}
    d["raw"] = r
    m = re.search(r"\|rows\|(.*)$", r)
    d["rows"] = m.group(1).split("|")[:-1] if m else []
    m = re.search(r"(?<![a-z])row=(.*?)\|", r)
    d["row"] = m.group(1) if m else ""
    return d


def press(key, n=1):
    for _ in range(n):
        cmd("press " + key + " 120")
        frames(4)


def press_expect(steps):
    """steps: (key, menu field, wanted value, what it shows): press the key, then check the field of `trainer menu`."""
    for key, field, want, what in steps:
        press(key)
        check(menu().get(field) == want, "%s (%s=%s)" % (what, field, menu().get(field)))


def pad(btn):
    cmd("trainer pad " + btn)
    frames(12 if btn in ("south", "east", "north", "left", "right") else 5)  # a button that auto-repeats (up / down) is let go before the repeat starts
    cmd("trainer pad none")
    frames(5)


def tap(x, y):
    cmd("touch down 0 %.4f %.4f" % (x, y))
    frames(3)
    cmd("touch up 0 %.4f %.4f" % (x, y))
    frames(5)


def open_tab(tab):
    cmd("trainer open " + tab)
    frames(8)


def make_data(src, work):
    data = os.path.join(work, "data")
    shutil.copytree(src, data, ignore=shutil.ignore_patterns("mods*", "recordings", "backups"))
    mods = os.path.join(data, "mods")
    os.makedirs(mods)
    asm = os.path.join(work, "loop.txt")
    with open(asm, "w") as f:
        f.write(":loop\n0001 100\n0002 @loop\n")
    for name, kind in (("Test Cars", "dff"), ("Other Cars", "dff")):
        d = os.path.join(mods, name)
        os.makedirs(d)
        open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=%s\nauthor=Tester\nversion=1.0\ndescription=A synthetic mod for the menu check.\n" % name)
        open(os.path.join(d, "cadrona.dff"), "wb").write(b"\0" * 64)
    d = os.path.join(mods, "Test Scripts")
    os.makedirs(d)
    open(os.path.join(d, "mod.ini"), "w").write("[mod]\nname=Test Scripts\nauthor=Tester\nversion=1.0\n")
    subprocess.check_call([sys.executable, os.path.join(HERE, "cleo_asm.py"), asm, os.path.join(d, "sa_loop_forever.csi")])
    return data


def main():
    global PORT, SHOTS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47951, keep=False)
    ap.add_argument("--shots")
    ap.add_argument("--size", default="1280x960")
    ap.add_argument("--scale", type=int, default=0, help="ui.scale percent (0: leave it)")
    ap.add_argument("--only", default="tabs,keys,nav,rail,pad,touch,mods,cleo")
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    PORT = a.port
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game is there (never drive someone else's game); pick a free --port" % a.port)
    SHOTS = a.shots
    shot.folder = SHOTS
    if SHOTS:
        os.makedirs(SHOTS, exist_ok=True)
    only = set(a.only.split(","))
    work = tempfile.mkdtemp(prefix="unified_menu_")
    data = make_data(a.data, work)
    # the description (ABOUT) panel this check covers is opt-in since 2026-11-29 (docs/UX_MENUS.md)
    env = {"PS2X_CAPTURE_SIZE": a.size, "SA_UI_HELP_PANEL": "1"}
    if a.scale:
        env["SA_UI_SCALE"] = str(a.scale)
    g = gamectl.HiddenGame(a.exe, a.iso, data, a.port, env=env, keep=True, copy_data=False, work=work, kept_note=None)
    try:
        if not g.wait(180.0):
            sys.exit("game did not answer")
        # boot: skip the intro with Shift presses until the player ped exists (a loaded machine takes minutes)
        if not g.wait_player(420):
            sys.exit("the game never got a player ped")
        time.sleep(3)
        cmd("trainer god 1")

        if "tabs" in only:
            for tab, row in TAB_ROW.items():
                open_tab(tab)
                m = menu()
                if tab == "experimental" and m.get("tab") != "experimental":
                    print("skip experimental (not available)")
                    continue
                check(m.get("open") == "1" and m.get("tab") == tab, "trainer open %s -> tab=%s" % (tab, m.get("tab")))
                # a big text size shows few rows: the wanted row may be below the visible ones
                more = int(m.get("n", 0)) > int(m.get("shown", 0))
                check(any(row in r for r in m["rows"]) or more, "tab %s shows %r (rows: %s%s)" % (tab, row, "|".join(m["rows"])[:90], "; more below" if more else ""))
                check(m.get("layout") in ("full", "medium", "narrow"), "layout reported: %s" % m.get("layout"))
                shot("tab_" + tab)
            cmd("trainer close")
            frames(6)

        if "keys" in only:
            open_tab("player")  # F5 returns to the last page tab: make it Player
            cmd("trainer close"); frames(8)
            press("F5")
            m = menu()
            check(m.get("open") == "1" and m.get("tab") == "player", "F5 opens at Player (%s)" % m.get("tab"))
            for free in ("F6", "F7"):
                press(free)
            cmd("trainer tab mods"); frames(8)
            cmd("trainer close"); frames(8)
            after = [(menu().get("open"), menu().get("tab"))]  # F6 / F7 opened nothing; the menu was left on Mods
            for _ in range(3):  # F5: opens at the last page tab (not Mods), closes, opens again
                press("F5")
                after.append((menu().get("open"), menu().get("tab")))
            check(after == [("0", "mods"), ("1", "player"), ("0", "player"), ("1", "player")], "F6 / F7 free; F5 returns to the last page tab, not Mods: %s" % after)
            press("F5")
            press("Insert")
            check(menu().get("open") == "1", "Insert opens")
            press("Insert")

        if "nav" in only:
            # [sa] menu navigation: F5 opens on the tab list, nothing entered; one key in, one key out
            cmd("trainer close"); frames(8)
            press("F5")
            m = menu()
            check(m.get("open") == "1" and m.get("focus") == "rail", "F5 opens with the tab list focused (%s)" % m.get("focus"))
            first = m.get("tab")
            press("Down")
            check(menu().get("tab") != first and menu().get("focus") == "rail", "Down on the fresh menu moves to the next tab (%s)" % menu().get("tab"))
            press("Down")
            press("Up")
            press("Down", 2)
            check(menu().get("focus") == "rail", "Up / Down keep the tab list focus")
            press_expect([("Enter", "focus", "page", "Enter enters the tab"), ("Left", "focus", "rail", "Left on the first page: back to the tab list"),
                          ("Right", "focus", "page", "Right enters again"), ("Escape", "focus", "rail", "Esc from a page: tab list"),
                          ("Escape", "open", "0", "Esc on the tab list closes the menu")])
            press("F5")
            check(menu().get("focus") == "rail", "F5 again: tab list focused")
            cmd("trainer pad none"); frames(2)
            pad("down")
            check(menu().get("focus") == "rail", "pad D-pad down on the fresh menu moves the tab list")
            pad("south")
            check(menu().get("focus") == "page", "pad Cross enters")
            pad("left")
            check(menu().get("focus") == "rail", "pad D-pad left: tab list")
            pad("east")
            check(menu().get("open") == "0", "pad Circle on the tab list closes")
            cmd("trainer close"); frames(4)

        if "rail" in only:
            open_tab("player")
            m = menu()
            check(m.get("focus") == "page", "opens with the page focused")
            press("Backspace")
            check(menu().get("focus") == "rail", "Backspace on the first page goes to the rail")
            press("Down")
            check(menu().get("tab") == "vehicle", "Down on the rail: Vehicle (%s)" % menu().get("tab"))
            shot("rail_vehicle")
            press("Up", 2)
            tabs_before = menu().get("tab")
            check(tabs_before == "settings", "Up wraps to the end (%s)" % tabs_before)
            press("Down")
            check(menu().get("tab") == "player", "Down wraps to Player")
            press("Enter")
            check(menu().get("focus") == "page", "Enter enters the tab")
            press("Down", 2)
            sel = menu()
            check(sel.get("row", "") != "", "rows selectable in the page (row=%s)" % sel.get("row"))
            press("Backspace")
            press("Backspace")
            check(menu().get("open") == "0", "Backspace on the rail closes the menu")

        if "pad" in only:
            open_tab("player")
            for button, field, want in (("east", "focus", "rail"), ("down", "tab", "vehicle"), ("south", "focus", "page"), ("east", "focus", "rail"), ("east", "open", "0")):
                pad(button)
                check(menu().get(field) == want, "pad %s: %s=%s (%s)" % (button, field, want, menu().get(field)))

        if "touch" in only:
            open_tab("player")
            tap(0.995, 0.995)  # the first finger touch switches the menus to touch mode (taller rows): do it before measuring
            cmd("trainer tab rail")  # compact pages hide the rail inside a page: bring it back (SA_MENU_COMPACT=0 shows it always)
            frames(6)
            m = menu()
            if m.get("layout") == "narrow":
                print("narrow layout: rail taps are skipped (the rail is the page's back button)")
            else:
                order = [("player", "Game"), ("vehicle", "Game"), ("weapons", "Game"), ("world", "Game"), ("teleport", "Game"),
                         ("coop", "Game"), ("experimental", "Game"), ("mods", "Add-ons"), ("cleo", "Add-ons"), ("tools", "More"),
                         ("settings", "More")]

                def rail_ys():
                    # where each tab's row is drawn now (touch mode makes the rows taller; the rail may show only a window)
                    mm = menu()
                    g = re.search(r"rail=\d,([0-9.]+),([0-9.]+)", mm["raw"])
                    rx = float(g.group(1)) + float(g.group(2)) / 2
                    top, row, sec, first = float(mm["railtop"]), float(mm["railrow"]), float(mm["railsec"]), int(mm["railfirst"])
                    ys, y, last = {}, top, ""
                    for vi, (tid, grp) in enumerate(order):
                        if first <= vi:
                            if grp != last:
                                y += sec
                            ys[tid] = y + row / 2
                            y += row
                        last = grp
                    return rx, ys

                for want in ("vehicle", "world", "player"):
                    cmd("trainer tab rail")  # a tap on a tab enters its page; with compact pages the rail is hidden there
                    frames(6)
                    rx, ys = rail_ys()
                    if want in ys and ys[want] < 0.95:
                        tap(rx, ys[want])
                        check(menu().get("tab") == want, "touch: tap on %s in the rail (%s)" % (want, menu().get("tab")))
                shot("touch_rail")
            cmd("trainer close")

        if "mods" in only:
            open_tab("mods")
            m = menu()
            shot("mods_tab")
            lst = cmd("mods list")
            en0 = "Test Cars" in lst
            # go to the Test Cars row and switch it with Enter
            press("Down", 1)
            for _ in range(20):
                if menu().get("row") == "Test Cars":
                    break
                press("Down")
            check(menu().get("row") == "Test Cars", "selected the Test Cars row")
            shot("mods_row_help")
            before = cmd("mods list")
            press("Right")  # Left / Right (and a tap on the switch) flip the mod; Enter opens its page
            time.sleep(1.0)
            after = cmd("mods list")
            check(before != after, "Right on a mod row changed its state (mods list differs)")
            press("Left")
            time.sleep(1.0)
            check(cmd("mods list") == before, "Left put it back")
            press("Enter")
            m = menu()
            check(any("What it does" in r for r in m["rows"]) and any("Rename" in r for r in m["rows"]), "Enter opens the mod's page (rows: %s)" % "|".join(m["rows"])[:120])
            shot("mod_page")
            check(not any(r.startswith("Status") for r in m["rows"]), "the mod's page says its verdict once (no Status row; the switch row carries badge + line)")
            press("Backspace")
            check(menu().get("row") == "Test Cars", "Backspace returns to the list on the same mod (%s)" % menu().get("row"))
            cmd("trainer close")

        if "cleo" in only:
            open_tab("cleo")
            m = menu()
            check(any("loop forever" in r for r in m["rows"]) or int(m.get("n", 0)) > int(m.get("shown", 0)), "CLEO tab lists the .csi script (rows %s)" % "|".join(m["rows"])[:100])
            shot("cleo_tab")
            for _ in range(20):
                if menu().get("row") == "loop forever":
                    break
                press("Down")
            check(menu().get("row") == "loop forever", "selected the script row")
            press("Enter")
            time.sleep(1.5)
            run = cmd("cleo list")
            check("loop_forever" in run and "running" in run or "waiting" in run, "Enter started the script (%s)" % run[:100])
            shot("cleo_running")
            press("Enter")
            time.sleep(1.5)
            run = cmd("cleo list")
            check("stopped" in run, "Enter stopped it (%s)" % run[:100])
            cmd("trainer close")
    finally:
        if not a.keep:
            g.stop()
        print("work dir:", work, "(log: game.log)")
    print("FAILED: %d" % len(FAILS) if FAILS else "all checks passed")
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
