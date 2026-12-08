#!/usr/bin/env python3
"""Hidden check of the free drive-by (src/game/sa_controls.cpp, setting controls.mouse_driveby, `driveby` command).

    python3 tools/driveby_check.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/ mc1/> \
        [--weapons 22,23,24,28,29,32,30,25] [--car 411] [--shots DIR] [--out result.json]

Starts the game hidden (PS2X_HIDDEN, own control port, a copy of the data directory), skips the intro, puts CJ in a car and,
for every weapon and for both modes of the setting ("Free drive-by aiming": on / off), injects the controls and reads
what the game did:

  on : aim button (right mouse) held, the mouse turned 90 degrees, fire button (left mouse) held
  off: the original PS2 way: L2 held (look left) with Circle, then R2 with Circle; and the aim button alone (= L1)

Per run: the weapon in hand, the camera mode, whether the drive-by task runs, the ammo spent while the fire button was
down. The numbers are read from the game's memory, never from the picture.

    --orbit 90,180 [--orbit-tol 0.25]: the CARAIM check instead (SA_CARAIM_CARRY, `caraim`): with a Micro SMG, for each
    angle the mouse orbits the vehicle camera that far (`carcam 0` holds it), then the aim button is pressed; the drive-by
    aim camera (mode 55) must start within the tolerance (radians) of the orbit heading (`caraim` now=, the camera's Front).
    The last angle is run again with `caraim 0` (the old behaviour: the aim starts at the vehicle's front), reported only.

    --ret [--ret-modes 1,0]: the CARAIM2 check (SA_CARAIM_RETURN, `caraim ret`): with a Micro SMG the mouse orbits the vehicle
    camera 60 degrees, aims, turns the aim 60 degrees more and lets go of the aim; the camera heading is read before the aim,
    during it, the rendered view (TheCamera's matrix) as fast as possible for 1.2 s after the release (the drive-by ends
    ~0.45 s after it), then 1.5 / 3.5 s after it (parked) and 7 s (after 3 s of driving: SA_CAR_RECENTER_MS 2000, the mouse
    holds the view 2 s, then the game's own re-centring, which needs a moving vehicle). With `caraim ret 1` the rendered view
    must stay within --orbit-tol of the aim heading and the vehicle camera 1.5 s after the release too; `caraim ret 0` (the old
    behaviour: back behind the car) is reported only. --shots: a screenshot at each sample. --tp: use open ground.
"""
import argparse
import json
from math import atan2, pi, radians
import os
import shutil
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

PLAYERS_PED = 0x007095D0
CAM_MATRIX = 0x006FEEB0  # TheCamera's matrix (src/game/sa_addr.h kCameraMatrix): right, forward, up, position
WEAPONS = 0x5E0
WSIZE = 0x1C
ACTIVE_SLOT = 0x758
NAMES = {22: "9mm", 23: "silenced", 24: "deagle", 25: "shotgun", 28: "micro smg", 29: "mp5", 30: "ak47", 31: "m4", 32: "tec9", 33: "rifle"}
SLOT_OF = {22: 2, 23: 2, 24: 2, 25: 3, 26: 3, 27: 3, 28: 4, 29: 4, 32: 4, 30: 5, 31: 5, 33: 6, 34: 6}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, 47951, keep=False)
    ap.add_argument("--weapons", default="22,24,28,29,32,30,25")
    ap.add_argument("--modes", default="on,off")
    ap.add_argument("--car", type=int, default=411)
    ap.add_argument("--shots", help="folder for screenshots (outside git)")
    ap.add_argument("--out")
    ap.add_argument("--orbit", help="CARAIM check: orbit angles in degrees, e.g. 90,180")
    ap.add_argument("--orbit-tol", type=float, default=0.25)
    ap.add_argument("--ret", action="store_true", help="CARAIM2 check: the view stays where the aim looked after the release")
    ap.add_argument("--ret-modes", default="1,0")
    ap.add_argument("--tp", default="2495 -1688 14.5", help="where CJ gets the car: x y z (the --ret check drives: use open ground)")
    a = ap.parse_args()

    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"PS2X_CAPTURE_SIZE": "960x672"}, prefix="driveby_",
                           unset=("SA_MOUSE_DRIVEBY", "SA_CARAIM_CARRY", "SA_CARAIM_RETURN", "SA_CAR_RECENTER_MS"), skip=("mods*", "recordings"))

    def cmd(c, timeout=40.0):
        if os.environ.get("DRIVEBY_TRACE"):
            print("  >", c, flush=True)
        return g.send(c, timeout)

    def u32(addr):
        r = cmd("peek 0x%x 4" % addr)
        return struct.unpack("<I", bytes.fromhex(r.split()[1]))[0]

    def u8(addr):
        return bytes.fromhex(cmd("peek 0x%x 1" % addr).split()[1])[0]

    def ped():
        return u32(PLAYERS_PED)

    def ammo(p, slot):  # clip + total: either moves while the weapon fires
        return u32(p + WEAPONS + WSIZE * slot + 0x8) + u32(p + WEAPONS + WSIZE * slot + 0xC)

    def kv(line):
        return gamectl.reply_fields(line, 1)

    results = []
    try:
        g.boot(150.0)
        cmd("trainer god 1")
        cmd("trainer time 12 0 freeze")
        cmd("trainer weather 1")
        cmd("trainer tp " + a.tp)
        time.sleep(8)
        for _ in range(4):
            try:
                cmd("trainer veh %d drive" % a.car, 60.0)
                break
            except OSError:
                time.sleep(5)
        time.sleep(5)
        print("perf:", cmd("perf")[:150], "| ctx:", cmd("ctx"), flush=True)
        if a.orbit or a.ret:
            fails = caraim_ret(cmd, kv, a) if a.ret else caraim(cmd, kv, a)
            if a.out:
                with open(a.out, "w") as f:
                    json.dump({"caraim_fails": fails}, f, indent=1)
            print("caraim: %s" % ("PASS" if not fails else "FAIL (%d)" % len(fails)), flush=True)
            if fails:
                raise SystemExit(1)
            return
        for mode in a.modes.split(","):
            cmd("driveby " + mode)
            for w in [int(x) for x in a.weapons.split(",")]:
                p = ped()
                time.sleep(0.5)
                cmd("trainer weapon %d 300" % w, 60.0)
                time.sleep(2.5)
                p = ped()
                slot = u8(p + ACTIVE_SLOT)
                row = {"mode": mode, "weapon": w, "name": NAMES.get(w, str(w)), "slot_expected": SLOT_OF.get(w), "slot_active": slot}
                a0 = ammo(p, slot)
                row["ammo_before"] = a0
                row["pre"] = kv(cmd("driveby"))
                steps = []
                if mode == "on":
                    cmd("key MouseRight down")
                    time.sleep(2.0)
                    steps.append(("aim", kv(cmd("driveby"))))
                    cmd("mouse 600 0 4")
                    time.sleep(1.0)
                    cmd("key MouseLeft down")
                    time.sleep(1.5)
                    steps.append(("fire", kv(cmd("driveby"))))
                    if a.shots and w in (22, 28):
                        os.makedirs(a.shots, exist_ok=True)
                        cmd("screenshot " + os.path.join(a.shots, "on_%d.png" % w))
                    cmd("key MouseLeft up")
                    cmd("key MouseRight up")
                    time.sleep(1.5)
                    steps.append(("release", kv(cmd("driveby"))))
                else:
                    for name, mask in (("L2+fire", "2100"), ("R2+fire", "2200")):
                        cmd("padhold " + mask)
                        time.sleep(1.8)
                        steps.append((name, kv(cmd("driveby"))))
                        if a.shots and w in (22, 28) and name == "L2+fire":
                            os.makedirs(a.shots, exist_ok=True)
                            cmd("screenshot " + os.path.join(a.shots, "off_%d.png" % w))
                        cmd("padhold 0")
                        time.sleep(1.2)
                    cmd("key Q down")  # the same with the keyboard: Q = L2 (look left), Ctrl = Circle
                    time.sleep(1.0)
                    cmd("key Ctrl down")
                    time.sleep(2.5)
                    steps.append(("Q+Ctrl", kv(cmd("driveby"))))
                    cmd("key Ctrl up")
                    cmd("key Q up")
                    time.sleep(1.0)
                    cmd("key MouseRight down")  # the aim button is L1 in a vehicle
                    time.sleep(1.5)
                    steps.append(("aim(L1)", kv(cmd("driveby"))))
                    cmd("key MouseRight up")
                    time.sleep(1.0)
                row["steps"] = steps
                row["ammo_after"] = ammo(ped(), slot)
                row["ammo_spent"] = a0 - row["ammo_after"]
                results.append(row)
                print("%-3s %-10s slot=%s ammo %d->%d spent=%d  %s" % (
                    mode, row["name"], slot, a0, row["ammo_after"], row["ammo_spent"],
                    " | ".join("%s: task=%s cam=%s" % (n, d.get("task"), d.get("cam")) for n, d in steps)), flush=True)
        if a.out:
            with open(a.out, "w") as f:
                json.dump(results, f, indent=1)
    except BaseException:
        shutil.copy(g.log_path, os.environ.get("DRIVEBY_LOG", "driveby_game.log"))
        raise
    finally:
        try:
            cmd("padhold 0", 5.0)
        except OSError:
            pass
        g.close()


def caraim(cmd, kv, a):
    """CARAIM: the drive-by aim camera starts at the heading the mouse orbited the vehicle camera to."""
    check = gamectl.Checks("  ")

    def heading():
        v = kv(cmd("caraim")).get("now", "none")
        return None if v == "none" else int(v) / 1000.0

    def diff(x, y):
        return abs((x - y + pi) % (2 * pi) - pi)

    cmd("driveby on")
    cmd("trainer weapon 28 300", 60.0)
    time.sleep(2.5)
    runs = [(int(d), 1) for d in a.orbit.split(",")]
    runs.append((runs[-1][0], 0))
    for deg, carry in runs:
        cmd("caraim %d" % carry)
        cmd("carcam 200")  # the game re-centres the camera behind the vehicle: h0 = the vehicle's front
        time.sleep(4.0)
        h0 = heading()
        cmd("carcam 0")  # the mouse holds the vehicle camera until it is interrupted (no re-centring during the run)
        counts = radians(deg) / 0.0025  # radians per count at the default sensitivity; the orbit is measured anyway
        cmd("mouse %.2f 0 30" % (counts / 30.0))
        time.sleep(1.0)
        cmd("mouse 0 0 600")  # the mouse stays "in use" (a captured mouse always is)
        time.sleep(0.3)
        h1 = heading()
        cmd("key MouseRight down")
        time.sleep(1.2)
        db = kv(cmd("driveby"))
        h2 = heading()
        ca = kv(cmd("caraim"))
        cmd("key MouseRight up")
        time.sleep(1.5)
        line = "orbit %d carry=%d: car cam %s -> %s, aim cam=%s %s (carried=%s)" % (
            deg, carry, h0, h1, db.get("cam"), h2, ca.get("carried"))
        if None in (h0, h1, h2) or db.get("cam") != "55":
            check(False, line + " (no heading / no mode 55)")
            continue
        if carry:
            check(diff(h1, h0) > radians(deg) * 0.5, line + ": the orbit moved the camera")
            check(diff(h2, h1) < a.orbit_tol, line + ": aim heading %.3f within %.2f of the orbit" % (diff(h2, h1), a.orbit_tol))
        else:
            print("  info " + line + ": old behaviour, aim %.3f from the orbit, %.3f from the vehicle's front" % (
                diff(h2, h1), diff(h2, h0)), flush=True)
    cmd("caraim 1")
    cmd("carcam 2000")
    return check.fails


def caraim_ret(cmd, kv, a):
    """CARAIM2: after the drive-by aim is let go the vehicle camera stays at the aim's heading (then re-centres as usual)."""
    check = gamectl.Checks("  ")

    def look():
        d = kv(cmd("caraim"))
        v = d.get("now", "none")
        return (None if v == "none" else int(v) / 1000.0), d.get("mode"), d.get("returned")

    def peek32(addr):
        return bytes.fromhex(cmd("peek 0x%x 4" % addr).split()[1])

    def front():  # the vehicle's forward heading: atan2 of its matrix's forward row (CMatrix +0x10)
        veh = struct.unpack("<I", peek32(struct.unpack("<I", peek32(PLAYERS_PED))[0] + 0x5CC))[0]
        mat = struct.unpack("<I", peek32(veh + 0x14))[0]
        fx, fy = struct.unpack("<f", peek32(mat + 0x10))[0], struct.unpack("<f", peek32(mat + 0x14))[0]
        pos.append((struct.unpack("<f", peek32(mat + 0x30))[0], struct.unpack("<f", peek32(mat + 0x34))[0]))
        return atan2(fy, fx)

    pos = []  # the vehicle's x, y at every front() read

    def rel(x, ref):  # signed heading difference x - ref, radians
        return None if x is None or ref is None else (x - ref + pi) % (2 * pi) - pi

    def fmt(x):
        return "none" if x is None else "%+.3f" % x

    def shot(name):
        if a.shots:
            os.makedirs(a.shots, exist_ok=True)
            cmd("screenshot " + os.path.join(a.shots, name + ".png"))

    cmd("driveby on")
    cmd("caraim 1")
    cmd("trainer weapon 28 300", 60.0)
    time.sleep(2.5)
    turn = radians(60) / 0.0025 / 30.0  # counts per frame for 60 degrees over 30 frames at the default sensitivity
    for ret in [int(x) for x in a.ret_modes.split(",")]:
        cmd("caraim ret %d" % ret)
        cmd("carcam 2000")  # the default: the mouse holds the view 2 s after its last move
        time.sleep(1.0)
        f0 = front()
        h0, _, _ = look()
        cmd("mouse %.2f 0 30" % turn)
        time.sleep(1.0)
        cmd("mouse 0 0 6000")  # the mouse stays "in use" across aim and release (a captured mouse always is)
        time.sleep(0.2)
        h1, m1, _ = look()
        cmd("key MouseRight down")
        time.sleep(1.2)
        cmd("mouse %.2f 0 30" % turn)
        time.sleep(1.0)
        cmd("mouse 0 0 6000")
        time.sleep(0.3)
        h2, m2, _ = look()
        shot("ret%d_a_aim" % ret)
        cmd("key MouseRight up")
        t0 = time.time()
        fast = []  # the rendered view (TheCamera's matrix, forward row) as fast as the control channel answers, 1.2 s
        while time.time() - t0 < 1.2:
            raw = bytes.fromhex(cmd("peek 0x%x 8" % (CAM_MATRIX + 0x10)).split()[1])
            fx, fy = struct.unpack("<ff", raw)
            fast.append((time.time() - t0, atan2(fy, fx)))
        samples = []
        for at, tag in ((1.5, ""), (3.5, " (parked)"), (7.0, " (after 3 s driving)")):
            if at == 7.0:
                time.sleep(max(0.0, t0 + 4.0 - time.time()))
                cmd("key W down")
                time.sleep(3.0)
                cmd("key W up")
            time.sleep(max(0.0, t0 + at - time.time()))
            h, m, n = look()
            f = front()
            samples.append((at, h, m, n, f, tag, pos[-1]))
            shot("ret%d_b_after_%.1fs" % (ret, at))
        print("  ret=%d (headings rel. to the vehicle's front, rad): cam before %s | orbit %s (mode %s) | aim %s (mode %s)" % (
            ret, fmt(rel(h0, f0)), fmt(rel(h1, f0)), m1, fmt(rel(h2, f0)), m2), flush=True)
        devs = [abs(rel(h, h2)) for _, h in fast]
        print("    rendered view, first 1.2 s after release (%d reads): %s from the aim at most, %s at the end" % (
            len(fast), fmt(max(devs)) if devs else "none", fmt(rel(fast[-1][1], h2)) if fast else "none"), flush=True)
        print("      trace (s: from the aim): " + " ".join("%.2f:%+.2f" % (t, rel(h, h2)) for t, h in fast[::max(1, len(fast) // 16)]), flush=True)
        for at, h, m, n, f, tag, (x, y) in samples:
            print("    %.1fs after release%s: cam %s from the front, %s from the aim (mode %s, returned=%s) car at %.1f,%.1f" % (
                at, tag, fmt(rel(h, f)), fmt(rel(h, h2)), m, n, x, y), flush=True)
        cmd("key S down")  # brake / back up to stand still for the next run
        time.sleep(2.0)
        cmd("key S up")
        if None in (h0, h1, h2) or m2 != "55":
            check(False, "ret=%d: no heading / no mode 55" % ret)
            continue
        d15 = rel(samples[0][1], h2)
        if ret:
            check(bool(devs) and max(devs) < a.orbit_tol, "ret=1: the rendered view stayed within %.2f of the aim (%d reads)" % (
                a.orbit_tol, len(devs)))
            check(d15 is not None and abs(d15) < a.orbit_tol, "ret=1: 1.5 s after the release %s from the aim heading (tol %.2f)" % (fmt(d15), a.orbit_tol))
        else:
            print("  info ret=0 (old): 1.5 s after the release %s from the aim, %s from the front" % (
                fmt(d15), fmt(rel(samples[0][1], samples[0][4]))), flush=True)
    cmd("caraim ret 1")
    cmd("carcam 2000")
    return check.fails


if __name__ == "__main__":
    main()
