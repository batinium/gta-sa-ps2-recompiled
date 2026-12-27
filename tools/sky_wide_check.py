#!/usr/bin/env python3
"""Hidden check that the sky's own colour reaches both sides of a wide picture (src/game/sa_skysprites.cpp `skyPoly`).

    python3 tools/sky_wide_check.py --exe build/sa --iso ISO --data DIR [--shots DIR]

The colour buffer is never cleared: where the sky's quads end, the last frame stays and the colour grade brightens it to a flat bright
patch. At 01:09, on a police bike above the bridge west of Palomino Creek:
  32:9, standing still, and 16:9 at 216 km/h: with `skysprites wide 0` the patch is there (the check can see it), with 1 it is not
  4:3 at 216 km/h: no patch either way (no quad is changed there)
Pictures are only kept with --shots; never put them in git.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402
import gamectl  # noqa: E402

STILL, FAST = (15, 110), (130, 205)  # rows with sky at both sides: on the ground, in the air
START = (2000.0, 322.0)
SPEED = 60.0  # units a second


def patch(path, aspect, rows):
    """share of flat bright blue-green pixels at the picture's left and right side (the outer 2 %; `rows`: of 500, where
    only sky stands there)"""
    from PIL import Image
    img = Image.open(path).convert("RGB")
    w, h = img.size
    ph, pw = min(h, round(w / aspect)), min(w, round(h * aspect))
    img = img.crop(((w - pw) // 2, (h - ph) // 2, (w + pw) // 2, (h + ph) // 2)).resize((1000, 500))
    out = []
    for x in (0, 980):
        data = img.crop((x, rows[0], x + 20, rows[1])).tobytes()
        out.append(sum(data[i + 1] > 190 and data[i + 2] > 190 for i in range(0, len(data), 3)) / (len(data) // 3))
    return out


def main():
    ap = cliargs.parser(__doc__)
    gamectl.add_hidden_args(ap, 47990, save="outside")
    cliargs.add(ap, ("--shots", "keep the pictures here"))
    a = ap.parse_args()
    env = {"PS2X_GS": "hw", "PS2X_HIDDEN_WINDOW": "1920x1080", "SA_UPSCALE": "0"}
    check = gamectl.Checks("  ")
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env=env, unset=("SA_SKY_WIDE",), keep=a.keep, prefix="sky_wide_", save=a.save) as g:
        work = os.path.abspath(a.shots) if a.shots else g.work
        os.makedirs(work, exist_ok=True)

        def look(name, aspect, wide):
            g.send("skysprites wide %d" % wide)
            time.sleep(1.0)
            path = os.path.join(work, "%s_%s.png" % (name, "on" if wide else "off"))
            g.send("screenshot " + path, 120)
            return patch(path, aspect, STILL)

        def on_the_bridge():
            g.send("trainer tp %f %f 45" % START)
            time.sleep(4)
            g.send("trainer veh 523")
            time.sleep(1.5)
            car = re.match(r"ok (-?\d+)", g.send("native 03C0 1")).group(1)
            g.send("native 0175 %s 270.0f" % car)
            g.send("native 0373")
            time.sleep(2)
            return car

        def ride(name, code, aspect):
            """both answers of one ride through the air, above the traffic: the speed is given again and again"""
            g.send("setting display.aspect %d" % code)
            out = []
            for wide in (0, 1):
                g.send("skysprites wide %d" % wide)
                car = on_the_bridge()
                g.send("native 00AB %s %.1ff %.1ff 70.0f" % (car, *START))
                g.send("native 0175 %s 270.0f" % car)
                end = time.time() + 2.5
                while time.time() < end:
                    g.send("native 04BA %s %.1ff" % (car, SPEED))
                    time.sleep(0.05)
                path = os.path.join(work, "%s_%s.png" % (name, "on" if wide else "off"))
                g.send("screenshot " + path, 120)
                out.append(patch(path, aspect, FAST))
            return out

        g.boot()
        if not g.wait_player(420) or not g.skip_cutscenes(200):
            print("FAIL no player")
            return 1
        for c in ("trainer god 1", "trainer weather 1", "trainer time 1 9 freeze", "setting display.aspect 329"):
            g.send(c)
        on_the_bridge()
        off, on = look("still_32x9", 32 / 9, 0), look("still_32x9", 32 / 9, 1)
        check(max(off) > 0.5, "32:9 still, as before: the patch is seen (left %.2f, right %.2f)" % tuple(off))
        check(max(on) < 0.02, "32:9 still, wide sky: no patch (left %.2f, right %.2f)" % tuple(on))
        off, on = ride("fast_16x9", 169, 16 / 9)
        check(max(off) > 0.2, "16:9 fast, as before: the patch is seen (left %.2f, right %.2f)" % tuple(off))
        check(max(on) < 0.02, "16:9 fast, wide sky: no patch (left %.2f, right %.2f)" % tuple(on))
        off, on = ride("fast_4x3", 43, 4 / 3)
        check(max(off + on) < 0.02, "4:3 fast: no patch (as before %.2f %.2f, wide sky %.2f %.2f)" % (*off, *on))
        print("  " + g.send("skysprites"))
        g.stop()
    print("sky_wide_check: %s" % ("ok" if not check.fails else "%d FAILED" % len(check.fails)))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
