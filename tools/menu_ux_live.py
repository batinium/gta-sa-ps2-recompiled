#!/usr/bin/env python3
"""Hidden-run check of the menu layouts (docs/UX_MENUS.md): the F5 hub, the tuning garage and the F2 menu at a desktop size
and on a phone held upright and sideways (the window turned live with `touch viewport`).

    python3 tools/menu_ux_live.py --exe build/sa --iso game.iso --data SCRATCH_DATA [--shots DIR] [--port 49500]
                                  [--phone] [--size 1280x720] [--no-checks]

One hidden, silent game (tools/gamectl.py HiddenGame: a scratch copy of the data dir with a save, never the one you play
with). Desktop (default): a 1280x720 window. --phone: a 6.1-inch phone (390x844 points at 163 points per inch, touch),
then the same window turned to 844x390. At each size: the F5 hub (tab list), a tab's page, the tuning garage (CJ in an
Infernus) and the F2 Display page are opened and, with --shots, saved as PNGs. Checked (unless --no-checks, for a build
from before the change):

  * desktop: no ABOUT panel (`trainer menu` help=0); the tuning page's right edge stays left of the middle of the window
    (the car is not covered); its width is under the old fixed 24 body sizes; F6 opens nothing;
  * phone upright: the page is a bottom sheet (place=bottom) that starts at or under the game picture and spans the width;
  * phone sideways: a left panel (place=left) right edge left of the middle.
  * tuning categories (ui.tune_chips): the garage's page has chips (`trainer menu` chips=), Wheels among them; picking the
    Wheels chip (`trainer goto tuning/wheels`) lists the wheels in place (more than one row) and the chip is remembered after
    the menu is closed and opened again; Paint is a chip too (`--old-tuning`: SA_TUNE_CHIPS=0, no chips);
  * the tab list alone (phone upright) has a close X (`overlay state` xclose=) and a tap on it closes the menu;
  * F2 (desktop): narrower than the old fixed 30 body sizes on the Display page (SA_F2_FIT, Compact).
  * F2 (phone layout, SA_MENU_ROWS_FIRST): inside the screen at Menu size 100 and 150 % (footer visible); sideways at least
    5 rows; upright, Display > Frame interpolation's long help is cut with "more", a tap on the help block opens the help
    card, Back closes it.
  * F5 help card (SA_MENU_ROWS_FIRST): on a trainer page whose help well cuts a row's help (Teleport > Mod places, the CLEO
    or Mods tab; the data's mods decide which), the well says more (`trainer menu` helpcut=1); a tap on it (desktop: Tab where
    the page has no category chips) opens the card, Back closes it and the page stays.

Exit code 1 when a check fails.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

check = gamectl.Checks("  ")


def fields(reply):
    return dict(re.findall(r"(\w+)=([^ |]*)", reply))


class Run:
    def __init__(self, g, shots, tag):
        self.g, self.shots, self.tag = g, shots, tag

    def send(self, cmd, wait=0.0):
        r = self.g.send(cmd)
        if wait:
            time.sleep(wait)
        return r

    def shot(self, name):
        if self.shots:
            path = os.path.join(self.shots, "%s_%s.png" % (self.tag, name))
            self.send("screenshot " + path, 0.3)
            print("  shot", path, flush=True)

    def menu(self):
        return self.send("trainer menu")


def tap(r, fx, fy):
    r.send("touch down 0 %.4f %.4f" % (fx, fy), 0.15)
    r.send("touch up 0 %.4f %.4f" % (fx, fy), 0.6)


def f2_rows(r):
    """`menu rows` of the open F2 page: [(kind, label), ...] (headings too: `menu state` sel counts them)."""
    out = []
    for i, rec in enumerate(r.send("menu rows").split("\x1e")):
        if i == 0 and rec.startswith("ok "):
            rec = rec[3:]
        parts = rec.split("\t")
        if len(parts) >= 2:
            out.append((parts[0], parts[1]))
    return out


def f2_short_screen(r, size, upright):
    """[phone layout] F2 stays on the screen at Menu size 100 and 150 %; sideways it shows about 5 rows; upright, Display >
    Frame interpolation's long help shows "more" and a tap on the help block opens the help card, Back closes it."""
    for scale in (150, 100):
        r.send("setting ui.scale %d" % scale, 0.8)
        f = fields(r.send("menu state"))
        y0 = float(f.get("head", "0,0").split(",")[0])
        ph = float(f.get("ph", "9"))
        check(y0 >= -1e-3 and y0 + ph <= 1.0 + 1e-3, "%s %d%%: F2 inside the screen, footer visible (y0=%.3f bottom=%.3f)" % (size, scale, y0, y0 + ph))
        if scale == 150:
            r.shot("05b_f2_display_150")
    r.send("setting ui.scale 100", 0.6)
    f = fields(r.send("menu state"))
    if not upright:
        check(int(f.get("shown", "0")) >= 5, "%s: F2 shows at least 5 rows (shown=%s)" % (size, f.get("shown")))
        return
    rows = f2_rows(r)
    want = next((i for i, (k, label) in enumerate(rows) if label.startswith("Frame interpolation")), -1)
    if want < 0:
        check(False, "%s: Display has a Frame interpolation row" % size)
        return
    for _ in range(len(rows) + 2):
        if int(fields(r.send("menu state")).get("sel", "-1")) == want:
            break
        r.send("press Down 60", 0.12)
    f = fields(r.send("menu state"))
    check(f.get("helpcut") == "1", "%s: Frame interpolation's help is cut and says more (helpcut=%s)" % (size, f.get("helpcut")))
    r.shot("06_f2_help_more")
    well = [float(v) for v in f.get("helpwell", "0,0,0,0").split(",")]
    tap(r, (well[0] + well[2]) / 2, (well[1] + well[3]) / 2)
    f = fields(r.send("menu state"))
    check(f.get("helpcard") == "1", "%s: a tap on the help block opens the help card (helpcard=%s)" % (size, f.get("helpcard")))
    r.shot("07_f2_help_card")
    r.send("press Backspace 60", 0.5)
    f = fields(r.send("menu state"))
    check(f.get("helpcard") == "0" and f.get("page") == "Display", "%s: Back closes the card, the page stays (helpcard=%s page=%s)" % (size, f.get("helpcard"), f.get("page")))


def f5_help_card(r, size):
    """[F5 help card] a trainer page with a cut help: more, the card opens (a tap; Tab on a desktop page without chips), Back
    closes it and the page stays."""
    for tab, path in (("teleport", "mod places"), ("cleo", "/"), ("mods", "/")):
        r.send("trainer tab " + tab, 0.4)
        r.send("trainer tab content", 0.4)
        r.send("trainer goto " + path, 1.0)
        f = fields(r.menu())
        n = int(f.get("n", "0") or 0)
        for _ in range(min(n, 40)):
            if f.get("helpcut") == "1":
                break
            r.send("press Down 60", 0.15)
            f = fields(r.menu())
        if f.get("helpcut") == "1":
            break
    else:
        check(False, "%s: a trainer page with a cut help (Mod places, CLEO, Mods; the data needs mods)" % size)
        return
    m = r.menu()
    stack = re.findall(r" /[^:/]+:\d+", m)
    print("  f5 help cut on %s: %s" % (tab, " ".join(stack)), flush=True)
    r.shot("08_f5_help_more")
    if "chip=" not in m and r.tag.startswith("desk"):
        r.send("press Tab 60", 0.5)
    else:
        well = [float(v) for v in f.get("helpwell", "0,0,0,0").split(",")]
        tap(r, (well[0] + well[2]) / 2, (well[1] + well[3]) / 2)
    f = fields(r.menu())
    check(f.get("helpcard") == "1", "%s: F5 (%s): the help card opens (helpcard=%s)" % (size, tab, f.get("helpcard")))
    r.shot("09_f5_help_card")
    r.send("press Backspace 60", 0.5)
    m = r.menu()
    f = fields(m)
    check(f.get("helpcard") == "0" and re.findall(r" /[^:/]+:\d+", m) == stack and f.get("focus") == "page",
          "%s: F5: Back closes the card, the page stays (helpcard=%s %s)" % (size, f.get("helpcard"), " ".join(re.findall(r" /[^:/]+:\d+", m))))


def layouts(r, size, checks, old_tuning):
    w, h = (int(v) for v in size.split("x"))
    upright = h > w * 1.1
    r.tag = "%s_%s" % (r.tag.split("_")[0], size)
    # F5: the hub, the tab list focused
    r.send("trainer close", 0.4)
    r.send("trainer open", 0.6)
    r.send("trainer tab rail", 0.8)
    m = r.menu()
    print("  hub:", m[:400], flush=True)
    r.shot("01_f5_hub")
    if checks and upright and not old_tuning:
        # [ux2] the tab list alone on the sheet: its header has an X, a tap on it closes the menu
        st = r.send("overlay state")
        mx = re.search(r"xclose=([\d.]+),([\d.]+)", st)
        check(mx is not None, "%s: the tab list alone has a close X (%s)" % (size, st[:80]))
        if mx:
            tap(r, float(mx.group(1)), float(mx.group(2)))
            f = fields(r.menu())
            check(f.get("open") == "0", "%s: a tap on the tab list's X closes the menu (open=%s)" % (size, f.get("open")))
        r.send("trainer open", 0.6)
        r.send("trainer tab rail", 0.6)
    r.send("trainer tab player", 0.3)
    r.send("trainer tab content", 0.8)
    m = r.menu()
    f = fields(m)
    r.shot("02_f5_player")
    if checks:
        check(f.get("help", "0").startswith("0"), "%s: no ABOUT panel beside the page (help=%s)" % (size, f.get("help")))
    # the tuning garage (CJ in a car)
    r.send("trainer tab vehicle", 0.4)
    r.send("trainer goto tuning", 3.0)
    m = r.menu()
    f = fields(m)
    print("  tuning:", m[:600], flush=True)
    r.shot("03_tuning")
    if checks and "/Tuning" in m:
        x0, pw = float(f.get("x0", "0")), float(f.get("w", "0"))
        if upright:
            check(f.get("place") == "bottom", "%s: tuning is a bottom sheet (place=%s)" % (size, f.get("place")))
            check(pw > 0.9, "%s: the sheet spans the width (w=%.3f)" % (size, pw))
            pic = min(float(f.get("pic1", "0")), 0.60)  # a tall picture: the sheet keeps its 40 % (menu_fit.cpp placeFor)
            check(float(f.get("y0", "0")) + 1e-3 >= pic, "%s: the sheet starts under the picture or at its 40 %% minimum (y0=%s pic1=%s)" % (size, f.get("y0"), f.get("pic1")))
        else:
            check(f.get("place") == "left", "%s: tuning is a left panel (place=%s)" % (size, f.get("place")))
            check(x0 + pw < 0.5, "%s: the panel's right edge (%.3f) is left of the middle: the car is not covered" % (size, x0 + pw))
            fs = float(f.get("fs", "0") or 0)
            if fs > 0:
                check(pw * w < 24.0 * fs - 1.0, "%s: the tuning page is narrower than the old 24 body sizes (%.0f < %.0f px)" % (size, pw * w, 24.0 * fs))
    if checks and "/Tuning" in m:
        if old_tuning:
            check("chips" not in f, "%s: SA_TUNE_CHIPS=0: no tuning chips (chip=%s)" % (size, f.get("chip")))
        else:
            chips = f.get("chips", "").split(",")
            check("Wheels" in chips and "Paint" in chips and "Extras" in chips, "%s: the garage has category chips (%s)" % (size, f.get("chips")))
    r.send("trainer goto tuning/wheels", 2.0)
    m = r.menu()
    f = fields(m)
    print("  tuning/wheels:", m[:300], flush=True)
    r.shot("04_tuning_wheels")
    if checks and not old_tuning:
        check(f.get("chip") == "Wheels", "%s: goto tuning/wheels picks the Wheels chip (chip=%s)" % (size, f.get("chip")))
        check(int(f.get("n", "0")) > 1, "%s: the Wheels chip lists the wheels in place (n=%s)" % (size, f.get("n")))
        r.send("trainer close", 0.6)
        r.send("trainer goto tuning", 2.0)
        f = fields(r.menu())
        check(f.get("chip") == "Wheels", "%s: the chip is remembered after closing (chip=%s)" % (size, f.get("chip")))
        r.send("trainer goto tuning/paint", 1.5)
        f = fields(r.menu())
        check(f.get("chip") == "Paint", "%s: the Paint chip (chip=%s)" % (size, f.get("chip")))
        r.shot("04b_tuning_paint")
        r.send("trainer goto tuning/body", 1.5)
        r.shot("04c_tuning_body")
    if checks:
        f5_help_card(r, size)
    r.send("trainer close", 0.8)
    # F2: the Display page
    r.send("menu Display", 1.0)
    r.shot("05_f2_display")
    if checks and not upright:
        f = fields(r.send("menu state"))
        fs, fw = float(f.get("ui_body", "0") or 0), float(f.get("w", "0") or 0)
        print("  f2: w=%.4f ui_body=%.2f" % (fw, fs), flush=True)
        if fs > 0:
            check(fw * w < 30.0 * fs - 1.0, "%s: F2 fits its rows, narrower than the old 30 body sizes (%.0f < %.0f)" % (size, fw * w, 30.0 * fs))
    if checks:
        f2_short_screen(r, size, upright)
    r.send("menu close", 0.6)
    # F6: free
    if not upright:
        r.send("press F6 80", 0.8)
        f = fields(r.menu())
        if checks:
            check(f.get("open") == "0", "%s: F6 opens nothing (open=%s)" % (size, f.get("open")))
        r.send("trainer close", 0.6)


OPTIONS = [  # name, argparse keywords
    ("--shots", {"default": None, "help": "a folder for the screenshots"}),
    ("--phone", {"action": "store_true", "help": "a phone: 390x844 points, then turned to 844x390"}),
    ("--size", {"default": "1280x720", "help": "the desktop window"}),
    ("--old-tuning", {"action": "store_true", "help": "SA_TUNE_CHIPS=0: the garage's one long list (no chips)"}),
    ("--car", {"default": "560", "help": "the car to tune (560 Sultan: many parts)"}),
    ("--no-checks", {"action": "store_true", "help": "only the screenshots (a build from before the change)"}),
    ("--tag", {"default": "", "help": "the screenshots' name prefix"}),
]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 49500)
    for name, extra in OPTIONS:
        ap.add_argument(name, **extra)
    a = ap.parse_args()
    if a.port == 47615:
        sys.exit("port 47615 is the one you play with: pick another (49500-49519)")
    if gamectl.available(a.port):
        sys.exit("port %d already answers: another game runs there" % a.port)
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    sizes = ["390x844", "844x390"] if a.phone else [a.size]
    env = {"PS2X_CONTROL": "1", "PS2X_HIDDEN_WINDOW": sizes[0], "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1", "SA_NATIVE_PEDS": "1"}
    if a.phone:
        env.update({"SA_UI_TOUCH": "1", "SA_UI_DPI": "163"})
    if a.old_tuning:
        env["SA_TUNE_CHIPS"] = "0"
    tag = a.tag or ("phone" if a.phone else "desk")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, timeout=60.0) as g:
        if not g.wait(600):
            sys.exit("the game did not answer")
        if not g.wait_player(420):
            sys.exit("no player (does the data dir have a save that loads?)")
        g.send("trainer god 1")
        g.send("trainer tp 2488.5 -1666.0 13.3")  # out of the house: Grove Street
        time.sleep(4.0)
        g.send("trainer veh %s drive" % a.car)  # CJ at the wheel: the tuning garage needs a car
        time.sleep(4.0)
        r = Run(g, a.shots, tag)
        for size in sizes:
            if size != sizes[0]:
                w, h = size.split("x")
                g.send("touch viewport %s %s" % (w, h))
                time.sleep(2.5)
            print("size", size, flush=True)
            layouts(r, size, not a.no_checks, a.old_tuning)
    print("%d failed" % len(check.fails) if check.fails else "all passed")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
