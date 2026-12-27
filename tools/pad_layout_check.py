#!/usr/bin/env python3
"""Hidden check of the Modern gamepad layout (controls.pad_layout, docs/CONTROLS.md "Gamepad layout: Modern"): a stand-in pad on foot (aim, fire,
fists, weapons, LB's two jobs), getting into a car, in a car, on a motorbike and a bicycle, in a boat, a plane, a helicopter, with the jetpack,
in the pause menu, while a script holds the controls and at a barber's; what the game does, the PS2 buttons it gets and the prompts it shows. Classic first and last.

    python3 tools/pad_layout_check.py --exe build/sa --iso ISO --data DATA
"""
import math
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

L2, R2, L1, R1, CIRCLE, CROSS, SQUARE = 0x0100, 0x0200, 0x0400, 0x0800, 0x2000, 0x4000, 0x8000
ALL = L2 | R2 | L1 | R1 | CIRCLE | CROSS | SQUARE
A, B, X, Y, START, LB, RB, LT, RT = 1, 2, 4, 8, 0x20, 0x100, 0x200, 1 << 20, 1 << 21  # platform::GamepadButton bits; the triggers are axes
SAME = {A: CROSS, B: CIRCLE, X: SQUARE, LB: L1, RB: R1, LT: L2, RT: R2}
DRIVE = {A: R2, B: CIRCLE, X: L2, LB: L1, RB: R1, LT: SQUARE, RT: CROSS}
FLY = {A: R1, B: CIRCLE, X: L1, LB: L2, RB: R2, LT: SQUARE, RT: CROSS}
FOOT = {A: CROSS, B: CIRCLE, X: SQUARE, RB: R2, LT: R1, RT: CIRCLE}  # LB: tap or hold
TEXT = "~x~ ~o~ ~q~ ~k~ ~m~ ~j~ ~v~"  # Cross Circle Square L1 L2 R1 R2
PLAYER, CAMERA = 0x007095D0, 0x006FE530


class Pad:
    def __init__(self, send, check):
        self.c, self.check = send, check

    def hold(self, buttons=0, seconds=0.3):
        self.c("pad2 hold %x" % (buttons & 0xFFFF))
        self.c("pad2 trigger %d %d" % (bool(buttons & LT), bool(buttons & RT)))
        time.sleep(seconds)

    def got(self):
        """where the player is, and which of the seven PS2 buttons the game gets"""
        r = self.c("pad").split()
        return r[1], ~int(r[2], 16) & ALL

    def fresh(self, buttons, seconds=0.3):
        self.hold()
        self.hold(buttons, seconds)
        return self.got()

    def table(self, what, context, jobs):
        got, slow = {}, 0.0
        for b in jobs:
            got[b], start = self.fresh(b, 0.2), time.time()
            while got[b] != (context, jobs[b]) and time.time() - start < 2:  # a busy computer: the game has not read the pad yet
                time.sleep(0.05)
                got[b] = self.got()
            slow = max(slow, time.time() - start)
        if slow > 0.1:
            print("        (%s: up to %.1f s until the game had read a button)" % (what, slow + 0.2))
        bad = ["%x: %s %x" % (b, where, bits) for b, (where, bits) in got.items() if (where, bits) != (context, jobs[b])]
        self.hold()
        return self.check(not bad, "%s: every button does its job%s" % (what, " (" + ", ".join(bad) + ")" if bad else ""))

    def prompts(self, what, xbox, playstation):
        x, p = self.c("glyphs text xbox " + TEXT)[3:], self.c("glyphs text playstation " + TEXT)[3:]
        self.check((x, p) == (xbox, playstation), "%s: prompts %s | %s" % (what, x, p))

    def peek(self, at, kind="I"):
        return struct.unpack("<" + kind, bytes.fromhex(self.c("peek 0x%x %d" % (at, struct.calcsize(kind))).split()[1]))[0]

    def weapon(self):
        """slot, type, bullets of the weapon in hand"""
        ped = self.peek(PLAYER)
        slot = self.peek(ped + 0x758, "B")
        return slot, self.peek(ped + 0x5E0 + 0x1C * slot), self.peek(ped + 0x5E0 + 0x1C * slot + 0xC)

    def take(self, slot):
        for _ in range(12):
            if self.weapon()[0] == slot:
                return
            self.hold(RB, 0.1)
            self.hold(0, 0.6)

    def task(self, i):
        return self.peek(self.peek(self.peek(PLAYER) + 0x4B4) + 4 + 4 * i)

    def camera(self):
        return self.peek(CAMERA + 0x174 + 0x238 * self.peek(CAMERA + 0x59, "B") + 0xC, "h")

    def spot(self):
        return [float(v) for v in gamectl.reply_fields(self.c("trainer status"))["pos"].split(",")]

    def moves(self, what, buttons, seconds, metres, up=False):
        self.hold()
        a = self.spot()
        self.hold(buttons, seconds)
        b = self.spot()
        d = b[2] - a[2] if up else math.dist(a[:2], b[:2])
        self.check(d > metres, "%s (%.1f m in %.1f s)" % (what, d, seconds))

    def vehicle(self, model, context, at):
        self.hold()
        self.c("trainer tp %s" % at)
        time.sleep(4)
        self.c("trainer veh %d drive" % model)
        self.check(gamectl.until(lambda: self.c("ctx").split()[1] == context, 20), "in a %s (%d)" % (context, model))
        time.sleep(1)

    def on_foot(self, at="2495 -1668 14"):
        self.hold()
        ped = self.c("native 01F5 0").split()[1].split("(")[0]
        x, y, z = at.split()
        self.c("native 0362 %s %sf %sf %sf" % (ped, x, y, z))
        self.c("trainer tp " + at)
        time.sleep(3)
        return self.check(self.c("ctx").split()[1] == "foot", "on foot")


def classic(p, what):
    p.c("setting controls.pad_layout 0")
    p.table("%s, Classic on foot" % what, "foot", SAME)
    p.prompts("%s, Classic on foot" % what, "(A) (B) (X) (LB) (LT) (RB) (RT)", TEXT)


def foot(p):
    c, check = p.c, p.check
    c("setting controls.pad_layout 1")
    p.table("on foot", "foot", FOOT)
    p.prompts("on foot", "(A) (RT) (X) (LB) (LB) (LT) (RB)", "~x~ ~v~ ~q~ ~k~ ~k~ ~m~ ~j~")
    c("trainer weapon 22 200")
    c("trainer weapon 29 300")
    time.sleep(2)
    p.hold(LB, 0.1)
    p.hold(0, 0.6)
    a = p.weapon()
    p.hold(RB, 0.1)
    p.hold(0, 0.6)
    b = p.weapon()
    p.hold(LB, 0.1)
    p.hold(0, 0.6)
    check(p.weapon()[0] == a[0] and b[0] != a[0], "LB and RB change the weapon (slots %d, %d, %d)" % (a[0], b[0], p.weapon()[0]))
    p.take(2)
    p.hold(LT, 1.0)
    check(p.camera() == 53 and p.got()[1] == R1, "a pistol: LT aims (camera %d)" % p.camera())
    shots = p.weapon()[2]
    p.hold(LT | RT, 1.0)
    check(p.weapon()[2] < shots, "RT fires while LT aims (%d of %d bullets left)" % (p.weapon()[2], shots))
    p.hold(LT)
    slot = p.weapon()[0]
    p.hold(LT | LB, 0.2)
    check(p.got()[1] == R1 | L2, "aiming: LB is the target or weapon before, at once")
    p.hold(0, 1.0)
    check(p.camera() != 53, "LT let go: no aim (camera %d, slot %d to %d)" % (p.camera(), slot, p.weapon()[0]))
    p.take(0)
    calm = p.task(5), p.task(6)
    p.hold(RT, 0.25)
    fight = p.task(5), p.task(6)
    check(fight != calm and any(fight), "fists: RT hits (task %x, %x to %x, %x)" % (calm + fight))
    p.hold(0, 1.5)
    check(p.fresh(LB, 0.6)[1] == L1, "LB held: L1")
    p.hold(0, 1.0)
    c("native 03E5 'ANSWER'")  # "Press L1 to answer your cell phone"
    time.sleep(1.0)
    check(p.fresh(LB, 0.12)[1] == L1, "a text names L1: LB is it at once")
    p.hold()
    time.sleep(9)
    c("native 03E5 'HELP53'")  # "Press L2 or R2 to cycle"
    time.sleep(1.0)
    check(p.fresh(LB, 0.12)[1] == L2, "a text names L2: LB is it at once")
    p.hold()


def entering(p):
    c, check = p.c, p.check
    p.on_foot()
    p.take(4)
    c("trainer drivein 0")
    c("trainer veh 411")
    time.sleep(3)
    p.hold(Y, 0.15)
    p.hold(RT, 0.2)
    bits, start = p.got(), p.spot()
    check(bits == ("foot", CROSS), "getting in: RT is the gas already (%s %x)" % bits)
    check(gamectl.until(lambda: p.got() == ("car", CROSS), 12), "RT held: he gets in all the same")
    time.sleep(2.5)
    check(math.dist(start[:2], p.spot()[:2]) > 6, "and drives off")
    p.hold()


def vehicles(p):
    c, check = p.c, p.check
    names = "(RT) (B) (LT) (LB) (X) (RB) (A)", "~v~ ~o~ ~m~ ~k~ ~q~ ~j~ ~x~"
    p.vehicle(411, "car", "2495 -1668 14")
    p.table("car", "car", {**DRIVE, LB: 0})  # the aim out of the window is the host's: the game sees no L1
    p.prompts("car", *names)
    c("setting controls.pad_layout 0")
    p.table("car, Classic", "car", {**SAME, LB: 0})
    p.prompts("car, Classic", "(A) (B) (X) (LB) (LT) (RB) (RT)", TEXT)
    c("setting controls.pad_layout 1")
    bullets = p.weapon()
    p.hold(LB, 1.0)
    check(" state=1" in c("driveby") or p.camera() == 55, "drive-by: LB aims (camera %d, %s)" % (p.camera(), c("driveby")[:60]))
    p.hold(LB | B, 1.2)
    check(p.weapon()[2] < bullets[2], "drive-by: B fires (%s to %s)" % (bullets, p.weapon()))
    p.hold()
    p.vehicle(411, "car", "2495 -1668 14")
    p.moves("car: RT drives", RT, 1.5, 5)
    p.vehicle(522, "bike", "2495 -1668 14")
    p.table("motorbike", "bike", {**DRIVE, LB: 0})
    p.moves("motorbike: RT drives", RT, 1.5, 5)
    p.vehicle(510, "bike", "2495 -1668 14")
    p.table("bicycle", "bike", {**SAME, LB: 0})
    p.prompts("bicycle", "(A) (B) (X) (LB) (LT) (RB) (RT)", TEXT)
    p.on_foot()  # the trainer puts a bicycle on the nearest road, not on the sea, and the boat with it
    p.vehicle(493, "boat", "900 -2300 1")
    check(p.spot()[2] < 5, "the boat is on the water (%.1f m up)" % p.spot()[2])
    p.table("boat", "boat", DRIVE)
    p.prompts("boat", *names)
    p.moves("boat: RT drives", RT, 3, 8)
    names = "(RT) (B) (LT) (X) (LB) (A) (RB)", "~v~ ~o~ ~m~ ~q~ ~k~ ~x~ ~j~"
    p.vehicle(476, "aircraft", "1960 -2494 14")  # a Rustler on Los Santos' runway: guns
    p.table("plane", "aircraft", FLY)
    p.prompts("plane", *names)
    p.moves("plane: RT is the thrust", RT, 4, 15)
    p.vehicle(487, "aircraft", "1960 -2494 14")
    p.table("helicopter", "aircraft", FLY)
    p.moves("helicopter: RT climbs", RT, 9, 3, up=True)
    p.hold(0, 0.1)
    high = p.spot()[2]
    p.hold(LT, 5)
    check(p.spot()[2] < high - 3, "helicopter: LT comes down (%.1f m in 5 s)" % (high - p.spot()[2]))
    p.on_foot("1960 -2494 14")
    ped = c("native 01F5 0").split()[1].split("(")[0]
    c("native 07A7 " + ped)  # TASK_JETPACK
    time.sleep(2)
    p.table("jetpack", "foot", FLY)
    p.prompts("jetpack", *names)
    p.moves("jetpack: RT climbs", RT, 3, 3, up=True)
    c("native 0792 " + ped)  # CLEAR_CHAR_TASKS_IMMEDIATELY
    p.on_foot()


def scripted(p):
    c, check = p.c, p.check
    c("native 01B4 0 0")
    time.sleep(0.5)
    p.table("a script holds the controls", "foot", SAME)
    p.prompts("a script holds the controls", "(A) (B) (X) (LB) (LT) (RB) (RT)", TEXT)
    c("native 01B4 0 1")
    time.sleep(0.5)
    p.hold(START, 0.2)
    p.hold()
    check(gamectl.until(lambda: c("ctx").split()[1] == "menu", 10), "the pause menu")
    p.table("pause menu", "menu", {RT: R2, LB: L1, RB: R1, LT: L2})
    p.hold(START, 0.2)
    p.hold()
    check(gamectl.until(lambda: c("ctx").split()[1] == "foot", 10), "out of the pause menu")


def barber(p, shot):
    c, check = p.c, p.check
    for name in ("BARBERS", "BARBER2", "BARBER3"):
        c("native 07FB %s 1" % name)
    c("trainer money set 1000000")
    p.on_foot("2074.5 -1793.8 13.55")
    time.sleep(6)
    c("trainer tp 2072.0 -1793.8 13.55")
    time.sleep(3)
    c("native 0173 %s 0.0f" % c("native 01F5 0").split()[1].split("(")[0])  # the A key walks left as the camera sees it: both face north
    c("native 0373")
    time.sleep(1)
    c("press A 400")
    check(gamectl.until(lambda: "currArea 0 " not in c("trainer area") + " ", 20), "in the barber's")
    time.sleep(5)
    c("trainer tp 413.7 -19.9 1001.8 2")
    time.sleep(6)
    barber_menu(p, shot)


def barber_menu(p, shot):
    c, check, state = p.c, p.check, 0x006B1FF0
    c("glyphs last xbox")
    shot("barber_menu")
    before = p.peek(state + 38940, "i"), p.peek(state + 39152, "i"), p.peek(state + 38896, "i")
    p.table("barber's menu", "foot", {RT: R2, LB: L1, RB: R1, LT: L2})
    p.prompts("barber's menu", "(A) (B) (X) (LB) (LT) (RB) (RT)", TEXT)
    p.hold(A, 0.2)
    p.hold(0, 4)
    shot("barber_chosen")
    after = p.peek(state + 38940, "i"), p.peek(state + 39152, "i"), p.peek(state + 38896, "i")
    check(after != before, "A chooses (%s to %s)" % (before, after))


def checks(send, check, shot=lambda name: None):
    p = Pad(send, check)
    for cmd in ("menu close", "trainer close", "pad2 on", "setting controls.pad_roles 0", "trainer god 1", "trainer neverwanted 1", "trainer time 12 0 freeze"):
        send(cmd)
    check(send("setting controls.pad_layout") == "ok 0", "Classic is the default")
    classic(p, "at the start")
    foot(p)
    entering(p)
    vehicles(p)
    scripted(p)
    classic(p, "at the end")
    send("setting controls.pad_layout 1")
    barber(p, shot)


def main():
    ap = gamectl.hidden_parser(__doc__, 47993, save="outside")
    ap.add_argument("--shots", help="a folder for pictures of the shop")
    a = ap.parse_args()
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="pad_layout_", save=a.save, unset=("SA_PAD_LAYOUT", "SA_PROMPTS")) as g:
        g.boot(600.0)
        checks(g.send, check, gamectl.Shots(g.send, a.shots))
    sys.exit(1 if check.fails else 0)


if __name__ == "__main__":
    main()
