#!/usr/bin/env python3
"""Hidden check of the gang commands and of dancing with the keyboard (public issue 74; src/game/sa_gang.cpp, sa_controls.cpp danceArrows, sa_yesno.cpp).
Gang: with free aim a member under the crosshair joins on G and on Arrow up, at a high frame rate too, where a tap was counted as a hold; H makes them wait,
holding G sends them away; the keys are shown and used as the player bound them. Dance: the arrow keys and W A S D press the four buttons only
while a dance reads its beats, in both key layouts. Talk: Y and N are the D-pad's right and left.

    python3 tools/gang_keys_check.py --exe build/sa --iso SA.iso --data DIR [--shots FOLDER] [--dance] [--gang] [--recruit]
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import rhythm_check  # noqa: E402
from aimbar_check import acquire, parse  # noqa: E402

GAME_PAD = 0x700B40  # sa_addr.h kPad0
PAD = {"up": 0x0010, "down": 0x0040, "left": 0x0080, "right": 0x0020, "triangle": 0x1000, "cross": 0x4000, "square": 0x8000, "circle": 0x2000}


def seen_buttons(g, key):
    """the names of the pad's buttons the game sees while the key is down"""
    g.send("key %s down" % key)
    time.sleep(0.25)
    word = int(g.send("pad").split()[2], 16)
    g.send("key %s up" % key)
    time.sleep(0.15)
    return " ".join(n for n, bit in PAD.items() if not word & bit)


def game_buttons(g, key):
    """the face buttons in the game's own pad (CPad::Pads[0]) while the key is down: the PS2 layout is read behind the mapper"""
    g.send("key %s down" % key)
    time.sleep(0.4)
    words = bytes.fromhex(g.send("peek 0x%X 8" % (GAME_PAD + 0x1C)).split()[1])
    g.send("key %s up" % key)
    time.sleep(0.3)
    return " ".join(n for i, n in enumerate(("square", "triangle", "cross", "circle")) if words[2 * i])


def numbers(g, command):
    """the whole numbers a script command gives back"""
    return [int(n) for n in re.findall(r"(-?\d+)\(", g.send(command))]


def members(g, group):
    return numbers(g, "native 07F6 %d $ $" % group)[1]  # GET_GROUP_SIZE: leaders, members


def tap(g, key, seconds=0.2):
    g.send("key %s down" % key)
    time.sleep(seconds)
    g.send("key %s up" % key)
    time.sleep(1.2)


def gang(g, check, shot):
    state = lambda: parse(g.send("aimbar"))  # noqa: E731
    g.send("trainer tp 2510 -1672 13.5")
    time.sleep(8)
    g.send("native 03DE 0.0f")  # no other people
    g.send("trainer weapon 22 500")
    g.send("native 062A 64 1000.0f")  # CHANGE_FLOAT_STAT: respect, or CJ may lead nobody
    g.send("setting controls.auto_lock 0")
    group = numbers(g, "native 07AF 0 $")[0]  # GET_PLAYER_GROUP
    check(seen_buttons(g, "g") == "up" and seen_buttons(g, "h") == "down", "G and H are the D-pad's up and down on foot")
    for key, cap in (("g", 0), ("Up", 30)):
        g.send("timing cap %d" % cap)
        for _ in range(3):  # he walks about, and the member from before can stand in the way: another one then
            g.send("aimbar only 0")
            g.send("aimbar only " + g.send("trainer ped 105").split()[-1])
            time.sleep(3)
            g.send("key MouseRight down")
            time.sleep(1.5)
            seen = acquire(g.send, state)
            if seen.get("seen") == "1":
                break
            g.send("key MouseRight up")
            time.sleep(1)
        before = members(g, group)
        tap(g, key)
        after = members(g, group)
        shot("gang_%s_%d" % (key, cap))
        g.send("key MouseRight up")
        time.sleep(1)
        check(seen.get("seen") == "1" and after == before + 1, "cap %d, aim and %s: he joins (%d -> %d members; %s; %s)" % (cap, key, before, after, g.send("gang"), g.send("perf")[:60]))
    g.send("timing cap 0")
    count = members(g, group)
    tap(g, "h")
    check(members(g, group) == count, "a tap on H keeps the group (%d)" % members(g, group))
    tap(g, "g")
    check(members(g, group) == count, "a tap on G without aiming keeps the group (%d)" % members(g, group))
    tap(g, "g", 1.6)
    check(count > 0 and members(g, group) == 0, "G held for 1.6 s sends them away (%d -> %d)" % (count, members(g, group)))
    check(seen_buttons(g, "y") == "right" and seen_buttons(g, "n") == "left", "Y and N are the D-pad's right and left on foot")
    g.send("setting controls.k_horn 89")
    check(seen_buttons(g, "y") == "", "Y bound to something else is no answer")
    g.send("setting controls.k_horn 72")


def recruit(g, check, shot, armed_cases=(True, False), reject_cut=False):
    """Hold aim through the command: native group membership, not a target indicator, proves a join."""
    import math

    c = g.send
    peek = lambda at, n: int.from_bytes(bytes.fromhex(c("peek 0x%x %d" % (at, n)).split()[1]), "little")  # noqa: E731
    state = lambda: parse(c("aimbar"))  # noqa: E731

    def handle(ped):
        pool = peek(0x66b918, 4)  # sa_trainer_player.inc: pool handle
        objects, flags = peek(pool, 4), peek(pool + 4, 4)
        slot = (int(ped, 16) - objects) // 0x810
        flag = peek(flags + slot, 1)
        return 0 if slot < 0 or flag & 0x80 else (slot << 8) | flag

    def steer():
        # Empty hands use the follow camera, not mode 53. Aim in both axes
        # through the host mouse; the target's relative position is in camera space.
        s = state()
        for _ in range(16):
            if s.get("seen") == "1":
                break
            try:
                x, y, z = map(float, s["rel"].rstrip("]").split(";"))
            except (KeyError, ValueError):
                break
            yaw = math.atan2(x, y)
            pitch = math.atan2(z, math.hypot(x, y))
            dx = round(max(-150, min(150, 0.8 * yaw / 0.0025)) / 10)
            dy = round(max(-150, min(150, -0.8 * pitch / 0.0025)) / 10)
            if not dx and not dy:
                break
            c("mouse %d %d 10" % (dx, dy))
            time.sleep(0.6)
            s = state()
        print("  aim diagnostic", c("aimbar"), flush=True)
        return s
    g.send("trainer tp 2510 -1672 13.5")
    time.sleep(8)
    c("native 03DE 0.0f")
    c("native 062A 64 %s" % ("0.0f" if reject_cut else "1000.0f"))  # respect; native limits still apply
    c("setting controls.auto_lock 0")
    c("setting controls.aim_health_bar 1")
    c("setting controls.aim_bar_style 2")
    group = numbers(g, "native 07AF 0 $")[0]
    player = peek(0x7095d0, 4)  # sa_addr.h kPlayersPed
    for armed in armed_cases:
        c("key MouseRight up")
        c("trainer weapon %d 500" % (22 if armed else 0))
        time.sleep(1)
        slot = peek(player + 0x758, 1)
        weapon = peek(player + 0x5e0 + 0x1c * slot, 4)
        check(weapon == (22 if armed else 0), "actual weapon type %d" % weapon)
        c("key MouseRight down")
        time.sleep(1)
        ped = c("trainer ped 105").split()[-1]
        h = handle(ped)
        if not h:
            raise RuntimeError("spawned ped has no live handle: " + ped)
        c("native 04D7 %d 1" % h)  # keep the fixture still while aiming
        c("aimbar only " + ped)
        time.sleep(2)
        seen = steer()
        time.sleep(0.3)
        check(seen.get("seen") == "1" and state().get("visible") == "1", "free aim sees Grove member %s" % ped)
        check(peek(player + 0x75c, 4) == 0, "free aim has no native lock")
        check("freeaim=1" in c("aimbar"), "host free aim is held")
        if reject_cut:
            import struct
            respect = struct.unpack("<f", bytes.fromhex(c("peek 0x802260 4").split()[1]))[0]
            check(respect < 10, "native respect %.1f permits no recruits" % respect)
            before = members(g, group)
            tap(g, "g")
            after = members(g, group)
            status = parse(c("gang"))
            check(after == before, "native rejection keeps membership %d -> %d" % (before, after))
            transfers = int(status.get("cut", 0)) + int(status.get("thrown", 0))
            check(int(status.get("reject_cuts", 0)) > 0 and int(status.get("resumed", 0)) > 0 and transfers > 0,
                  "rejection speech cut resumed the group hook: %s" % status)
            check(peek(player + 0x75c, 4) == 0, "borrowed target cleared after native return")
            c("key MouseRight up")
            c("aimbar only 0")
            if h == handle(ped):
                c("native 009B %d" % h)
            return
        shot("recruit_%s_arrows" % ("armed" if armed else "empty"))
        c("native 04D7 %d 0" % h)
        before = members(g, group)
        cam0 = [int(v) for v in c("mlook").split()[2:4]]
        c("key g down")
        time.sleep(0.18)
        c("key g up")
        time.sleep(1.2)
        cam1 = [int(v) for v in c("mlook").split()[2:4]]
        after = members(g, group)
        delta = max(abs(math.remainder((b-a) / 1000.0, 2 * math.pi)) for a, b in zip(cam0, cam1))
        trace = c("gang trace")
        check(after == before + 1 and "free_now=1" in trace and "type=8" in trace and peek(player + 0x75c, 4) == 0,
              "G joins: %d -> %d; %s" % (before, after, trace))
        check(delta < 0.25, "free aim camera change %.3f radians" % delta)
        c("key MouseRight up")
        tap(g, "g", 1.6)
        check(members(g, group) == 0, "holding G dismisses the group")
        if h == handle(ped):
            c("native 009B %d" % h)
        time.sleep(1)
    # A non-Grove target is visible but must not join.
    c("key MouseRight down")
    ped = c("trainer ped 102").split()[-1]
    h = handle(ped)
    if not h:
        raise RuntimeError("spawned ped has no live handle: " + ped)
    c("native 04D7 %d 1" % h)
    c("aimbar only " + ped)
    time.sleep(2)
    seen = steer()
    check(seen.get("seen") == "1", "free aim sees non-Grove member %s" % ped)
    before = members(g, group)
    tap(g, "g")
    check(members(g, group) == before, "non-Grove target does not join")
    # Native lock-on owns the marker. Switching back to free aim must not draw a second marker during its expiry.
    c("key MouseRight up")
    c("trainer weapon 22 500")
    time.sleep(1)
    c("key MouseRight down")
    time.sleep(1)
    steer()  # face the same stationary actor before trying native acquisition
    c("key MouseRight up")
    c("setting controls.auto_lock 1")
    time.sleep(0.8)
    c("key MouseRight down")
    time.sleep(1.5)
    native = peek(player + 0x75c, 4)
    if native:
        check(state().get("visible") == "0", "native lock %08x suppresses host indicator" % native)
        shot("recruit_native_lock")
    else:
        print("  NOTRUN native transition: no native lock acquired", flush=True)
    c("setting controls.auto_lock 0")
    time.sleep(0.15)
    mark_active = peek(0x688250, 1)
    mark_until = peek(0x688254, 4)
    clock = peek(0x66ba14, 4)
    if native:
        check(mark_active and mark_until > clock and state().get("visible") == "0",
              "native marker expiry suppresses the free aim indicator")
    c("key MouseRight up")
    if h == handle(ped):
        c("native 009B %d" % h)
    c("aimbar only 0")


def dance(g, check, shot):
    g.send("timing cap 0")
    g.send("setting controls.prompts 4")  # Keyboard & mouse
    check(seen_buttons(g, "Up") == "up", "no dance: Arrow up is the D-pad")
    rhythm_check.start_script(g, rhythm_check.DANCE % {"song": 2}, rhythm_check.PLACE)
    check(gamectl.until(lambda: "rows=" in g.send("timing rhythm") and seen_buttons(g, "Up") == "triangle", 60), "a dance runs and Arrow up is Triangle")
    want = {"Up": "triangle", "Down": "cross", "Left": "square", "Right": "circle", "w": "triangle", "s": "cross", "a": "square", "d": "circle", "f": "triangle"}
    got = {k: seen_buttons(g, k) for k in want}
    check(got == want, "the steps on the keys: %s" % got)
    for i in range(3):
        shot("dance_keys_%d" % i)
        time.sleep(0.6)
    g.send("setting controls.keymap 1")
    legacy = {k: game_buttons(g, k) for k in ("Up", "Down", "Left", "Right")}
    check(legacy == {k: want[k] for k in legacy}, "PS2 layout: %s" % legacy)
    g.send("setting controls.keymap 0")
    for value, name in ((1, "playstation"), (2, "xbox"), (5, "touch")):
        g.send("setting controls.prompts %d" % value)
        time.sleep(1.0)
        shot("dance_%s" % name)
    g.send("setting controls.prompts 0")


def main():
    p = gamectl.hidden_parser(__doc__.split("\n")[0], 47982, save="outside")
    p.add_argument("--shots")
    p.add_argument("--dance", action="store_true")
    p.add_argument("--gang", action="store_true")
    p.add_argument("--recruit", action="store_true")
    p.add_argument("--reject-cut", action="store_true", help="check native rejection across a scheduler checkpoint")
    a = p.parse_args()
    check = gamectl.Checks("  ")
    # Let the setting control native lock-on during the transition check, even on a keyboard host.
    env = {"SA_KBM_AIM": "0"} if a.recruit or a.reject_cut else None
    if a.reject_cut:
        env["SA_GANG_CUT_TEST"] = "1"
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="gang_", save=a.save, env=env) as g:
        shot = gamectl.Shots(g.send, os.path.abspath(a.shots) if a.shots else None)
        if a.shots:
            os.makedirs(a.shots, exist_ok=True)
        g.boot()
        for line in ("trainer god 1", "trainer weather 1", "trainer time 12 0 freeze"):
            g.send(line)
        if a.reject_cut:
            recruit(g, check, shot, armed_cases=(False,), reject_cut=True)
        elif a.recruit:
            recruit(g, check, shot)
        if a.gang or not (a.dance or a.recruit or a.reject_cut):
            gang(g, check, shot)
        if a.dance or not (a.gang or a.recruit or a.reject_cut):
            dance(g, check, shot)
    print("FAILED %d" % len(check.fails) if check.fails else "all ok")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
