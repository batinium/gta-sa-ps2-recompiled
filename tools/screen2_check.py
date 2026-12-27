#!/usr/bin/env python3
"""The second screen (docs/ANDROID.md "A second screen") in one hidden game, with the test display SA_SECOND_SCREEN.

    python3 tools/screen2_check.py --exe build/sa --iso DISC --data DATA [--port 48110] [--size 1240x1080@300] [--pictures DIR]
                                   [--backend vulkan@moltenvk]
    python3 tools/screen2_check.py --game vcs|lcs --data DATA [--port N] [--size WxH@dpi] [--pictures DIR]   (needs VCS_ISO / LCS_ISO)
    python3 tools/screen2_check.py --game bully --iso DISC --data DATA --pictures DIR [--port N] [--size WxH@dpi ...]   (DATA holds a memory card)

Plugs a second display into a running game and takes it away again: the radar, the weapon, the bars, the clock, the money and
the stars are in its picture and not in the main one, and back in the main one without it; a finger on its buttons opens the
menus there and the game goes on with its input; a menu opened with the pad has the pad; a display that vanishes under an open
menu brings the menu back to the window; ten plugs in a row leave the game running. In every game (every_game() below): each part of the
HUD is on one screen, never both, never none, whatever its switch says, with the layouts, both sides and all buttons; a finger the
system takes away presses nothing, no picture is black or half a page when a menu opens or closes (no_flicker()), a finger there is none of the game's touch controls, and the renderer lets go of a lost display. With no second display nothing of it is
on. With --backend vulkan@moltenvk (a build with SA_RHI_VULKAN=1) the pictures also go through the real second swapchain, on a
headless surface (SA_SECOND_HEADLESS): what Android does, without a window. The host's frame rate with and without it is printed. Exits non-zero on a failure.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402


def crop(im, box):
    """The box given in the game's 640 x 448 picture, of a 4:3 screenshot."""
    sx, sy = im.width / 640.0, im.height / 448.0
    return im.crop((int(box[0] * sx), int(box[1] * sy), int(box[2] * sx), int(box[3] * sy)))


def difference(a, b):
    from PIL import ImageChops, ImageStat
    return sum(ImageStat.Stat(ImageChops.difference(a.convert("RGB"), b.convert("RGB"))).mean) / 3.0


def spread(im):
    from PIL import ImageStat
    return sum(ImageStat.Stat(im.convert("RGB")).stddev) / 3.0


def hud_in(im):
    """The health bar's red in the top right: the HUD is in this picture, wherever the player stands."""
    c = crop(im, (497, 18, 617, 132))
    px = c.tobytes()
    red = sum(1 for i in range(0, len(px), 3) if px[i] > 130 and px[i + 1] < 60 and px[i + 2] < 60)
    return red > 0.01 * c.width * c.height


class Screens:
    """The two pictures of one running game and the fingers on the second one. `send`: the game's control channel."""

    def __init__(self, send, out):
        self.send, self.out = send, out
        os.makedirs(out, exist_ok=True)

    def state(self):
        return gamectl.reply_fields(self.send("screen2 state"), 1)

    def second(self, name):
        from PIL import Image
        path = os.path.abspath(os.path.join(self.out, name + ".png"))
        r = self.send("screen2 shot " + path)
        return Image.open(path).convert("RGB") if r.startswith("ok") else None

    def window(self, name):
        from PIL import Image
        path = os.path.abspath(os.path.join(self.out, name + ".png"))
        if os.path.exists(path):
            os.remove(path)
        self.send("screenshot " + path)
        for _ in range(50):
            if os.path.exists(path) and os.path.getsize(path):
                break
            time.sleep(0.1)
        time.sleep(0.3)
        return Image.open(path).convert("RGB")

    def touch(self, what, fx, fy):
        self.send("screen2 touch %s %f %f" % (what, fx, fy))

    def tap(self, fx, fy, hold=0.15):
        self.touch("down", fx, fy)
        time.sleep(hold)
        self.touch("up", fx, fy)
        time.sleep(0.6)

    def buttons(self):
        return {k: [float(x) for x in v.split(",")] for k, v in gamectl.reply_fields(self.send("screen2 buttons"), 1).items()}

    def parts(self):
        """{part: (its box on the second screen 0..1, its box in the game's 640 x 448 picture)}"""
        f = {k: [float(x) for x in v.split(",")] for k, v in gamectl.reply_fields(self.send("screen2 parts"), 1).items()}
        return {k: (v, [f["main_" + k][i] * (448 if i % 2 else 640) for i in range(4)]) for k, v in f.items() if not k.startswith("main_")}


PARTS = ("radar", "weapon", "bars", "clock", "money", "wanted")


def still_held(log_path):
    """The renderer was waited for in vain. ("after 0 ms": the main thread asked, which lets go itself at the next frame.)"""
    return [t for t in open(log_path, errors="replace") if "the renderer still had the surface" in t and "after 0 ms" not in t]


def frame_rate_strip(send):
    """The frame rate strip: is it on the second screen, its box, what it says."""
    got = re.match(r"ok spot=\d+ box=([\d,.-]+) there=(\d) text=(.*)", send("stats"))
    return ("0", [], "") if not got else (got[2], [float(v) for v in got[1].split(",")], got[3])


def headline(im):
    """The line under a menu's title, the longest orange one: where it begins and ends, 0..1 of the width."""
    im = im.convert("RGB")
    best = (0, 0, 0)
    for y in range(0, im.height // 3):
        row = im.crop((0, y, im.width, y + 1)).tobytes()
        xs = [x for x in range(im.width) if row[3 * x] > 200 and 90 < row[3 * x + 1] < 240 and row[3 * x + 2] < row[3 * x] - 25]  # (it gets paler to the right)
        best = max(best, (len(xs), xs[0], xs[-1]) if xs else best)
    return best[1] / float(im.width), best[2] / float(im.width)


def no_flicker(s, check, hud, brief):
    """Every picture around opening and closing a menu there: the whole page or the menu, never black, never a page without its HUD, never both.
    hud: the game draws one; without (its pause menu is up) the page must come all the same, and soon.
    brief: parts whose box may be empty (the stars flash, Bully shows the item and the money for a moment only)."""
    from PIL import Image
    where = "with the HUD" if hud else "with no HUD drawn"
    path = os.path.abspath(os.path.join(s.out, "page_watch_%s.png" % ("hud" if hud else "none")))
    for menu, finger in (("settings", True), ("trainer", True), ("settings", False), ("trainer", False)):
        buttons, parts = s.buttons(), s.parts()
        s.send("screen2 watch start")
        time.sleep(0.3)
        s.tap(*buttons[menu])
        time.sleep(0.5)
        opened = s.state()["shows"]
        if finger:
            s.tap(0.915, 0.06)  # its X
        else:
            s.send("overlay close " + menu)
            time.sleep(0.4)
        time.sleep(0.4)
        closed = s.state()["shows"]
        gaps = [int(v) for v in s.send("screen2 watch " + path).split()[1:]]
        strip = Image.open(path).convert("RGB")
        h = strip.height // len(gaps)
        pictures = [strip.crop((0, i * h, strip.width, (i + 1) * h)) for i in range(len(gaps))]
        cut = lambda im, b: im.crop((int(b[0] * im.width), int(b[1] * im.height), int(b[2] * im.width), int(b[3] * im.height)))
        faces = [(x - 0.05, y - 0.02, x + 0.05, y + 0.02) for k, (x, y) in buttons.items() if k != menu]  # (its own is lit under the finger)
        kinds = ""
        for im in pictures:
            page = [difference(cut(im, b), cut(pictures[0], b)) < 6.0 for b in faces]
            holes = [p for p in parts if p not in brief and spread(cut(im, parts[p][0])) < 5.0]
            kinds += "B" if spread(im) < 3.0 else "m" if not any(page) else "x" if not all(page) else "h" if hud and holes else "p"
        check(opened == "menu" and closed != "menu" and re.fullmatch("p+m+p+", kinds) and max(gaps[1:]) < (300 if hud else 150),
              "%s opened and closed %s, %s: %s, at most %d ms between two" % (menu, "with a finger" if finger else "by the game", where, re.sub(r"(.)\1*", lambda k: "%s%d " % (k[1], len(k[0])), kinds).strip(), max(gaps[1:])))


def every_game(s, check, size, log_path, calm=lambda: None, parts=PARTS, brief=("wanted",)):
    """What the shared page does, the same in every game. The game is played, no menu is open, no second display is there. `parts`: the
    ones this game has there now; calm() brings back those it shows for a moment only."""
    send = s.send
    calm()
    send("screen2 plug " + size)
    time.sleep(2)
    everything = s.parts()
    check(sorted(everything) == sorted(parts), "every part of the HUD is there (%s)" % sorted(everything))
    time.sleep(6)  # the stars have flashed, the notices are gone
    for part in parts:  # each switch alone: in this picture then, and gone from the other
        box = everything[part][1]
        if parts != PARTS:
            calm()
        away = s.window("page_all_there")  # the world moves on: of now, and what it does to the box by itself
        moving = difference(crop(s.window("page_all_there"), box), crop(away, box))
        send("setting display.second_show_%s 0" % part)
        time.sleep(0.6)
        there = s.parts()
        for _ in range(12):  # the stars flash for some seconds when they come, a car drives by: any of these pictures will do
            here = s.window("page_%s_here" % part)
            seen = difference(crop(here, box), crop(away, box))
            good = seen > max(4.0, moving * 2.0)
            if good:
                break
            time.sleep(0.35)
            if parts != PARTS:
                calm()
        check(part not in there and good, "%s switched off there: in the main picture, the others there (%s; its place changed by %.1f, by itself %.1f)" %
              (part, sorted(there), seen, moving))
        send("setting display.second_show_%s 1" % part)
        time.sleep(0.6)

    if "wanted" in parts:  # two parts may touch (the stars and a digit of the money): each is whole all the same
        send("setting display.second_show_wanted 0")
        time.sleep(0.8)
        l, t, r, b = s.parts()["money"][0]
        digits = lambda im: im.crop((int(l * im.width), int(t * im.height), int(r * im.width), int((t + (b - t) * 0.6) * im.height)))
        alone = digits(s.second("page_money_alone"))
        send("setting display.second_show_wanted 1")
        calm()
        l, t, r, b = s.parts()["money"][0]
        both = digits(s.second("page_money_with_stars")).resize(alone.size)
        off = difference(alone, both)
        check(off < 4.0, "the money is whole beside the stars (%.2f)" % off)

    first = s.buttons()
    s.tap(*first["settings"])
    check(s.state()["shows"] == "menu", "the settings button opens the menu")
    check(s.state()["parts"] == "none", "with a menu there every part is in the main picture")
    l, r = headline(s.second("page_menu"))
    check(abs(l + r - 1.0) < 0.02 and r - l > 0.85, "the menu is in the middle and as wide as the screen (%.2f to %.2f)" % (l, r))
    send("overlay close settings")
    time.sleep(0.6)
    was = s.parts()
    send("screen2 hide " + parts[-1])  # a part that comes and goes: the others stay where they are, it is in the main picture meanwhile
    time.sleep(0.4)
    gone = s.parts()
    check(parts[-1] not in gone and all(gone[p][0] == was[p][0] for p in gone), "a part the game stops drawing leaves its room: nothing else moves")
    send("screen2 hide")
    time.sleep(0.4)
    check(s.parts()[parts[-1]][0] == was[parts[-1]][0], "and it comes back to the same place")
    x, y = first["settings"]
    s.touch("down", x, y)
    time.sleep(0.2)
    s.touch("cancel", x, y)
    time.sleep(0.6)
    check(s.state()["shows"] == "hud", "a finger the system takes away presses no button")

    send("touch on")
    time.sleep(0.5)
    pick = ("pad_on", "buttons", "presses", "stick")
    before = gamectl.reply_fields(send("touch"), 1)
    s.touch("down", 0.2, 0.9 if y < 0.5 else 0.3)
    time.sleep(0.2)
    s.touch("move", 0.3, 0.4)
    time.sleep(0.3)
    held = gamectl.reply_fields(send("touch"), 1)
    s.touch("up", 0.3, 0.4)
    check(all(before[k] == held[k] for k in pick), "a finger there is none of the game's touch controls (%s)" % {k: held[k] for k in pick})
    send("touch auto")

    seen = {}
    for layout in range(4):
        send("setting display.second_layout %d" % layout)
        for side in (0, 1):
            send("setting display.second_side %d" % side)
            time.sleep(0.5)
            seen[layout, side] = s.parts()
        s.second("page_layout_%d" % layout)
    area = lambda b: (b[2] - b[0]) * (b[3] - b[1])
    radar = [area(seen[k, 0]["radar"][0]) if k < 3 else 0 for k in range(4)]
    other = "bars" if "bars" in parts else "weapon"
    bars = [area(seen[k, 0][other][0]) if k < 3 else 0 for k in range(4)]
    check(radar[0] > radar[2] > radar[1] and bars[0] < bars[2] < bars[1], "large minimap, same size, large status: sizes go that way (%s, %s)" % (radar, bars))
    check(seen[3, 0] == {} and s.state()["shows"] == "buttons", "Buttons only: the HUD is in the main picture")
    check(all(seen[k, 0]["radar"][0][:2] != seen[k, 1]["radar"][0][:2] for k in range(3)), "Minimap side: it is on the other side")
    send("setting display.second_layout 0")
    send("setting display.second_side 0")
    keys = ("trainer", "settings", "multiplayer", "achievements", "quicksave", "quickload", "screenshot", "fastforward")
    for k in keys:
        send("setting display.second_button_%s 1" % k)
    time.sleep(0.6)
    many = s.buttons()
    check(len(many) >= len(first) + 1 and "screenshot" in many, "more buttons switched on: %s" % sorted(many))
    s.second("page_all_buttons")
    if "fastforward" in many:
        s.tap(*many["fastforward"])
        s.second("page_fast_forward")
        s.tap(*many["fastforward"])
    for k in keys:
        send("setting display.second_button_%s %d" % (k, k == "settings"))
    send("setting display.second_show_weapon 0")
    send("setting display.second_show_clock 0")
    send("setting display.second_layout 1")
    send("setting display.second_side 1")
    time.sleep(0.8)
    check(sorted(s.buttons()) == ["settings"] and sorted(s.parts()) == sorted(set(parts) - {"weapon", "clock"}), "one button, without the weapon and the clock: %s" % s.state()["parts"])
    calm()
    s.second("page_custom_second")
    s.window("page_custom_main")
    for k in keys:
        send("setting display.second_button_%s %d" % (k, k in keys[:4]))
    for k in ("show_weapon 1", "show_clock 1", "layout 0", "side 0"):
        send("setting display.second_" + k)
    time.sleep(0.6)
    check(sorted(s.buttons()) == sorted(first) and s.parts().keys() == everything.keys(), "and back")

    no_flicker(s, check, True, brief)
    send("press escape 150")  # the pause menu: no HUD is drawn
    time.sleep(3)
    no_flicker(s, check, False, brief)
    send("press escape 150")
    time.sleep(2)
    calm()

    film = os.path.abspath(os.path.join(s.out, "page_film.mp4"))
    started = send("screen2 record " + film)
    time.sleep(3)
    ended = send("screen2 record stop")
    away = s.window("page_all_there")
    check(started.startswith("ok") and ended.startswith("ok") and int(ended.split()[1]) > 45 and os.path.getsize(film) > 1000, "recorded: %s, %s" % (started, ended))
    send("screen2 unplug")
    time.sleep(1)
    if parts != PARTS:
        calm()
    after = s.window("page_after")
    check(s.state()["parts"] == "none" and all(difference(crop(after, everything[p][1]), crop(away, everything[p][1])) > 4.0 for p in ("radar", "bars", "money") if p in parts),
          "the display is gone: the HUD is in the main picture")
    check(not still_held(log_path), "the renderer let go of every lost display in time")

    send("screen2 plug 1920x1080@320")  # wide: the menu leaves the HUD its room
    time.sleep(1.5)
    without = s.parts()
    check(frame_rate_strip(send)[0] == "0", "the frame rate is not there unless you ask for it")
    send("setting display.second_show_fps 1")
    time.sleep(1.6)
    there, box, text = frame_rate_strip(send)
    s.second("page_frame_rate")
    now = s.parts()
    check(there == "1" and any(c.isdigit() for c in text) and box[3] < 1080 * min(b[1] for b, _ in now.values()) and sorted(now) == sorted(without),
          "asked for, it is there over the HUD, with Show frame rate off (%s at %s)" % (text, box))
    send("setting display.second_show_fps 0")
    time.sleep(0.4)
    check(s.parts() == without and frame_rate_strip(send)[0] == "0", "and gone again, everything as before")
    s.tap(*s.buttons()["settings"])
    wide, (l, r) = s.parts(), headline(s.second("page_menu_wide"))
    check(sorted(wide) == sorted(parts) and all(b[2] <= l + 0.01 for b, _ in wide.values()) and r > 0.95,
          "on a wide screen the HUD stays there, beside the menu (%s; the menu from %.2f to %.2f)" % (sorted(wide), l, r))
    send("overlay close settings")
    time.sleep(0.6)
    send("screen2 unplug")
    time.sleep(1)


def menus_and_plugs(s, check, sizes, walk, pause_menu, calm, own_rows, frames):
    """The menus there, worked by a finger and by the pad, and a display that comes and goes. `walk()`: how far the player gets with a key held;
    `pause_menu(name)`: (the main picture under the game's own menu, the HUD's vertices there); `own_rows`: settings of this game's own; `frames()`: how many
    pictures the game has made."""
    paused, _ = pause_menu("main_pause_without")
    s.send("screen2 plug " + sizes[0])
    time.sleep(1.5)
    with_it, verts = pause_menu("main_pause_with")
    check(difference(paused, with_it) < 2.0 and int(verts) == 0, "the pause menu is the same picture on the main screen, no part of it there (%.2f, %s)" % (difference(paused, with_it), verts))
    for menu in ("settings", "trainer", "multiplayer", "achievements"):
        if menu not in s.buttons():
            continue
        s.tap(*s.buttons()[menu])
        st, far = s.state(), walk()
        check(st["shows"] == "menu" and st["touchowned"] == "1" and far > 1.0, "a finger opens %s there and the game goes on (walked %.1f m)" % (menu, far))
        s.second("second_" + menu)
        s.window("main_" + menu)
        s.send("overlay close " + menu)
        time.sleep(0.6)
        check(s.state()["touchowned"] == "0" and s.state()["shows"] == "hud", "%s closed: the HUD is there again" % menu)
    s.send("overlay open trainer")
    time.sleep(0.8)
    st, far = s.state(), walk()
    check(st["shows"] == "menu" and st["touchowned"] == "0" and far < 0.3, "a menu opened another way is there too, and the game stands still (%.1f m)" % far)
    s.send("screen2 unplug")  # under the open menu
    time.sleep(1.2)
    check(s.state()["active"] == "0" and "trainer=1" in s.send("overlay list"), "unplugged under a menu: it is still open, in the window")
    s.window("main_menu_back")
    s.send("overlay close trainer")
    for i in range(10):
        s.send("screen2 plug " + ("1240x1080@300" if i % 2 else "640x960@200"))
        time.sleep(0.12 if i % 3 else 0.01)
        s.send("screen2 unplug")
        time.sleep(0.08)
    time.sleep(1)
    f0 = frames()
    time.sleep(1)
    check(s.state()["active"] == "0" and frames() > f0 + 10, "ten quick plugs: the game runs on")
    s.send("screen2 plug 1920x1080@160 tv")
    time.sleep(1)
    check(s.state()["active"] == "0", "Auto leaves a TV alone")
    s.send("screen2 unplug")
    rows = {}
    for there in (0, 1):  # the settings' rows, without and with a second display
        s.send("screen2 plug " + sizes[0] if there else "screen2 unplug")
        time.sleep(1)
        s.send("menu expand Display")
        time.sleep(1)
        rows[there] = s.send("menu rows")
        s.send("menu close")
        time.sleep(0.5)
    names = ("Second screen layout", "Minimap side", "Minimap there", "Settings button") + own_rows
    check(all(n in rows[1] and n not in rows[0] for n in names), "the settings have its rows only with a second display")
    s.send("screen2 unplug")
    for size in sizes:
        time.sleep(0.6)
        s.send("screen2 plug " + size)
        time.sleep(1.5)
        calm()
        s.second("second_" + size.split("@")[0])
        s.window("main_with_" + size.split("@")[0])
        s.send("screen2 unplug")
        time.sleep(1)


def keys_to_play(s, at, page_opens, page_closes):
    """`walk(ms)`: the metres walked with W and S in turn; `pause_menu(name)`: its picture and what the second screen drew of the HUD then."""
    way = ["S", "W"]

    def walk(ms=1200):  # there and back: nothing stands in the way for long
        a0 = at()
        way.reverse()
        s.send("press %s %d" % (way[0], ms))
        time.sleep(ms / 1000.0 + 0.4)
        return sum((x - y) ** 2 for x, y in zip(a0, at())) ** 0.5

    def pause_menu(name):
        s.send("press Escape 150")
        time.sleep(page_opens)
        im = s.window(name)
        verts = s.state()["hudverts"]
        s.send("press Escape 150")
        time.sleep(page_closes)
        return im, verts

    return walk, pause_menu


def nothing_on(s, check):
    st = s.state()
    check(st["display"] == "0" and st["active"] == "0" and st["drawn"] == "0" and st["parts"] == "none", "no second display: nothing on (%s)" % st)


def stories(argv):
    """Vice City Stories and Liberty City Stories, from a new game."""
    import argparse
    ap = argparse.ArgumentParser(prog="screen2_check.py --game vcs|lcs")
    ap.add_argument("--game", choices=("vcs", "lcs"), required=True)
    ap.add_argument("--port", type=int, default=48110)
    ap.add_argument("--data", required=True, help="a scratch folder")
    ap.add_argument("--size", nargs="+", default=["1240x1080@300"], help="the first gets every check, the others a picture")
    ap.add_argument("--pictures", required=True)
    a = ap.parse_args(argv)
    os.environ["VCS_TOOLS_GAME"] = a.game
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "games", "stories", "tools"))
    import lcs_test
    import rig
    check = gamectl.Checks()
    env = {"PS2X_HIDDEN_WINDOW": "1280x960", "PS2X_CAPTURE_SIZE": "1280x960"}
    data = os.path.abspath(a.data)
    g = (rig.Game.start(name="screen2_check", port=a.port, data_dir=data, env=env, seconds=1200) if a.game == "vcs" else
         lcs_test.Lcs.start(port=a.port, data=data, env=env, seconds=1200))
    s = Screens(lambda line: gamectl.send(line, port=a.port, timeout=70), a.pictures)
    try:
        g.new_game()
        for _ in range(60):  # what is left of the opening: until the game draws a HUD
            if len([r for r in s.send("hud draws").split(";")[1:] if r.split()[0] != "-"]) >= 10:
                break
            s.send("press Shift")
            time.sleep(2)
        if a.game == "lcs":
            g.pass_first_mission()  # nobody is wanted before it, so there are no stars
            time.sleep(5)
        for line in ("toggle god 1", "toggle police 1", "money 1234567", "loadout 1", "heal"):
            s.send("trainer " + line)
        nothing_on(s, check)
        at = lambda: g.pos() if a.game == "lcs" else g.player()[1]
        walk, pause_menu = keys_to_play(s, at, 3, 2)

        def calm():  # three stars, and nobody has caught him yet
            s.send("trainer setwanted 0")
            s.send("trainer setwanted 3")
            time.sleep(0.8)

        every_game(s, check, a.size[0], getattr(g, "log_path", None) or g.log, calm)
        s.send("trainer setwanted 0")
        menus_and_plugs(s, check, a.size, walk, pause_menu, calm, ("Wanted level there", "Fast forward button"),
                        lambda: int(s.send("frames").split()[1]))
        check(not still_held(getattr(g, "log_path", None) or g.log), "no display was lost with its surface in use")
    finally:
        g.quit()
    print("%s: %d failure(s)" % (a.game, len(check.fails)))
    return 1 if check.fails else 0


def bully(argv):
    """Bully, from a memory card with a save (it loads by itself), at the school's gate."""
    import argparse
    ap = argparse.ArgumentParser(prog="screen2_check.py --game bully")
    ap.add_argument("--game", choices=("bully",), required=True)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--port", type=int, default=48110)
    ap.add_argument("--data", required=True, help="a scratch data folder with a memory card (mc0); it is used as it is")
    ap.add_argument("--size", nargs="+", default=["1240x1080@300"], help="the first gets every check, the others a picture")
    ap.add_argument("--pictures", required=True)
    a = ap.parse_args(argv)
    check = gamectl.Checks()
    env = {"PS2X_HIDDEN_WINDOW": "1280x960", "PS2X_CAPTURE_SIZE": "1280x960", "BULLY_SKIP_MOVIES": "1", "BULLY_SCHOLARSHIP": "0"}
    with gamectl.HiddenGame(game="bully", iso=a.iso, data=a.data, port=a.port, copy_exe=False, copy_data=False, env=env) as g:
        s = Screens(lambda line: g.send(line, 70), a.pictures)
        g.wait(600)
        end = time.time() + 180
        while time.time() < end and not s.send("situation").startswith("ok walking"):
            time.sleep(2)
        s.send("call ClockSet 11 0; PlayerSetPosXYZArea 270 -73 7 0; DisablePunishmentSystem true")
        time.sleep(15)
        s.send("call GiveWeaponToPlayer 303")
        time.sleep(4)
        nothing_on(s, check)
        at = lambda: [float(v) for v in s.send("call PlayerGetPosXYZ").split()[-3:]]
        walk, pause_menu = keys_to_play(s, at, 4, 3)

        def calm():  # the item's picture and the money are shown for a few seconds after a change
            s.send("press 0 100")
            time.sleep(0.3)
            s.send("press 1 100")
            s.send("call PlayerAddMoney 100")
            time.sleep(0.9)

        every_game(s, check, a.size[0], g.log_path, calm, ("radar", "weapon", "money"), ("weapon", "money"))
        menus_and_plugs(s, check, a.size, walk, pause_menu, calm, ("Clock and timer there", "Race display there"),
                        lambda: int(gamectl.reply_fields(s.send("perf"), 1)["probed_frames"]))
        check(not still_held(g.log_path), "no display was lost with its surface in use")
    print("bully: %d failure(s)" % len(check.fails))
    return 1 if check.fails else 0


def main():
    if any(v == "--game" or v.startswith("--game=") for v in sys.argv[1:]):
        return (bully if "bully" in sys.argv or "--game=bully" in sys.argv else stories)(sys.argv[1:])
    ap = gamectl.hidden_parser(__doc__, 48110, keep=True, save="outside")
    ap.add_argument("--size", default="1240x1080@300")
    ap.add_argument("--pictures", help="keep the pictures here")
    ap.add_argument("--backend", help="as in tools/backend_parity.py: metal, vulkan@moltenvk")
    ap.add_argument("--env", nargs="*", default=[], help="extra K=V for the game")
    a = ap.parse_args()
    check = gamectl.Checks()
    env = {"SA_ASPECT": "43", "SA_HUD_SHOW": "1"}
    env.update(kv.split("=", 1) for kv in a.env)
    swapchain = False
    if a.backend:
        import tempfile
        import backend_parity
        env.update(backend_parity.backend_env(a.backend, tempfile.mkdtemp(prefix="screen2_driver_"))[1])
        swapchain = a.backend.startswith("vulkan")
        if swapchain:
            env["SA_SECOND_HEADLESS"] = "1"
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, keep=a.keep, prefix="screen2_", save=a.save) as g:
        out = a.pictures or g.work
        both = Screens(g.send, out)
        state, second, window, tap = both.state, both.second, both.window, both.tap

        def button(name):
            return both.buttons()[name]

        g.boot()
        g.skip_cutscenes()
        g.wait_player()
        g.run("trainer weather 1", "trainer time 12 0 freeze")
        time.sleep(8)
        s = state()
        check(s["display"] == "0" and s["active"] == "0" and s["drawn"] == "0", "no second display: nothing on (%s)" % s)

        def perf():
            runs = [g.perf() for _ in range(3) if time.sleep(1.5) is None]
            return {k: sorted(float(p[k]) for p in runs)[1] for k in ("host_fps", "frame_ms", "game_ms", "render_ms", "gl_ms")}

        def walk(ms=1200):
            """How far the player gets with the forward key held."""
            at = lambda: [float(v) for v in gamectl.reply_fields(g.send("trainer status"), 1)["pos"].split(",")]
            a0 = at()
            g.send("press W %d" % ms)
            time.sleep(ms / 1000.0 + 0.4)
            b0 = at()
            return sum((x - y) ** 2 for x, y in zip(a0, b0)) ** 0.5

        def pause_menu(name):
            g.send("press Escape 150")
            time.sleep(2.5)
            im = window(name)
            g.send("press Escape 150")
            time.sleep(2)
            return im

        off = perf()
        paused = pause_menu("main_pause_without")
        before = window("main_without")

        g.send("screen2 plug " + a.size)
        time.sleep(2)
        s = state()
        check(s["active"] == "1" and s["shows"] == "hud" and int(s["hudverts"]) > 100, "plugged in mid-game: the HUD is there (%s)" % s)
        with_hud = window("main_with")
        there = second("second_hud")
        radar, cluster = (34, 338, 140, 432), (497, 18, 617, 132)
        check(difference(crop(before, radar), crop(with_hud, radar)) > 12, "the radar is gone from the main picture")
        check(difference(crop(before, cluster), crop(with_hud, cluster)) > 8, "the cluster is gone from the main picture")
        check(there is not None and spread(there) > 15, "the second screen's picture is not empty")
        on = perf()
        check(difference(paused, pause_menu("main_pause_with")) < 2.0, "the game's pause menu is the same picture on the main screen")

        x, y = button("settings")
        tap(x, y)
        s = state()
        check(s["shows"] == "menu" and s["touchowned"] == "1", "a finger opens the settings there (%s)" % s)
        check("settings=1" in g.send("overlay list"), "the settings menu is open")
        second("second_settings")
        far = walk()
        check(far > 1.0, "the game goes on with its input under it (walked %.1f m)" % far)
        w = window("main_settings")
        check(hud_in(before) and not hud_in(with_hud) and hud_in(w), "the HUD is back in the main picture while a menu fills the other")
        g.send("overlay close settings")
        time.sleep(0.5)
        check(state()["touchowned"] == "0", "closed: the pad rule is as before")

        if "trainer" in gamectl.reply_fields(g.send("screen2 buttons"), 1):
            x, y = button("trainer")
            tap(x, y)
            far = walk()
            check(state()["touchowned"] == "1" and far > 1.0, "the trainer opened by a finger leaves the game its input (walked %.1f m)" % far)
            second("second_trainer")
            g.send("overlay close trainer")
            time.sleep(0.5)
        g.send("trainer open")
        time.sleep(0.8)
        s = state()
        check(s["shows"] == "menu" and s["touchowned"] == "0", "a menu opened another way is there too and owns the pad (%s)" % s)
        far = walk()
        check(far < 0.3, "the game stands still under it (%.1f m)" % far)
        g.send("padnav press down")
        time.sleep(0.4)
        second("second_trainer_pad")

        g.send("screen2 unplug")  # under the open menu
        time.sleep(1.2)
        s = state()
        check(s["display"] == "0" and s["active"] == "0", "unplugged under a menu: off (%s)" % s)
        check("trainer=1" in g.send("overlay list"), "the menu is still open")
        window("main_menu_back")
        g.send("overlay close trainer")
        time.sleep(1)
        after = window("main_after")
        check(hud_in(after), "the HUD is back in the main picture")

        for i in range(10):
            g.send("screen2 plug " + ("1240x1080@300" if i % 2 else "640x960@200"))
            time.sleep(0.12 if i % 3 else 0.01)
            g.send("screen2 unplug")
            time.sleep(0.08)
        time.sleep(1)
        s = state()
        check(s["active"] == "0" and g.proc.poll() is None, "ten quick plugs: the game runs on (%s)" % s)
        rows = g.send("setting display.second_screen")
        check(rows == "ok 0", "the setting starts at Auto (%s)" % rows)
        g.send("screen2 plug 1920x1080@160 tv")
        time.sleep(1)
        check(state()["active"] == "0", "Auto leaves a TV alone")
        g.send("setting display.second_screen 2")
        time.sleep(1)
        s = state()
        check(s["active"] == "1" and s["shows"] == "buttons", "Menus: there, without the HUD (%s)" % s)
        menus = window("main_mode_menus")
        check(hud_in(menus), "Menus: the HUD stays in the main picture")
        g.send("setting display.second_screen 1")
        time.sleep(1)
        check(state()["active"] == "0", "Off: nothing there")
        g.send("setting display.second_screen 0")
        g.send("screen2 unplug")
        time.sleep(0.5)
        g.send("screen2 plug 720x1280@260")
        time.sleep(1.5)
        second("second_tall")
        s = state()
        if swapchain:
            check(int(s["shown"]) > 50 and s["lost"] == "0", "the second swapchain showed the pictures, none lost")
            log = open(g.log_path).read()
            check("(no window)" not in log and "not shown on the second" not in log, "every plug got its swapchain")
        g.send("screen2 unplug")
        time.sleep(1)
        g.run("trainer god 1", "trainer money set 1234567", "trainer weapon 31 500")

        def stars():
            g.send("trainer wanted 0")
            g.send("trainer wanted 3")
            time.sleep(0.8)
        every_game(both, check, a.size, g.log_path, stars)
        print("main picture without: %s" % off)
        print("main picture with:    %s" % on)
        print(g.send("screen2 state"))
    print("%d failure(s)" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
