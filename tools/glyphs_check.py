#!/usr/bin/env python3
"""Hidden check of the button prompts' device detection (src/core/input/prompt_device.cpp `frame`, docs/CONTROLS.md "Button prompts").

    python3 tools/glyphs_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/>

Starts the game hidden (own control port, a copy of the data dir) and drives Auto with the control channel's `glyphs sim`
(one frame of real mouse use / of a gamepad button; hidden runs have neither):
  - a gamepad press makes the game text name the gamepad, and it STAYS there for seconds while nothing else is used
    (the old detector read the last takeMouseMotion value, stale in menus, and flipped back to the keyboard next frame)
  - mouse use switches back to the keyboard; the next gamepad press switches to the gamepad again
  - the rewritten text follows (xbox: `(A)`), and so do the settings menu / trainer footers (padPrompts)
  - a fixed setting (`setting controls.prompts`) is not touched by any of it
Then our own pictures of a pad's buttons (src/game/sa_padicons.h), with a help text up that names all fourteen:
  - Xbox, Nintendo and PlayStation pads: the renderer draws each of the fourteen, the text keeps the game's tokens
  - from the keyboard (words) to a pad and back while the text is up; touch and "Original PS2 icons": the disc's pictures
  - the Modern layout still knows that a text names L1 / L2; `glyphs icons off`: words for an Xbox pad, as SA_PAD_ICONS=0
A dance and the lowrider contest (rhythm_check.py's scripts, without a player), with the pad changed in the middle: `rhythm`.
And in a second game, with a mod that brings pictures of L2 (ps2btns.txd/l2.png) and of the D-pad's up (a PC pcbtns.txd): the
mod's are drawn, ours for the other twelve; then the driving school's lesson list, whose prompts are one button alone.
--only tutorial: one phone-sized hidden run with stock help texts, Classic remaps and Modern touch controls.
--shots DIR: pictures of all that at --size (default 1280x960, tutorial 2400x1080). --only device|icons|rhythm|mod|tutorial. Exits non-zero on a failure.
"""
import argparse
import os
import struct
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402
import rhythm_check  # noqa: E402
from pngio import encode  # noqa: E402

TOKENS = {"x": "cross", "o": "circle", "q": "square", "t": "triangle", "u": "up", "d": "down", "<": "left", ">": "right",
          "k": "l1", "m": "l2", "a": "l3", "j": "r1", "v": "r2", "c": "r3"}
UNSET = ("SA_PROMPTS", "SA_GLYPHS", "SA_PAD_ICONS")


def text_mod(folder):
    """a mod whose text, one with every button, stands in for one of the game's help texts"""
    os.makedirs(folder)
    with open(os.path.join(folder, "glyphs.fxt"), "w", encoding="utf-8") as f:
        f.write("HELP53 Press %s\n" % " ".join("~%s~" % t for t in TOKENS))
        f.write("HELP54 Halte ~j~ gedr\u00fcckt, um zu zielen, und dr\u00fccke dann ~o~, um zu schie\u00dfen. Mit ~k~ und ~v~ wechselst du das Ziel, "
                "mit ~t~ steigst du in ein Fahrzeug ein.\n")
    return folder


def inside(x, y, w, h):
    """see-through around it, as the disc's: the loader leaves out a mod's picture that is not"""
    return 4 <= x < w - 4 and 4 <= y < h - 4


def pc_txd(name, colour, side=32):
    """a PC texture dictionary: a 32-bit square of one colour"""
    def chunk(kind, body):
        return struct.pack("<III", kind, len(body), 0x1803FFFF) + body
    r, g, b = colour
    pixels = b"".join(bytes((b, g, r, 255 if inside(x, y, side, side) else 0)) for y in range(side) for x in range(side))
    head = struct.pack("<II32s32sIIHHBBBBI", 9, 0x1102, name.encode(), b"", 0x500, 21, side, side, 32, 1, 4, 1, len(pixels))
    return chunk(0x16, chunk(1, struct.pack("<HH", 1, 0)) + chunk(0x15, chunk(1, head + pixels) + chunk(3, b"")) + chunk(3, b""))


class Prompts:
    def __init__(self, g, check, shots):
        self.c, self.check, self.shots = g.send, check, shots

    def field(self, name):
        return [t.split("=")[1] for t in self.c("glyphs").split() if t.startswith(name + "=")][0]

    def shot(self, name):
        if self.shots:
            self.c("screenshot " + os.path.join(self.shots, name + ".png"))

    def drawing(self):
        """ours that are drawn now: whose count moves (the counts begin again now and then)"""
        def counts():
            return dict(t.split(":") for t in self.c("glyphs icons").split()[2:])
        out, before = set(), counts()
        for _ in range(8):
            time.sleep(0.2)
            now = counts()
            out |= {n for n, v in now.items() if v != before.get(n)}
            before = now
        return out

    def device(self, last, icons, words, want):
        """the device used last: which pictures, does the rewrite write words, which of ours are drawn"""
        self.c("glyphs last " + last)
        time.sleep(1.0)
        before = int(self.field("rewritten"))
        got = self.drawing()
        wrote = int(self.field("rewritten")) > before
        state = self.field("icons")
        self.check(state == icons and wrote == words and got == want, "%s: %s pictures, %s, %s" % (
            last, state, "words" if wrote else "no words",
            "%d of ours drawn" % len(got) if got == want else "ours missing %s, too many %s" % (sorted(want - got), sorted(got - want))))


def pad_icons(p):
    c, everything = p.c, set(TOKENS.values())
    c("setting controls.prompts 0")
    c("setting controls.pad_layout 0")
    c("native 0512 'HELP53'")  # a help text that stays
    for device in ("keyboard", "xbox", "nintendo", "playstation", "keyboard", "touch", "xbox"):  # the same text all the time
        pad = device not in ("keyboard", "touch")
        p.device(device, device if pad else "disc", device == "keyboard", everything if pad else set())
        p.shot("help_" + device)
    c("setting controls.prompts 1")
    p.device("xbox", "disc", False, set())
    p.shot("help_original")
    c("setting controls.prompts 3")
    p.device("playstation", "nintendo", False, everything)
    c("setting controls.prompts 0")
    c("setting controls.pad_layout 1")
    c("glyphs last xbox")
    time.sleep(1)
    p.check(int(p.field("bumpers"), 16), "Modern layout: the text's L1 / L2 are noticed with pictures too (%s)" % p.field("bumpers"))
    p.shot("help_xbox_modern")
    words = {"x": "A", "o": "B", "q": "X", "t": "Y", "k": "LB", "m": "LT", "a": "LS", "j": "RB", "v": "RT", "c": "RS"}  # what each picture shows
    pictures = c("glyphs text playstation " + " ".join("~%s~" % t for t in words)).split()[1:]
    named = c("glyphs text xbox " + " ".join("~%s~" % t for t in words)).split()[1:]
    p.check(["(%s)" % words.get(t.strip("~")) for t in pictures] == named, "Modern layout: the pictures are the buttons the words name (%s)" % " ".join(named))
    c("setting controls.pad_layout 0")
    c("glyphs icons off")
    p.device("xbox", "off", True, set())
    p.shot("help_xbox_words")
    c("glyphs icons on")
    p.device("xbox", "xbox", False, everything)
    c("native 03E6")  # no help text
    c("press Escape")
    time.sleep(2)
    for device in ("xbox", "nintendo", "playstation"):
        c("glyphs last " + device)
        time.sleep(1)
        p.shot("pause_" + device)
    c("press Escape")  # out of the menu
    time.sleep(2)


def rhythm(g, p):
    """a dance: its steps are ours for a PlayStation pad, at once after a change of pads; for the others they are the disc's arrows
    (sa_timing_rhythm.cpp DANCEKEYS), with ours in "Hold to quit" only. The lowrider contest: the stick's arrows, no button at all"""
    c = p.c
    c("setting controls.prompts 0")
    c("glyphs last xbox")
    for number, (name, text) in enumerate((("dance", rhythm_check.DANCE % {"song": 2}), ("hop", rhythm_check.HOP % dict(rhythm_check.PADS, song=0)))):
        c("timing rhythm log 390000")
        rhythm_check.start_script(g, text, rhythm_check.PLACE + number * rhythm_check.ROOM)
        p.check(gamectl.until(lambda: rhythm_check.number_in(c("timing rhythm"), "rows") > 60, 60), "%s: it runs" % name)
        time.sleep(5)  # the first steps come in
        for device in ("xbox", "nintendo", "playstation", "xbox"):
            c("glyphs last " + device)
            time.sleep(0.2)
            p.shot("%s_%s" % (name, device))
            state, got = p.field("icons"), p.drawing() | p.drawing()
            right = not got if name == "hop" else got == {"triangle"} if device != "playstation" else len(got) > 1 and got <= {"cross", "circle", "square", "triangle"}
            p.check(state == device and right, "%s: %s pictures, ours drawn: %s" % (name, state, " ".join(sorted(got)) or "none"))
        rhythm_check.end_song(g, name, True, time.sleep)


def modded(g, p):
    from school_check import Run
    Run(g, "driving", [])  # to the lesson list
    p.c("setting controls.prompts 0")
    for device in ("keyboard", "playstation", "xbox", "nintendo"):
        p.c("glyphs last " + device)
        time.sleep(1.5)
        p.shot("school_" + device)
    got = p.drawing()
    p.check(got, "the school's list draws ours: %s" % " ".join(sorted(got)))
    p.c("native 0512 'HELP53'")
    p.device("xbox", "xbox", False, set(TOKENS.values()) - {"l2", "up"})
    p.shot("help_xbox_mod")
    for device in ("xbox", "nintendo", "playstation"):
        p.c("glyphs last " + device)
        p.c("native 0512 'HELP54'")
        time.sleep(1.5)
        p.shot("help_long_" + device)


def device_changes(g, check):
    c = g.send

    def field(name):
        return [t.split("=")[1] for t in c("glyphs").split() if t.startswith(name + "=")][0]

    c("glyphs on")
    c("setting controls.prompts 0")
    c("setting controls.pad_layout 0")  # The Xbox text check below expects Classic (Circle = B).
    # Force a missed button through SDL's pointer path even on layouts where a drag turns the camera.
    c("touch off")
    c("glyphs last touch")
    try:
        check(c("touch down 1 0.5 0.5").startswith("ok"), "unclaimed finger down")
        time.sleep(0.4)
        check(field("active") == "touch", "held touch pointer keeps the PS2 symbols")
    finally:
        c("touch up 1 0.5 0.5")
        c("touch auto")
    time.sleep(0.2)
    check(field("last") == "touch", "lifting the finger keeps touch prompts")
    c("glyphs sim mouse")
    time.sleep(0.3)
    check(field("active") == "keyboard", "real mouse activity still changes touch prompts")
    c("touch on")
    time.sleep(0.3)
    check(c("touch down 2 @CROSS").startswith("ok"), "press the Cross touch control")
    time.sleep(0.2)
    c("touch up 2 @CROSS")
    check(field("active") == "touch", "a touch button restores the PS2 symbols")
    c("touch auto")
    c("key W down")
    time.sleep(0.2)
    c("key W up")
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


def tutorial(p):
    """Real disc messages, without the FXT fixture. The boot helper used Shift to load the save."""
    c, check = p.c, p.check

    def pad_family():
        # platform_sdl3.cpp reports PlayStation for a virtual touch pad too.
        # The stand-in's buttons use the reported family, independent of the active style.
        return {"0": "xbox", "1": "xbox", "2": "playstation", "3": "nintendo"}[p.field("family")]

    def capture(label, device, icons, tokens, expected=None):
        def ready():
            return p.field("active") == device and p.field("icons") == icons
        check(gamectl.until(ready, 3), label + " " + c("glyphs"))
        time.sleep(0.6)
        text = c("glyphs text active " + tokens)
        check(text == "ok " + expected if expected is not None else text.startswith("ok (") and "~" not in text,
              label + " " + text)
        p.shot(label)

    for cmd in ("setting controls.keymap 0", "setting controls.pad_roles 0", "setting controls.prompts 0",
                "setting controls.steady_camera 1", "setting controls.pad_layout 0", "touch on"):
        c(cmd)
    time.sleep(0.5)
    c("native 0512 'ANSWER'")  # Press L1 to answer your cell phone.
    try:
        check(c("touch down 2 @CROSS").startswith("ok"), "touch control available")
        time.sleep(0.25)
    finally:
        c("touch up 2 @CROSS")
    capture("phone_touch", "touch", "disc", "~k~", "~k~")
    c("key W down")
    time.sleep(0.25)
    c("key W up")
    capture("phone_keyboard", "keyboard", "disc", "~k~")
    c("setting controls.padmap_l1 10")  # exchange L1 and R1
    c("setting controls.padmap_r1 9")
    c("pad2 on")
    try:
        family = pad_family()
        capture("phone_classic", family, family, "~k~", "~j~")
        drawn = p.drawing()
        check("r1" in drawn and "l1" not in drawn, "phone prompt draws the remapped shoulder: " + str(sorted(drawn)))
        check(c("glyphs text xbox ~k~") == "ok (RB)", "word fallback agrees with the picture")
        c("pad2 hold 200")  # RB
        check(gamectl.until(lambda: (~int(c("pad").split()[2], 16) & 0x0c00) == 0x0400, 2), "RB presses PS2 L1")
        c("pad2 hold 0")
        c("setting controls.prompts 1")
        capture("phone_original_pad", "playstation", "disc", "~k~", "~j~")
        c("setting controls.prompts 4")
        capture("phone_forced_keys", "keyboard", "disc", "~k~")
        c("setting controls.prompts 5")
        capture("phone_forced_touch", "touch", "disc", "~k~", "~k~")
    finally:
        c("pad2 off")
        c("setting controls.padmap_l1 0")
        c("setting controls.padmap_r1 0")
    c("native 03E6")
    c("setting controls.pad_layout 1")
    c("setting controls.prompts 0")
    check(gamectl.until(lambda: p.field("last") == "touch", 3), "unplug restores the phone controls")
    c("native 0512 'HELP53'")  # L2 and R2 on the original pad
    cycle = "~m~ ~v~"
    capture("cycle_auto_touch", "touch", "disc", cycle, cycle)
    c("setting controls.prompts 1")
    capture("cycle_original_touch", "playstation", "disc", cycle, cycle)
    c("glyphs sim pad")
    family = pad_family()
    check(gamectl.until(lambda: p.field("last") == family, 3), family + " pad active with disc art")
    capture("cycle_original_pad", "playstation", "disc", cycle, "~k~ ~j~")
    c("glyphs sim mouse")
    check(gamectl.until(lambda: p.field("last") == "keyboard", 3), "mouse use noticed")
    for setting, family in ((2, "xbox"), (3, "nintendo")):
        c("setting controls.prompts %d" % setting)
        capture("cycle_forced_" + family, family, family, cycle, "~k~ ~j~")
    c("setting controls.prompts 0")
    capture("cycle_auto_mouse", "keyboard", "disc", cycle)
    c("native 03E6")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47964, keep=False)
    ap.add_argument("--shots", default="")
    ap.add_argument("--size")
    ap.add_argument("--only", choices=("device", "icons", "rhythm", "mod", "tutorial"), default="")
    a = ap.parse_args()
    a.size = a.size or ("2400x1080" if a.only == "tutorial" else "1280x960")
    shots = os.path.abspath(a.shots) if a.shots else ""
    if shots:
        os.makedirs(shots, exist_ok=True)
    check = gamectl.Checks("  ")
    env = {"PS2X_HIDDEN_WINDOW": a.size, "PS2X_CAPTURE_SIZE": a.size}
    how = {"prefix": "glyphs_check_", "unset": UNSET, "stop": "kill", "grace": 1.0, "quit_timeout": 30.0}
    with tempfile.TemporaryDirectory() as tmp:
        if a.only != "mod":
            if a.only == "tutorial":
                env.update(SA_UI_TOUCH="1", SA_UI_DPI="400")
                first = dict(how, unset=UNSET + ("SA_PADMAP", "SA_PAD_LAYOUT", "SA_KEYMAP"), ini_lines=[], ini_env=True)
            else:
                first = dict(how, mods=[text_mod(os.path.join(tmp, "Test text"))])
            with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, save="outside", **first) as g:
                g.boot()
                for line in ("menu close", "trainer time 12 0 freeze", "trainer weather 1", "trainer tp 2495 -1668 14"):
                    g.send(line)
                time.sleep(8)
                if a.only == "tutorial":
                    tutorial(Prompts(g, check, shots))
                if a.only in ("", "device"):
                    device_changes(g, check)
                if a.only in ("", "icons"):
                    pad_icons(Prompts(g, check, shots))
                if a.only in ("", "rhythm"):
                    rhythm(g, Prompts(g, check, shots))
        if a.only in ("", "mod"):
            mod = text_mod(os.path.join(tmp, "Test buttons"))
            os.makedirs(os.path.join(mod, "ps2btns.txd"))
            with open(os.path.join(mod, "ps2btns.txd", "l2.png"), "wb") as f:
                f.write(encode(64, 32, b"".join(b"\0" + b"".join(b"\xff\x00\xff" + (b"\xff" if inside(x, y, 64, 32) else b"\0") for x in range(64)) for y in range(32))))
            with open(os.path.join(mod, "pcbtns.txd"), "wb") as f:
                f.write(pc_txd("up", (0, 255, 255)))
            with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=[mod], env=env, save="school-driving", **how) as g:
                modded(g, Prompts(g, check, shots))
    print("FAIL: %d" % len(check.fails) if check.fails else "all ok")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
