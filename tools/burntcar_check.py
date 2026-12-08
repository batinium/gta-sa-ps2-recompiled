#!/usr/bin/env python3
"""Hidden-run check of a damaged / burning / wrecked PC-format car (BURNTCAR, src/game/sa_moddraw.cpp): the host drawer
must draw the PC car's damaged parts (`door_*_dam`, `bonnet_dam`, `boot_dam`) where the game draws the console ones, on a
car that is damaged, then burning, then wrecked. Starts the game hidden on its own control port with a scratch copy of the
data and of the car mod folder(s) (never your running game, no window):

  1 spawn the car (CREATE_CAR): drawn as the PC model
  2 every door, bonnet and boot damaged (DAMAGE_CAR_DOOR 073C) and the doors opened (OPEN_CAR_DOOR 0657): each damaged
    part the game draws is drawn as its PC `_dam` part, placed (not UNPLACED), no console mesh hidden by the car identity
  3 burning (health 200), 4 wrecked (health 0, the game blows it up): the damaged doors the game still draws are drawn as
    the PC parts; parts the game itself no longer draws (the blown-off bonnet, a wheel: vanilla) are listed, not failed
  5 the parts blown off, from 10 m above: a loose bonnet / boot / door (drawn UNPLACED, no chassis with it) is drawn with
    the car's primary and secondary body colours; none in view is listed, not failed

    python3 tools/burntcar_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \\
        --mods "<mods dir>/HD Universe GTA Vehicles - HD GTA Vehicles" "<mods dir>/HD Universe GTA Vehicles - HD vehiclestxd" \\
        [--car copcarla --id 596] [--port 48960] [--shots DIR]

--shots saves, per step, the car from both sides with the PC model and with `moddraw off` (the console car) to compare.
Exits non-zero on a failure. A mod folder with only the car's .dff / .txd (and a PC vehicle.txd) is enough.
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

DAMAGED = ["door_lf_dam", "door_rf_dam", "door_lr_dam", "door_rr_dam", "bonnet_dam", "boot_dam"]


def loose_parts(reply, car):
    """{console part: set of body colour tags} of the car's parts drawn UNPLACED in a `moddraw trace` reply: parts knocked
    off the car (the flying / lying bonnet, boot, a wheel), no chassis drawn with them"""
    out = {}
    for line in reply.split(";;"):
        m = re.search(r"%s geom \d+ \((\w+)\) ->[^,]*, path UNPLACED.*colours:([^|]*)" % re.escape(car), line)
        if m:
            out.setdefault(m.group(1), set()).update(t for t in ("00ff3c", "af00ff") if t + "=" in m.group(2))
    return out


def drawn_parts(g, car, raw=None):
    """{console part: set of paths} of the car's atomics drawn in the next frames (`moddraw trace`)."""
    g.send("moddraw trace 300")
    time.sleep(1.5)
    r = g.send("moddraw trace")
    if raw is not None:
        raw.append(r)
    out = {}
    for name, pcs, path in re.findall(r"%s geom \d+ \((\w+)\) -> ([^,]*), path ([\w-]+)" % re.escape(car), r):
        out.setdefault(name, set()).add(path)
    return out


OPTIONS = (("--car", "copcarla", "model name the mod replaces"), ("--id", "596", "its vehicle model id"),
           ("--shots", None, "save screenshots per step here (PC model and `moddraw off`)"))


def options():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 48960, mods=True)
    for flag, default, text in OPTIONS:
        ap.add_argument(flag, default=default, help=text)
    ap.add_argument("--env", nargs="*", default=[], help="K=V for the game")
    a = ap.parse_args()
    if not a.mods:
        sys.exit("give the car mod folder(s) with --mods")
    return a


def main():
    a = options()
    env = dict(gamectl.PERF_ENV, **dict(kv.split("=", 1) for kv in a.env))
    check = gamectl.Checks()

    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=a.mods, env=env, keep=a.keep, timeout=120) as g:
        def s(command, settle=0.0):
            r = g.send(command)
            time.sleep(settle)
            return r

        def car_pos(h):
            r = s("native 00AA %s $ $ $" % h)
            v = [float(x) for x in re.findall(r"-?\d+(?:\.\d+)?(?:e-?\d+)?", r.split("ok", 1)[-1])[:3]]
            return v if len(v) == 3 else None

        def look(h, dx=4.5, dy=-1.5):
            """a fixed camera 4.7 m beside the car, pointed at it (the car must be in view to be drawn and traced)"""
            p = car_pos(h)
            if p:
                x, y, z = p
                s("native 015F %.2ff %.2ff %.2ff 0.0f 0.0f 0.0f" % (x + dx, y + dy, z + 1.3))  # SET_FIXED_CAMERA_POSITION
                s("native 0160 %.2ff %.2ff %.2ff 2" % (x, y, z), 1.0)  # POINT_CAMERA_AT_POINT
            return p is not None

        def shots(h, step):
            if a.shots:
                os.makedirs(a.shots, exist_ok=True)
                for side, (dx, dy) in (("left", (-4.5, 1.5)), ("right", (4.5, -1.5))):
                    look(h, dx, dy)
                    base = os.path.join(os.path.abspath(a.shots), "%s_%s" % (step, side))
                    s("screenshot %s.png" % base, 0.3)
                    s("moddraw off", 0.6)
                    s("screenshot %s_console.png" % base, 0.3)
                    s("moddraw on", 0.6)
            look(h)

        def counters():
            return gamectl.numbers(s("moddraw"))

        if not g.wait(900):
            sys.exit("game did not answer")
        if not g.wait_player(500):
            sys.exit("no player")
        s("trainer god 1")
        s("trainer neverwanted 1")
        s("trainer tp 2480 -1665 13.4", 8)  # Grove Street, outdoors
        s("native 0247 %s" % a.id)
        s("native 038B", 2)
        r = s("native 00A5 %s 2500.0f -1658.0f 13.4f $" % a.id, 4)
        m = re.match(r"ok (-?\d+)", r)
        if not check(m is not None, "1 spawn %s (CREATE_CAR): %s" % (a.car, r[:80])):
            sys.exit("FAILED: no car")
        h = m.group(1)
        look(h)
        parts = drawn_parts(g, a.car)
        check("chassis" in parts, "1 %s drawn as the PC model (console parts drawn: %s)" % (a.car, " ".join(sorted(parts)) or "none"))
        shots(h, "1_intact")
        before = counters()

        for d in range(6):  # bonnet, boot, lf, rf, lr, rr
            s("native 073C %s %d" % (h, d))
        for d in range(2, 6):
            s("native 0657 %s %d" % (h, d))
        time.sleep(2)
        look(h)
        parts = drawn_parts(g, a.car)
        for p in DAMAGED:
            paths = parts.get(p)
            check(bool(paths) and "UNPLACED" not in paths, "2 damaged: %s drawn as the PC part (%s)" % (p, ",".join(sorted(paths)) if paths else "not drawn"))
        for p in DAMAGED:
            check(p.replace("_dam", "_ok") not in parts, "2 damaged: %s no longer drawn" % p.replace("_dam", "_ok"))
        shots(h, "2_damaged")

        s("native 0224 %s 200" % h, 3)
        look(h)
        parts = drawn_parts(g, a.car)
        for p in DAMAGED:
            paths = parts.get(p)
            check(bool(paths) and "UNPLACED" not in paths, "3 burning: %s drawn as the PC part (%s)" % (p, ",".join(sorted(paths)) if paths else "not drawn"))
        shots(h, "3_burning")

        s("native 0224 %s 0" % h, 12)  # the game blows it up
        look(h)
        parts = drawn_parts(g, a.car)
        doors = [p for p in DAMAGED if p.startswith("door")]
        for p in doors:
            paths = parts.get(p)
            check(bool(paths) and "UNPLACED" not in paths, "4 wrecked: %s drawn as the PC part (%s)" % (p, ",".join(sorted(paths)) if paths else "not drawn"))
        gone = [p for p in DAMAGED if p not in parts]
        print("     4 wrecked: damaged parts the game no longer draws (blown off, as on the disc): %s" % (" ".join(gone) or "none"))
        shots(h, "4_wrecked")
        # 5 the parts blown off: seen from 10 m above the wreck; a loose bonnet / boot drawn UNPLACED must have the car's
        # body colours (primary and secondary tags), as the console's flying part does (BURNTCAR: not yet seen without)
        p = car_pos(h)
        if p:
            s("native 015F %.2ff %.2ff %.2ff 0.0f 0.0f 0.0f" % (p[0] + 0.5, p[1] - 0.5, p[2] + 10.0), 0.2)
            s("native 0160 %.2ff %.2ff %.2ff 2" % tuple(p), 1.0)
        raw = []
        drawn_parts(g, a.car, raw)
        loose = loose_parts(raw[0], a.car)
        print("     5 loose parts drawn: %s" % (" ".join("%s(%s)" % (k, ",".join(sorted(v)) or "no body colour") for k, v in sorted(loose.items())) or "none in view"))
        for part, tags in sorted(loose.items()):
            if part.startswith(("bonnet", "boot", "door")):
                check(len(tags) == 2, "5 loose %s drawn with the car's body colours (%s)" % (part, ",".join(sorted(tags)) or "none"))
        if a.shots:
            s("screenshot %s.png" % os.path.join(os.path.abspath(a.shots), "5_loose_top"), 0.3)
        after = counters()
        s("native 02EB")  # RESTORE_CAMERA_JUMPCUT
        for k in ("id_hidden", "missing"):
            check(int(after.get(k, "0")) == int(before.get(k, "0")), "no console mesh of the car lost: %s %s -> %s" % (k, before.get(k), after.get(k)))
    if check.fails:
        sys.exit("FAILED: %d" % len(check.fails))
    print("all ok")


if __name__ == "__main__":
    main()
