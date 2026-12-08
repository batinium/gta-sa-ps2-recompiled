#!/usr/bin/env python3
"""Mod on / off picture pairs: the same scene, the same camera, with the mod and without it.

Starts the game HIDDEN on its own control port with a scratch copy of the data (never your running game, no window),
puts the player at a place, freezes the clock and weather, empties the streets, spawns the car (for a car scene),
points a fixed camera at it and takes a screenshot with the mods on and one with them off. Per scene it writes

    <out>/<scene>_off.png  <scene>_on.png       the pair, same size, same camera
    <out>/<scene>_sbs.png                       side by side, labelled OFF / ON
    <out>/<scene>_diff.png                      changed pixels highlighted over a dimmed copy
    <out>/<scene>_slider.html                   a before / after slider page (open it in a browser; needs the two PNGs)
    <out>/<scene>_crop_off.png / _crop_on.png   the changed region cut out, scaled up (for a close-up)
    <out>/report.json, report.txt               numbers per scene: changed %, mean abs diff, RMSE, PSNR, changed box

How "off" is made (--toggle):
    live      (default) one run: `moddraw off` (PC-format models and textures) and `texmod off` (loose PNG / DDS / TGA
              texture replacements, i.e. the PS2 original texture comes back) are switched while the game stands still.
    restart   two runs: the second with SA_MODS=0, so mods that replace disc files (PS2-format .dff / .txd,
              handling.cfg, vehicles.ide ...), which are read once at start-up, are compared as well.

Scenes (--scene, repeatable; default: one car scene per PC car mod found is NOT guessed, name them):
    car:MODEL@PLACE[:FWD,RIGHT,UP]    vehicle id MODEL (411 infernus) parked at PLACE (a trainer place name, "glen"), camera
                                      FWD metres ahead of the car, RIGHT metres to its right, UP above it (default 7,4.5,1.8),
                                      looking at the car; or  car:name@place  for a new vehicle (`trainer newveh NAME`)
    view:PLACE:CX,CY,CZ>LX,LY,LZ      a fixed camera at CX,CY,CZ looking at LX,LY,LZ (world coordinates)
    place:PLACE                       on foot at PLACE, the game's camera behind the player
Options per scene after a `;`: time=H:M weather=N   e.g.  car:411@glen;time=18:30;weather=1

    python3 tools/mod_compare.py --exe build/sa/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \
        --mods <mods folder> --out build/modshots --scene "car:411@glen" --scene "view:grove:2490,-1700,16>2495,-1690,14"
    python3 tools/mod_compare.py --selftest        the picture metrics and files, no game needed

Needs Pillow and numpy. Pictures go to --out (never commit them: no game screenshots in git). Exits non-zero when the
game never answers or a scene could not be set up; a pair that shows no difference is reported, not an error.
"""
import argparse
import json
import math
import os
import re
import shutil
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402

PORT = 47761
CHANGED = 24  # a pixel counts as changed above this channel delta (0..255)


def cmd(c, timeout=60.0):
    return gamectl.send(c, PORT, timeout)


def frames(n=6):
    time.sleep(0.06 * n)


# ---------------------------------------------------------------------------------------------------------- pictures
def metrics(a, b):
    """a, b: RGB uint8 arrays of one shape. Changed fraction, mean abs diff, RMSE, PSNR and the changed box."""
    import numpy as np
    A, B = a.astype(np.int16), b.astype(np.int16)
    d = np.abs(A - B)
    m = d.max(axis=2) > CHANGED
    mse = float((d.astype(np.float64) ** 2).mean())
    out = {
        "changed_pct": round(100.0 * float(m.mean()), 3),
        "mean_abs": round(float(d.mean()), 3),
        "rmse": round(math.sqrt(mse), 3),
        "psnr_db": round(99.0 if mse == 0 else 10 * math.log10(255.0 * 255.0 / mse), 2),
        "box": None,
    }
    if m.any():
        ys, xs = np.where(m)  # 1st..99th percentile: a few stray pixels (clouds, flags) do not stretch the box
        out["box"] = [int(np.percentile(xs, 1)), int(np.percentile(ys, 1)), int(np.percentile(xs, 99)) + 1, int(np.percentile(ys, 99)) + 1]
    return out


def write_pair(off_path, on_path, outdir, name):
    """sbs, diff, crops and the slider page for a pair; returns the metrics."""
    import numpy as np
    from PIL import Image, ImageDraw
    off, on = Image.open(off_path).convert("RGB"), Image.open(on_path).convert("RGB")
    if off.size != on.size:
        on = on.resize(off.size)
    a, b = np.asarray(off), np.asarray(on)
    m = metrics(a, b)
    w, h = off.size
    sbs = Image.new("RGB", (w * 2 + 8, h), (20, 20, 20))
    sbs.paste(off, (0, 0))
    sbs.paste(on, (w + 8, 0))
    dr = ImageDraw.Draw(sbs)
    for x, label in ((10, "OFF"), (w + 18, "ON")):
        dr.rectangle([x - 4, 6, x + 46, 28], fill=(0, 0, 0))
        dr.text((x, 10), label, fill=(255, 255, 255))
    sbs.save(os.path.join(outdir, name + "_sbs.png"))
    dim = (a // 3).astype(np.uint8)
    mask = np.abs(a.astype(np.int16) - b.astype(np.int16)).max(axis=2) > CHANGED
    dim[mask] = (255, 0, 255)
    Image.fromarray(dim).save(os.path.join(outdir, name + "_diff.png"))
    if m["box"]:
        x0, y0, x1, y1 = m["box"]
        pad = max(16, (x1 - x0) // 10)
        box = (max(0, x0 - pad), max(0, y0 - pad), min(w, x1 + pad), min(h, y1 + pad))
        scale = max(1, min(4, 1280 // max(1, box[2] - box[0])))
        for tag, im in (("off", off), ("on", on)):
            c = im.crop(box)
            c = c.resize((c.width * scale, c.height * scale), Image.LANCZOS)
            c.save(os.path.join(outdir, "%s_crop_%s.png" % (name, tag)))
    with open(os.path.join(outdir, name + "_slider.html"), "w", encoding="utf-8") as f:
        f.write(SLIDER.replace("@OFF@", os.path.basename(off_path)).replace("@ON@", os.path.basename(on_path)).replace("@TITLE@", name))
    return m


SLIDER = """<!doctype html><meta charset="utf-8"><title>@TITLE@</title>
<style>body{margin:0;background:#111;color:#ddd;font:14px sans-serif}#w{position:relative;max-width:100vw;margin:auto;line-height:0}
img{width:100%;display:block}#top{position:absolute;inset:0;clip-path:inset(0 50% 0 0)}input{width:100%;margin:0}
.t{position:absolute;top:8px;background:#000a;padding:2px 8px;border-radius:4px;color:#fff}</style>
<div id="w"><img src="@ON@"><div id="top"><img src="@OFF@"></div><span class="t" style="left:8px">OFF</span><span class="t" style="right:8px">ON</span></div>
<input id="r" type="range" min="0" max="100" value="50"><script>
const t=document.getElementById('top');r.oninput=()=>t.style.clipPath='inset(0 '+(100-r.value)+'% 0 0)';</script>"""


# ---------------------------------------------------------------------------------------------------------- the game
def start_game(a, work, data, mods_dir, extra_env):
    """One start of the game in `work` (each start its own game_N.log); returns its HiddenGame."""
    env = {"PS2X_CAPTURE_SIZE": a.size, "SDL_MAC_BACKGROUND_APP": "1", "SA_MODS_DIR": mods_dir}
    if not a.native:  # the native renderer paths have a spawn crash in some builds: see docs/MODS.md "Recording mod pictures"
        env.update({"SA_NATIVE_WORLD": "0", "SA_NATIVE_VEHICLES": "0", "SA_NATIVE_PEDS": "0"})
    env.update(extra_env)
    n = len(os.listdir(work)) + (0 if os.path.exists(os.path.join(work, "game")) else 1)  # counted with the game copy
    g = gamectl.HiddenGame(a.exe, a.iso, data, PORT, env=env, keep=True, copy_data=False, work=work, log="game_%d.log" % n,
                           stop="kill", grace=3.0, quit_timeout=20.0, kept_note=None)
    if not g.wait(240.0):
        g.proc.kill()
        sys.exit("the game did not answer on port %d (log: %s)" % (PORT, g.log_path))
    if not g.wait_player(480):  # boot: Shift skips the intro until the player ped exists
        g.proc.kill()
        sys.exit("the game never got a player ped")
    time.sleep(3)
    cmd("trainer god 1")
    # no ambient traffic or pedestrians before the first teleport: with them the merged build faults in the game's frame walk
    # (JALR to 0 at 0x461d10, ra 0x461d18) a few seconds after a teleport, whatever the mods
    cmd("setting game.traffic_density 0")
    cmd("setting game.ped_density 0")
    return g


def pose():
    r = cmd("trainer status")
    m = re.search(r"pos=([-\d.]+),([-\d.]+),([-\d.]+) hdg=([-\d.]+)", r)
    if not m:
        raise RuntimeError("no position in: " + r)
    return tuple(float(v) for v in m.groups())


def fixed_camera(cx, cy, cz, lx, ly, lz):
    cmd("native !02EB")  # restore the game camera first: a fixed one set while another is active is ignored
    frames(8)
    cmd("native !015F %.2ff %.2ff %.2ff 0.0f 0.0f 0.0f" % (cx, cy, cz))
    cmd("native !0160 %.2ff %.2ff %.2ff 2" % (lx, ly, lz))


def parse_scene(spec):
    head, *opts = spec.split(";")
    o = {"time": (12, 0), "weather": 1}
    for p in opts:
        k, _, v = p.partition("=")
        if k == "time":
            h, _, mi = v.partition(":")
            o["time"] = (int(h), int(mi or 0))
        elif k == "weather":
            o["weather"] = int(v)
    kind, _, rest = head.partition(":")
    o["kind"] = kind
    o["name"] = re.sub(r"[^A-Za-z0-9]+", "-", spec).strip("-").lower()
    if kind == "car":
        m = re.match(r"([^@]+)@([^:]+)(?::([-\d.]+),([-\d.]+),([-\d.]+))?$", rest)
        if not m:
            sys.exit("bad car scene: " + spec)
        o["model"], o["place"] = m.group(1), m.group(2)
        o["cam"] = tuple(float(x) for x in m.groups()[2:]) if m.group(3) else (7.0, 4.5, 1.8)
    elif kind == "view":
        m = re.match(r"([^:]+):([-\d.]+),([-\d.]+),([-\d.]+)>([-\d.]+),([-\d.]+),([-\d.]+)$", rest)
        if not m:
            sys.exit("bad view scene: " + spec)
        o["place"] = m.group(1)
        o["cam"] = tuple(float(x) for x in m.groups()[1:])
    elif kind == "place":
        o["place"] = rest
    else:
        sys.exit("unknown scene kind in " + spec)
    return o


def set_up(sc):
    """Puts the game in the scene; returns what the camera looks at (for logging)."""
    cmd("native !02EB")
    frames(6)
    r = cmd("trainer place " + sc["place"])
    if not r.startswith("ok"):
        raise RuntimeError("place %s: %s" % (sc["place"], r))
    time.sleep(8)  # the area streams in
    cmd("trainer time %d %d freeze" % sc["time"])
    cmd("trainer weather %d" % sc["weather"])
    cmd("native 01EB 0.0f")  # no traffic, no pedestrians: the pair differs only by the mod
    cmd("native 03DE 0.0f")
    if sc["kind"] == "car":
        verb = "veh %s drive" % sc["model"] if sc["model"].isdigit() else "newveh %s drive" % sc["model"]
        r = cmd("trainer " + verb)
        if not r.startswith("ok"):
            raise RuntimeError("spawn %s: %s" % (sc["model"], r))
        time.sleep(4)
        x, y, z, h = pose()
        cmd("trainer eject")
        time.sleep(3)
        fw, rt, up = sc["cam"]
        fx, fy, rx, ry = -math.sin(h), math.cos(h), math.cos(h), math.sin(h)
        fixed_camera(x + fx * fw + rx * rt, y + fy * fw + ry * rt, z + up, x, y, z + 0.6)
    elif sc["kind"] == "view":
        cx, cy, cz, lx, ly, lz = sc["cam"]
        fixed_camera(cx, cy, cz, lx, ly, lz)
    time.sleep(2.5)


def shoot(path):
    r = cmd("screenshot " + path)
    if not r.startswith("ok"):
        raise RuntimeError("screenshot: " + r)


def toggle(on):
    for c in ("moddraw", "texmod"):
        cmd("%s %s" % (c, "on" if on else "off"))
    frames(30)
    time.sleep(1.5)


# ---------------------------------------------------------------------------------------------------------- main
def selftest():
    import numpy as np
    from PIL import Image
    d = tempfile.mkdtemp(prefix="mod_compare_")
    a = np.zeros((90, 160, 3), np.uint8)
    a[:] = (40, 60, 80)
    b = a.copy()
    b[20:50, 30:90] = (255, 0, 120)
    Image.fromarray(a).save(os.path.join(d, "t_off.png"))
    Image.fromarray(b).save(os.path.join(d, "t_on.png"))
    m = write_pair(os.path.join(d, "t_off.png"), os.path.join(d, "t_on.png"), d, "t")
    ok = (m["box"] == [30, 20, 90, 50] and abs(m["changed_pct"] - 100.0 * 30 * 60 / (90 * 160)) < 0.01
          and metrics(a, a)["psnr_db"] == 99.0)
    for f in ("t_sbs.png", "t_diff.png", "t_slider.html", "t_crop_off.png", "t_crop_on.png"):
        ok = ok and os.path.exists(os.path.join(d, f))
    print("selftest %s: %s (files in %s)" % ("ok" if ok else "FAILED", m, d))
    return 0 if ok else 1


def main():
    global PORT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe")
    ap.add_argument("--iso")
    ap.add_argument("--data", help="a data folder to copy (cache/, mc0/ with a save); mods are not copied from it")
    ap.add_argument("--mods", help="the mods folder to test (copied)")
    ap.add_argument("--out", default="build/modshots")
    ap.add_argument("--scene", action="append", default=[])
    ap.add_argument("--toggle", choices=("live", "restart"), default="live")
    ap.add_argument("--size", default="1920x1080", help="screenshot size (PS2X_CAPTURE_SIZE)")
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--native", action="store_true", help="leave the native renderer switches as they are (default: off)")
    ap.add_argument("--env", action="append", default=[], help="KEY=VALUE for the game")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    for need in ("exe", "iso", "data", "mods"):
        if not getattr(a, need):
            ap.error("--%s is required" % need)
    if not a.scene:
        ap.error("name at least one --scene (see --help)")
    PORT = a.port
    if gamectl.available(PORT):
        sys.exit("port %d already answers: another game is there (never drive someone else's game); pick a free --port" % PORT)
    scenes = [parse_scene(s) for s in a.scene]
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="mod_compare_run_")
    data = os.path.join(work, "data")
    shutil.copytree(a.data, data, ignore=shutil.ignore_patterns("mods*", "recordings", "backups"))
    mods = os.path.join(work, "mods")
    shutil.copytree(a.mods, mods, ignore=shutil.ignore_patterns(".cache", ".staging"))
    empty = os.path.join(work, "nomods")
    os.makedirs(empty)
    extra = dict(e.split("=", 1) for e in a.env)
    out = os.path.abspath(a.out)
    results = {}
    fails = 0
    runs = [("on", mods, {})] + ([("off", empty, {"SA_MODS": "0"})] if a.toggle == "restart" else [])
    for tag, mdir, env in runs:
        g = start_game(a, work, data, mdir, dict(extra, **env))
        try:
            for sc in scenes:
                for attempt in (1, 2, 3):  # the game sometimes faults in a spawn / teleport (not the mods' doing): start it again
                    try:
                        set_up(sc)
                        if a.toggle == "live":
                            toggle(False)
                            shoot(os.path.join(out, sc["name"] + "_off.png"))
                            toggle(True)
                            shoot(os.path.join(out, sc["name"] + "_on.png"))
                        else:
                            shoot(os.path.join(out, "%s_%s.png" % (sc["name"], tag)))
                        print("scene %-40s done%s" % (sc["name"], "" if attempt == 1 else " (attempt %d)" % attempt), flush=True)
                        break
                    except (RuntimeError, OSError, TimeoutError) as e:
                        print("scene %s attempt %d failed: %s" % (sc["name"], attempt, e), flush=True)
                        if attempt == 3:
                            fails += 1
                            break
                        try:
                            g.proc.kill()
                        except OSError:
                            pass
                        time.sleep(3)
                        g = start_game(a, work, data, mdir, dict(extra, **env))
        finally:
            g.stop()
    lines = []
    for sc in scenes:
        off, on = (os.path.join(out, sc["name"] + "_%s.png" % t) for t in ("off", "on"))
        if not (os.path.exists(off) and os.path.exists(on)):
            continue
        m = write_pair(off, on, out, sc["name"])
        results[sc["name"]] = m
        lines.append("%-40s changed %6.2f%%  meanAbs %6.2f  RMSE %6.2f  PSNR %5.1f dB  box %s%s" % (
            sc["name"], m["changed_pct"], m["mean_abs"], m["rmse"], m["psnr_db"], m["box"],
            "   <- NO VISIBLE DIFFERENCE" if m["changed_pct"] < 0.05 else ""))
    with open(os.path.join(out, "report.json"), "w") as f:
        json.dump(results, f, indent=1)
    with open(os.path.join(out, "report.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print("pictures, sbs / diff / slider / crops and report.* are in " + out)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
