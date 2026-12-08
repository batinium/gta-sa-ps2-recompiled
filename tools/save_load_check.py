#!/usr/bin/env python3
"""Hidden check: a real PS2 memory-card save loads and then runs at the frame cap (LOADFLIP2, src/game/sa_savecompat.cpp).

    python3 tools/save_load_check.py --exe build/sa --save "<mc0>/BASLUS-20946GTA50000/1  Into the Country.b" \
        [--iso ISO] [--data DIR] [--ini sa.ini] [--port 48390] [--cap 30] [--out result.json] [--expect-fail]

Copies the game (ad-hoc signed) and the data directory (default: the user's data folder, without mods / recordings /
backups) into a scratch folder, puts the save's folder (the .b with its icon files, nothing else) into the copy's empty mc0,
starts the game hidden (PS2X_HIDDEN, PS2X_AUDIO_SIM, own control port), presses Shift at the boot menu (with a save on mc0 it
opens on LOAD GAME, so 6 presses load slot 1), waits until CJ is on foot, waits for the world to settle and then measures game
frames, presented flips and VBlanks over two 5 s windows.
Pass: the game read the save's blocks (the "[savecompat] STREAMING block" line: a save the game refuses restarts into a new
game, which also puts CJ on foot at the cap), flips per game frame <= 1.3 (a save whose streaming block is read wrong re-runs LoadAllRequestedModels with the
loading box three times a frame: 3.9-4.1) and game fps >= 85 % of the cap. With --expect-fail the verdict is inverted (to
prove the check catches a known-bad build). The original save and data folder are never written.
"""
import argparse
import json
import os
import shutil
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402
import sa_paths  # noqa: E402

MAX_FLIPS_PER_FRAME = 1.3
MIN_FPS_SHARE = 0.85


def default_iso():
    ini = os.path.join(sa_paths.ROOT, "build", "sa.ini")
    if os.path.isfile(ini):
        for line in open(ini, errors="replace"):
            if line.startswith("iso="):
                return line.split("=", 1)[1].strip()
    return os.environ.get("SA_ISO", "")


def rates(port, secs=5.0):
    r1, t1 = gamectl.reply_fields(gamectl.send("timing", port, 30)), time.time()
    time.sleep(secs)
    r2, t2 = gamectl.reply_fields(gamectl.send("timing", port, 30)), time.time()

    def d(k):
        try:
            return (float(r2[k]) - float(r1[k])) / (t2 - t1)
        except (KeyError, ValueError):
            return float("nan")
    fr, fl = d("frames"), d("flips")
    return {"fps": round(fr, 2), "flips_s": round(fl, 2), "vblanks_s": round(d("vblanks"), 2),
            "flips_per_frame": round(fl / fr, 3) if fr > 0 else float("nan")}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--save", required=True, help="a PS2 save (.b) inside its memory-card folder")
    ap.add_argument("--iso", default=default_iso())
    ap.add_argument("--data", default=sa_paths.legacy_data_dir())
    ap.add_argument("--ini", help="settings to start from (window.*, audio.volume, frame_cap and iso are replaced)")
    ap.add_argument("--port", type=int, default=48390)
    ap.add_argument("--cap", type=int, default=30)
    ap.add_argument("--settle", type=float, default=8.0, help="seconds after CJ is on foot before measuring")
    ap.add_argument("--windows", type=int, default=2, help="5 s measuring windows (18 = 90 s)")
    ap.add_argument("--out")
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder (game.log)")
    ap.add_argument("--expect-fail", action="store_true")
    a = ap.parse_args()
    if not (a.port in range(48380, 48400) or os.environ.get("SA_CHECK_ANY_PORT")):
        sys.exit("use a port in 48380-48399 (never the default 47615)")
    save = os.path.abspath(a.save)
    if not os.path.isfile(save) or not a.iso or not os.path.isfile(a.iso):
        sys.exit("need --save FILE.b and --iso (or iso= in build/sa.ini)")

    work = tempfile.mkdtemp(prefix="saveload_")
    data = os.path.join(work, "data")
    skip = ("mods", "recordings", "backups", "mc0", "mc1", ".DS_Store")
    os.makedirs(data)
    for name in os.listdir(a.data):
        if name in skip or name.startswith("mods") or name.startswith("mc0_scm"):
            continue
        src = os.path.join(a.data, name)
        (shutil.copytree if os.path.isdir(src) else shutil.copy2)(src, os.path.join(data, name))
    folder = os.path.dirname(save)
    dst = os.path.join(data, "mc0", os.path.basename(folder))
    os.makedirs(dst)
    for name in os.listdir(folder):  # the save, its icons and the folder's own file; no other slot
        p = os.path.join(folder, name)
        if os.path.isfile(p) and (not name.endswith(".b") or p == save):
            shutil.copy2(p, dst)
    os.makedirs(os.path.join(data, "mc1"), exist_ok=True)
    keep = []
    if a.ini:
        for line in open(a.ini, errors="replace").read().splitlines():
            k = line.split("=", 1)[0]
            if not (k.startswith("window.") or k in ("audio.volume", "display.frame_cap", "iso")):
                keep.append(line)
    keep += ["iso=%s" % a.iso, "audio.volume=0", "display.frame_cap=%d" % a.cap]
    g = gamectl.HiddenGame(a.exe, a.iso, data, a.port, env={"PS2X_HIDDEN_WINDOW": "1280x720"}, keep=a.keep, copy_data=False,
                           work=work, ini_lines=keep, ini_env=True, stop="kill", grace=3.0, quit_timeout=10)
    res = {"exe": a.exe, "save": os.path.basename(save), "cap": a.cap, "windows": []}
    try:
        if not g.wait(900.0):
            sys.exit("game did not answer")
        # the boot menu starts a NEW game by itself after a while: the presses must come right away (as the old r6 harness:
        # 6 x Shift = LOAD GAME, slot 1, confirm), and only then wait for CJ ("foot" is also reported before a game runs)
        time.sleep(3.0)
        for _ in range(6):
            gamectl.send("press Shift 150", a.port, 30)
            time.sleep(1.2)
        time.sleep(12.0)
        end = time.time() + 240
        while time.time() < end:
            if " foot " in " %s " % gamectl.send("ctx", a.port, 30):
                break
            gamectl.send("press Shift 150", a.port, 30)
            time.sleep(2.0)
        else:
            res["error"] = "CJ never on foot"
        time.sleep(a.settle)
        res["windows"] = [rates(a.port) for _ in range(max(1, a.windows))]
    finally:
        g.stop()
    with open(g.log_path, errors="replace") as fh:
        text = fh.read()
    res["savecompat"] = [ln.strip() for ln in text.splitlines() if "[savecompat]" in ln][:4]
    # an opened file proves nothing (the version check reads it too): only a load reaches the STREAMING block
    res["loaded_save"] = any("STREAMING block" in ln for ln in res["savecompat"])
    fpf = max(w["flips_per_frame"] for w in res["windows"]) if res["windows"] else float("nan")
    fps = min(w["fps"] for w in res["windows"]) if res["windows"] else 0.0
    good = "error" not in res and res["loaded_save"] and fpf <= MAX_FLIPS_PER_FRAME and fps >= MIN_FPS_SHARE * a.cap
    res["pass"] = good != a.expect_fail
    res["verdict"] = "%s: flips/frame %.2f (<= %.1f), fps %.1f (>= %.1f)%s" % (
        "ok" if good else "SLOW" if res["loaded_save"] else "NOT LOADED", fpf, MAX_FLIPS_PER_FRAME, fps, MIN_FPS_SHARE * a.cap,
        " [expected to fail]" if a.expect_fail else "")
    print(json.dumps(res, indent=1))
    if a.out:
        with open(a.out, "w") as fh:
            json.dump(res, fh, indent=1)
    g.cleanup()
    return 0 if res["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
