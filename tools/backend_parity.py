#!/usr/bin/env python3
"""Cross-backend picture parity: the same scenes drawn by each renderer backend (Metal, Vulkan, D3D11), compared pixel
by pixel, so the backends cannot drift apart unnoticed (docs/BACKEND_PARITY.md).

Every backend run is its own hidden, silent game (PS2X_HIDDEN, PS2X_AUDIO_SIM, its own control port, a scratch copy of
the executable and the data; a running game is never touched) started with SA_RHI=<backend>. Each scene is set up the
same way in every run: teleport, frozen clock, fixed weather, no traffic or pedestrians, then a fixed camera
(script commands 015F / 0160) or the game's own camera; then SHOTS screenshots a moment apart at --size. The first
backend is the reference; every other run is compared with it.

    python3 tools/backend_parity.py --exe build/sa --iso build/iso/sa_usa_v103.iso --data <dir with cache/ mc0/> \\
        --out build/parity --backends metal,metal,vulkan@moltenvk          (macOS: Metal twice = the noise floor)
    python3 tools/backend_parity.py ... --backends d3d11,d3d11,vulkan       (Windows)
    python3 tools/backend_parity.py --compare A_DIR B_DIR --out OUT         (two capture folders, e.g. Mac vs PC)
    python3 tools/backend_parity.py --list                                  scenes and Vulkan drivers found here
    python3 tools/backend_parity.py --selftest                              metrics and report on made-up pictures

Backends (--backends, comma separated, first = reference; a name given twice is run twice = the run-to-run noise):
    metal | d3d11 | vulkan               the system's driver (Vulkan: the system loader, libvulkan / vulkan-1.dll)
    vulkan@moltenvk[:PATH]               macOS: MoltenVK used directly (libMoltenVK.dylib; PATH or a known copy)
    vulkan@kosmickrisp | vulkan@lavapipe macOS: Mesa's Vulkan-on-Metal / CPU Vulkan through a Vulkan loader + ICD json
    vulkan@icd:JSON[:LOADER_DIR]         any ICD json through the loader in LOADER_DIR (default: the json's folder)

Per scene and compared run the report (report.md, report.json in --out) has: mean absolute error (0..255), max
error, % of pixels whose largest channel differs by more than `pixel_delta`, PSNR, SSIM (luma, 8x8 windows), the
part of that % NOT explained by motion between two shots of the reference run ("backend-only %"), and a verdict
against tools/backend_parity_thresholds.json: PASS, NOISE (over the limit but within the measured noise) or DIFF.
Pictures: <scene>/<run>_<n>.png, <scene>/<run>_diff.png (error x4, magenta = over pixel_delta and not motion),
<scene>/<run>_sbs.png. --zip writes parity-<host>-<date>.zip (report + pictures) to send. Pictures are screenshots
of the game: never commit them. Offline: needs Python 3, numpy and Pillow only.
"""
import argparse, datetime, glob, json, math, os, platform, re, shutil, socket, sys, tempfile, time, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gamectl  # noqa: E402
import mod_compare  # noqa: E402  (cmd, pose, fixed_camera: the same scene control on mod_compare.PORT)

cmd = mod_compare.cmd

PORT = 49720
THRESHOLDS = os.path.join(HERE, "backend_parity_thresholds.json")

# name: tp (x y z [interior]), time "H M", weather id, cam ((cx,cy,cz),(lx,ly,lz)) = a fixed camera, or None = the game's
# own camera behind the player; veh = a vehicle id spawned and left (the camera then orbits it: cam offsets fwd,right,up);
# keys = control keys pressed after the set-up (pause menu), cmds / undo = control commands sent after the set-up / after
# the pictures (the settings overlay: `menu <page>`, `menu close`), what = what the scene is meant to cover.
# Never the Grove Street house itself (2495,-1688): a cutscene starts there.
SCENES = {
    "day_street": dict(tp="1480.0 -1710.0 14.0", time="12 0", wx=1, cam=((1468.0, -1738.0, 22.0), (1482.0, -1700.0, 15.0)),
                       what="daylight street, City Hall: opaque world, alpha-tested trees, sky, distance fog"),
    "night_lights": dict(tp="2040.0 1280.0 11.0", time="23 0", wx=1, cam=((2028.0, 1250.0, 19.0), (2045.0, 1300.0, 14.0)),
                         what="Las Venturas strip at night: neon, coronas, additive light blending"),
    "water_sea": dict(tp="850.0 -1840.0 12.5", time="12 0", wx=1, cam=((850.0, -1960.0, 35.0), (850.0, -2200.0, 0.0)),
                      what="above Verona Beach looking out to sea: water blending, reflections, horizon fog"),
    "foliage": dict(tp="-2150.0 -2400.0 31.0", time="12 0", wx=1, cam=((-2140.0, -2412.0, 40.0), (-2170.0, -2380.0, 31.0)),
                    what="Angel Pine woods: alpha-tested foliage, grass, mip selection"),
    "vehicle_glass": dict(tp="1480.0 -1710.0 14.0", time="17 0", wx=1, veh=411, cam=(5.5, 3.5, 1.6),
                          what="an Infernus close up: car paint, reflections, transparent windows"),
    "hud_menu": dict(tp="1480.0 -1710.0 14.0", time="12 0", wx=1, cam=None, keys=["Escape"],
                     what="the game's pause menu over the world: 2D sprites, text, frontend blending"),
    "hud_street": dict(tp="1480.0 -1710.0 14.0", time="12 0", wx=1, cam=None,
                       what="on foot with the game camera: HUD (radar, money, weapon icon) over the world"),
    "imgui_menu": dict(tp="1480.0 -1710.0 14.0", time="12 0", wx=1, cam=None, cmds=["menu Pages"], undo=["menu close"],
                       what="the settings overlay (Dear ImGui through the renderer backend)"),
}
DEFAULT_SCENES = ["day_street", "night_lights", "water_sea", "foliage", "vehicle_glass", "hud_menu"]

# Vulkan drivers this Mac may already have (read only: nothing is installed or downloaded)
_SDK = os.path.expanduser("~/Library/Android/sdk/emulator/lib64/vulkan")
MAC_VULKAN = {
    "moltenvk": [os.path.join(_SDK, "libMoltenVK.dylib"), "/opt/homebrew/lib/libMoltenVK.dylib", "/usr/local/lib/libMoltenVK.dylib",
                 os.path.join(os.environ.get("VULKAN_SDK", "/nonexistent"), "lib/libMoltenVK.dylib")],
    "kosmickrisp": [os.path.join(_SDK, "libkosmickrisp_icd.json")],
    "lavapipe": [os.path.join(_SDK, "lvp_icd.json"), "/opt/homebrew/share/vulkan/icd.d/lvp_icd.aarch64.json"],
}


# ---------------------------------------------------------------------------------------------------------- metrics
def load_rgb(path):
    import numpy as np
    from PIL import Image
    return np.asarray(Image.open(path).convert("RGB"))


def ssim_luma(a, b, win=8):
    """Mean SSIM of the luma of two RGB uint8 arrays over non-overlapping win x win windows (cheap, no SciPy)."""
    import numpy as np
    w = np.array([0.299, 0.587, 0.114])
    ya, yb = (x.astype(np.float64) @ w for x in (a, b))
    h, wd = (ya.shape[0] // win) * win, (ya.shape[1] // win) * win
    if h == 0 or wd == 0:
        return 1.0
    blk = lambda y: y[:h, :wd].reshape(h // win, win, wd // win, win).transpose(0, 2, 1, 3).reshape(-1, win * win)
    A, B = blk(ya), blk(yb)
    ma, mb = A.mean(1), B.mean(1)
    va, vb = A.var(1), B.var(1)
    cov = ((A - ma[:, None]) * (B - mb[:, None])).mean(1)
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    s = ((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2))
    return float(s.mean())


def pair_metrics(a, b, pixel_delta, motion=None):
    """Numbers for RGB arrays a (reference) and b. motion: a boolean mask of pixels that move between two shots of the
    reference run (left out of `backend_only_pct`). Returns (dict, over-mask, delta array)."""
    import numpy as np
    if a.shape != b.shape:
        raise ValueError("picture sizes differ: %s vs %s" % (a.shape, b.shape))
    d = np.abs(a.astype(np.int16) - b.astype(np.int16))
    dmax = d.max(axis=2)
    over = dmax > pixel_delta
    mse = float((d.astype(np.float64) ** 2).mean())
    out = {
        "mean_abs": round(float(d.mean()), 3),
        "max_abs": int(d.max()),
        "over_pct": round(100.0 * float(over.mean()), 3),
        "psnr_db": round(99.0 if mse == 0 else 10 * math.log10(255.0 * 255.0 / mse), 2),
        "ssim": round(ssim_luma(a, b), 5),
        "mean_rgb": [round(float(a[..., c].mean()) - float(b[..., c].mean()), 3) for c in range(3)],  # ref - run
    }
    only = over & ~motion if motion is not None else over
    out["backend_only_pct"] = round(100.0 * float(only.mean()), 3)
    if only.any():
        ys, xs = np.where(only)
        out["box"] = [int(np.percentile(xs, 1)), int(np.percentile(ys, 1)), int(np.percentile(xs, 99)) + 1, int(np.percentile(ys, 99)) + 1]
    return out, only, dmax


def motion_mask(shots, pixel_delta):
    """Pixels that change by more than pixel_delta between any two shots of one run (clouds, water, flags), grown by 2
    pixels; None with fewer than two shots."""
    import numpy as np
    if len(shots) < 2:
        return None
    m = np.zeros(shots[0].shape[:2], bool)
    for s in shots[1:]:
        m |= np.abs(shots[0].astype(np.int16) - s.astype(np.int16)).max(axis=2) > pixel_delta
    g = m.copy()  # grow: edges that shimmer by a pixel
    for dy in (-2, -1, 1, 2):
        g |= np.roll(m, dy, axis=0)
    for dx in (-2, -1, 1, 2):
        g |= np.roll(m, dx, axis=1)
    return g


def write_pictures(ref, run, only, dmax, folder, tag, labels):
    import numpy as np
    from PIL import Image, ImageDraw
    heat = np.clip(dmax.astype(np.int32) * 4, 0, 255).astype(np.uint8)
    diff = np.stack([heat, heat, heat], axis=2)
    diff[only] = (255, 0, 255)
    Image.fromarray(diff).save(os.path.join(folder, tag + "_diff.png"))
    h, w = ref.shape[:2]
    sbs = Image.new("RGB", (w * 3 + 16, h), (20, 20, 20))
    for i, (im, label) in enumerate(((ref, labels[0]), (run, labels[1]), (diff, "diff x4"))):
        sbs.paste(Image.fromarray(im), (i * (w + 8), 0))
        dr = ImageDraw.Draw(sbs)
        dr.rectangle([i * (w + 8) + 4, 4, i * (w + 8) + 8 + 7 * len(label), 22], fill=(0, 0, 0))
        dr.text((i * (w + 8) + 8, 8), label, fill=(255, 255, 255))
    sbs.save(os.path.join(folder, tag + "_sbs.png"))


def load_thresholds(path):
    with open(path, encoding="utf-8") as f:
        t = json.load(f)
    return t


def limits_for(th, scene):
    lim = dict(th["default"])
    lim.update(th.get("scenes", {}).get(scene, {}))
    return lim


def judge(m, lim, noise):
    """PASS: within the scene's limits. NOISE: over a limit, but no more than `noise_margin` x the run-to-run / motion
    noise measured for the same scene (not attributable to the backend). DIFF: a backend difference to look at."""
    over = []
    if m["mean_abs"] > lim["mean_abs"]:
        over.append("mean_abs %.2f > %.2f" % (m["mean_abs"], lim["mean_abs"]))
    if m["backend_only_pct"] > lim["over_pct"]:
        over.append("backend_only %.2f%% > %.2f%%" % (m["backend_only_pct"], lim["over_pct"]))
    if m["ssim"] < lim["ssim_min"]:
        over.append("ssim %.4f < %.4f" % (m["ssim"], lim["ssim_min"]))
    if not over:
        return "PASS", over
    k = lim.get("noise_margin", 1.5)
    if noise and m["mean_abs"] <= k * max(noise["mean_abs"], 1e-9) and m["backend_only_pct"] <= k * max(noise["backend_only_pct"], 1e-9) \
            and (1 - m["ssim"]) <= k * max(1 - noise["ssim"], 1e-9):
        return "NOISE", over
    return "DIFF", over


# ---------------------------------------------------------------------------------------------------------- reports
def build_report(out, runs, scenes, th, labels=None):
    """runs: [run tag]; captures in out/<scene>/<tag>_<n>.png. Returns the report dict and writes report.json / .md."""
    pd = th["default"]["pixel_delta"]
    ref = runs[0]
    rep = {"made": datetime.datetime.now().isoformat(timespec="seconds"), "reference": ref, "runs": runs, "scenes": {},
           "thresholds": th, "host": _host()}
    if labels:
        rep["run_info"] = labels
    for sc in scenes:
        folder = os.path.join(out, sc)
        shots = {r: [load_rgb(p) for p in sorted(glob.glob(os.path.join(folder, "%s_[0-9].png" % r)))] for r in runs}
        if not shots.get(ref):
            rep["scenes"][sc] = {"error": "no reference pictures"}
            continue
        lim = limits_for(th, sc)
        pd = lim["pixel_delta"]
        motion = motion_mask(shots[ref], pd)
        entry = {"what": SCENES.get(sc, {}).get("what", ""), "limits": lim, "runs": {}}
        if motion is not None:
            entry["motion_pct"] = round(100.0 * float(motion.mean()), 3)
            intra, _, _ = pair_metrics(shots[ref][0], shots[ref][1], pd)
            entry["intra_run"] = intra  # two shots of the reference run: what the scene itself moves
        noise = None
        repeats = [r for r in runs[1:] if _base(r) == _base(ref)]
        for r in runs[1:]:
            if not shots.get(r):
                entry["runs"][r] = {"error": "no pictures"}
                continue
            m, only, dmax = pair_metrics(shots[ref][0], shots[r][0], pd, motion)
            if r in repeats and noise is None:
                noise = m
            entry["runs"][r] = m
            write_pictures(shots[ref][0], shots[r][0], only, dmax, folder, r, (ref, r))
        # the noise to judge by: the same backend run again when there is one, else the motion between two shots
        noise = noise or entry.get("intra_run")
        entry["noise"] = noise
        for r, m in entry["runs"].items():
            if "error" not in m:
                m["verdict"], m["over"] = judge(m, lim, noise if r not in repeats else None)
                if r in repeats:
                    m["verdict"] = "NOISE-FLOOR" if m["verdict"] != "PASS" else "PASS"
        rep["scenes"][sc] = entry
    with open(os.path.join(out, "report.json"), "w", encoding="utf-8") as f:
        json.dump(rep, f, indent=1)
    with open(os.path.join(out, "report.md"), "w", encoding="utf-8") as f:
        f.write(markdown(rep))
    return rep


def markdown(rep):
    L = ["# Backend parity report", "", "made %s on %s, reference run `%s`" % (rep["made"], rep["host"], rep["reference"]), ""]
    for tag, info in sorted(rep.get("run_info", {}).items()):
        L.append("- `%s`: %s" % (tag, info))
    L += ["", "| scene | run | verdict | mean abs | max | over % | backend-only % | PSNR dB | SSIM | mean RGB (ref-run) |",
          "|---|---|---|---|---|---|---|---|---|---|"]
    for sc, e in rep["scenes"].items():
        if "error" in e:
            L.append("| %s | - | ERROR | %s | | | | | | |" % (sc, e["error"]))
            continue
        n = e.get("intra_run")
        if n:
            L.append("| %s | (2 shots of %s) | motion | %.2f | %d | %.2f | - | %.1f | %.4f | |" % (
                sc, rep["reference"], n["mean_abs"], n["max_abs"], n["over_pct"], n["psnr_db"], n["ssim"]))
        for r, m in e["runs"].items():
            if "error" in m:
                L.append("| %s | %s | ERROR | %s | | | | | | |" % (sc, r, m["error"]))
                continue
            L.append("| %s | %s | **%s** | %.2f | %d | %.2f | %.2f | %.1f | %.4f | %s |" % (
                sc, r, m["verdict"], m["mean_abs"], m["max_abs"], m["over_pct"], m["backend_only_pct"], m["psnr_db"], m["ssim"],
                ", ".join("%+.1f" % v for v in m["mean_rgb"])))
    L += ["", "Verdicts: PASS = within tools/backend_parity_thresholds.json; NOISE = over, but within noise_margin x the "
          "measured noise (same backend run again, else two shots of one run); DIFF = a backend difference to look at "
          "(<scene>/<run>_sbs.png, _diff.png: magenta = over pixel_delta and not moving in the reference run).", ""]
    return "\n".join(L)


def _base(tag):
    return re.sub(r"#\d+$", "", tag)


def _host():
    return "%s %s (%s)" % (platform.system(), platform.release(), platform.machine())


# ---------------------------------------------------------------------------------------------------------- backends
def find_mac_driver(kind):
    for p in MAC_VULKAN.get(kind, []):
        if os.path.exists(p):
            return p
    return None


def backend_env(spec, work):
    """(SA_RHI value, extra environment, description) for a backend spec (see the module doc)."""
    name, _, drv = spec.partition("@")
    name = name.lower()
    if name not in ("metal", "vulkan", "d3d11", "null"):
        raise SystemExit("unknown backend %r (metal, vulkan, d3d11)" % name)
    env = {"SA_RHI": name}
    if not drv:
        return name, env, name + " (system driver)"
    kind, _, arg = drv.partition(":")
    if kind == "moltenvk":
        lib = arg or find_mac_driver("moltenvk")
        if not lib or not os.path.exists(lib):
            raise SystemExit("no libMoltenVK.dylib found: give vulkan@moltenvk:/path/libMoltenVK.dylib")
        d = os.path.join(work, "moltenvk")  # a folder with MoltenVK only: the loader names are not found, MoltenVK is
        os.makedirs(d, exist_ok=True)
        link = os.path.join(d, "libMoltenVK.dylib")
        if not os.path.exists(link):
            os.symlink(lib, link)
        env["DYLD_LIBRARY_PATH"] = d
        return name, env, "vulkan via MoltenVK (%s)" % lib
    if kind in ("kosmickrisp", "lavapipe", "icd"):
        icd = (arg.split(":")[0] if kind == "icd" else find_mac_driver(kind))
        if not icd or not os.path.exists(icd):
            raise SystemExit("no ICD json for %s found (give vulkan@icd:/path/x_icd.json[:loader_dir])" % kind)
        loader = arg.split(":")[1] if kind == "icd" and ":" in arg else os.path.dirname(icd)
        env.update({"VK_DRIVER_FILES": icd, "VK_ICD_FILENAMES": icd})
        if sys.platform == "darwin":
            env["DYLD_LIBRARY_PATH"] = loader
        elif sys.platform.startswith("linux"):
            env["LD_LIBRARY_PATH"] = loader
        return name, env, "vulkan via the loader in %s, ICD %s" % (loader, icd)
    raise SystemExit("unknown Vulkan driver %r" % kind)


def run_tags(specs):
    """'metal,metal,vulkan@moltenvk' -> ['metal', 'metal#2', 'vulkan-moltenvk']: one folder-safe tag per run."""
    tags, seen = [], {}
    for s in specs:
        t = re.sub(r"[^A-Za-z0-9]+", "-", s.split(":")[0]).strip("-").lower()
        seen[t] = seen.get(t, 0) + 1
        tags.append(t if seen[t] == 1 else "%s#%d" % (t, seen[t]))
    return tags


# ---------------------------------------------------------------------------------------------------------- the game


def enter_scene(name, s):
    """Puts the game into scene `s`: keys up, camera back to the game's, clock, weather, empty streets, teleport,
    vehicle, fixed camera."""
    for k in ("W", "S", "Space", "MouseLeft", "MouseRight"):
        cmd("key %s up" % k)
    cmd("native !02EB")  # the game's camera (a fixed one left from the last scene)
    time.sleep(0.5)
    cmd("trainer time %s freeze" % s["time"])
    cmd("trainer weather %d" % s["wx"])
    cmd("native 01EB 0.0f")  # no traffic
    cmd("native 03DE 0.0f")  # no pedestrians
    tp = s["tp"].split()
    r = cmd("trainer tp %s %s %s %s" % (tp[0], tp[1], tp[2], tp[3] if len(tp) > 3 else "0"))
    if not r.startswith("ok"):
        raise RuntimeError("tp: " + r)
    time.sleep(8)  # the area streams in
    if s.get("veh"):
        r = cmd("trainer veh %d drive" % s["veh"])
        if not r.startswith("ok"):
            raise RuntimeError("veh: " + r)
        time.sleep(4)
        x, y, z, h = mod_compare.pose()
        cmd("trainer eject")
        time.sleep(3)
        fw, rt, up = s["cam"]
        fx, fy, rx, ry = -math.sin(h), math.cos(h), math.cos(h), math.sin(h)
        mod_compare.fixed_camera(x + fx * fw + rx * rt, y + fy * fw + ry * rt, z + up, x, y, z + 0.6)
    elif s.get("cam"):
        (cx, cy, cz), (lx, ly, lz) = s["cam"]
        mod_compare.fixed_camera(cx, cy, cz, lx, ly, lz)
    time.sleep(3.0)
    for k in s.get("keys", []):
        cmd("press %s 150" % k)
        time.sleep(2.5)
    for c in s.get("cmds", []):
        cmd(c)
        time.sleep(1.5)


def tear_down(s):
    for c in s.get("undo", []):
        cmd(c)
    for k in s.get("keys", []):
        cmd("press %s 150" % k)
        time.sleep(1.5)


def logged_backend(log_path):
    """'Vulkan on Apple M5 Pro' from the game's '[present] <backend> on <adapter>' line (None: not yet / not found)."""
    try:
        with open(log_path, errors="replace") as f:
            for line in f:
                m = re.search(r"\[present\] (D3D11|Vulkan|Metal|null) on (.*)", line)
                if m:
                    return m.group(1) + " on " + m.group(2).strip()
    except OSError:
        pass
    return None


class BootStuck(RuntimeError):
    """The game started but never reached the street (a load that hangs): the run is tried again on fresh data."""


def capture_run(a, spec, tag, scenes, work, data):
    """One game with backend `spec`: every scene, SHOTS pictures each, to out/<scene>/<tag>_<n>.png. Returns a line
    describing the run (backend and adapter the game reported)."""
    name, env, desc = backend_env(spec, work)
    env.update({"PS2X_CAPTURE_SIZE": a.size, "SDL_MAC_BACKGROUND_APP": "1", "SA_MODS": "0"})
    env.update(dict(e.split("=", 1) for e in a.env))
    log = "game_%s.log" % tag.replace("#", "_")
    g = gamectl.HiddenGame(a.exe, a.iso, data, PORT, env=env, keep=True, copy_data=False, work=work, log=log, stop="kill",
                           grace=3.0, quit_timeout=20.0, kept_note=None, ini_lines=a.ini_lines, ini_env=True)
    try:
        t0 = time.time()
        while not gamectl.available(PORT):  # a run can queue for a game slot; a game that ended is not waited for
            if g.proc.poll() is not None or time.time() - t0 > a.timeout:
                raise SystemExit("[%s] the game %s (log: %s)" % (
                    tag, "ended (code %s)" % g.proc.returncode if g.proc.poll() is not None else "did not answer", g.log_path))
            time.sleep(1.0)
        got = logged_backend(g.log_path) or "?"
        print("[%s] %s -> game says: %s" % (tag, desc, got), flush=True)
        if name != "null" and not got.lower().startswith(name if name != "d3d11" else "d3d11"):
            raise SystemExit("[%s] asked for %s, the game drew with %s (log: %s)" % (tag, name, got, g.log_path))
        if not g.wait_player(a.player_wait):
            raise BootStuck("[%s] the game never got a player ped in %d s (log: %s)" % (tag, a.player_wait, g.log_path))
        time.sleep(3)
        cmd("trainer god 1")
        cmd("setting game.traffic_density 0")
        cmd("setting game.ped_density 0")
        for sc in scenes:
            s = SCENES[sc]
            folder = os.path.join(a.out, sc)
            os.makedirs(folder, exist_ok=True)
            for attempt in (1, 2):
                try:
                    enter_scene(sc, s)
                    for n in range(a.shots):
                        r = cmd("screenshot " + os.path.join(folder, "%s_%d.png" % (tag, n)))
                        if not r.startswith("ok"):
                            raise RuntimeError("screenshot: " + r)
                        time.sleep(a.gap)
                    tear_down(s)
                    print("[%s] %-14s done" % (tag, sc), flush=True)
                    break
                except (RuntimeError, OSError, TimeoutError) as e:
                    print("[%s] %s attempt %d failed: %s" % (tag, sc, attempt, e), flush=True)
                    if attempt == 2:
                        raise SystemExit("[%s] scene %s failed twice (log: %s)" % (tag, sc, g.log_path))
        return "%s; game: %s" % (desc, got)
    finally:
        g.stop()


def zip_report(out):
    name = "parity-%s-%s.zip" % (re.sub(r"[^A-Za-z0-9]+", "-", socket.gethostname().split(".")[0]) or "host",
                                 datetime.datetime.now().strftime("%Y%m%d-%H%M"))
    path = os.path.join(out, name)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for root, _, files in os.walk(out):
            for f in files:
                if f.endswith((".png", ".json", ".md")) and not f.endswith(".zip"):
                    full = os.path.join(root, f)
                    z.write(full, os.path.relpath(full, out))
    return path


# ---------------------------------------------------------------------------------------------------------- main
def self_check():
    import numpy as np
    from PIL import Image
    out = tempfile.mkdtemp(prefix="backend_parity_selftest_")
    rng = np.random.default_rng(1)
    base = rng.integers(0, 255, (96, 128, 3), dtype=np.uint8)
    ok = True
    for sc in ("same", "shifted"):
        os.makedirs(os.path.join(out, sc))
        a0 = base.copy()
        a1 = base.copy()
        a1[:8, :8] = 0  # moving corner (motion between two shots)
        b = base.copy()
        if sc == "shifted":
            b[40:60, 40:80] = np.clip(b[40:60, 40:80].astype(int) + 60, 0, 255).astype(np.uint8)  # a backend difference
        b[:8, :8] = 0
        for tag, im in (("ref_0", a0), ("ref_1", a1), ("run_0", b), ("run_1", b)):
            Image.fromarray(im).save(os.path.join(out, sc, tag + ".png"))
    th = {"default": {"pixel_delta": 16, "mean_abs": 1.0, "over_pct": 0.5, "ssim_min": 0.98, "noise_margin": 1.5}}
    rep = build_report(out, ["ref", "run"], ["same", "shifted"], th)
    same, shifted = rep["scenes"]["same"]["runs"]["run"], rep["scenes"]["shifted"]["runs"]["run"]
    ok &= same["verdict"] == "PASS" and same["backend_only_pct"] == 0.0
    ok &= shifted["verdict"] == "DIFF" and abs(shifted["backend_only_pct"] - 100.0 * 20 * 40 / (96 * 128)) < 0.01
    ok &= shifted.get("box") == [40, 40, 80, 60]
    m, _, _ = pair_metrics(base, base, 16)
    ok &= m["psnr_db"] == 99.0 and abs(m["ssim"] - 1.0) < 1e-9
    ok &= run_tags(["metal", "metal", "vulkan@moltenvk:/x/y"]) == ["metal", "metal#2", "vulkan-moltenvk"]
    for f in ("report.json", "report.md", "shifted/run_diff.png", "shifted/run_sbs.png"):
        ok &= os.path.exists(os.path.join(out, f))
    print("selftest %s (%s); same: %s; shifted: %s" % ("ok" if ok else "FAILED", out, same["verdict"], shifted["verdict"]))
    if ok:
        shutil.rmtree(out, ignore_errors=True)
    return 0 if ok else 1


def list_here():
    print("scenes (default: %s):" % ",".join(DEFAULT_SCENES))
    for k, s in SCENES.items():
        print("  %-14s %s" % (k, s["what"]))
    if sys.platform == "darwin":
        print("Vulkan drivers found on this Mac (vulkan@<name>):")
        for kind in MAC_VULKAN:
            print("  %-12s %s" % (kind, find_mac_driver(kind) or "-"))


def main():
    global PORT
    import signal
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("stopped (SIGTERM)"))  # the game is stopped on the way out
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    gamectl.add_hidden_args(ap, PORT, keep=True, required=False)
    ap.add_argument("--out", default="build/parity")
    ap.add_argument("--backends", default="metal,metal,vulkan@moltenvk" if sys.platform == "darwin" else
                    ("d3d11,d3d11,vulkan" if os.name == "nt" else "vulkan,vulkan"))
    ap.add_argument("--scenes", default=",".join(DEFAULT_SCENES))
    # (flag, default, help): the run options; a default of False is a switch, a list collects repeats
    for flag, default, text in (
            ("--size", "1280x896", "screenshot size (PS2X_CAPTURE_SIZE; default = the hidden window, 1:1)"),
            ("--shots", 2, "pictures per scene and run (2+: motion mask)"),
            ("--gap", 0.7, "seconds between the pictures of a scene"),
            ("--timeout", 600.0, "boot wait (a run can queue for a game slot)"),
            ("--player-wait", 300.0, "seconds from the control channel to the street"),
            ("--thresholds", THRESHOLDS, "the limits file"),
            ("--env", [], "KEY=VALUE for every run, repeatable (e.g. PS2X_HW_MSAA=4)"),
            ("--resume", False, "skip a run whose pictures are all in --out already"),
            ("--zip", False, "also write parity-<host>-<date>.zip to --out"),
            ("--list", False, "the scenes and the Vulkan drivers found here"),
            ("--selftest", False, "metrics and report on made-up pictures, no game")):
        if default is False:
            ap.add_argument(flag, action="store_true", help=text)
        elif isinstance(default, list):
            ap.add_argument(flag, action="append", default=default, help=text)
        else:
            ap.add_argument(flag, type=type(default), default=default, help=text)
    ap.add_argument("--compare", nargs=2, metavar=("A_DIR", "B_DIR"), help="compare two capture folders, no game")
    a = ap.parse_args()
    if a.selftest:
        return self_check()
    if a.list:
        return list_here() or 0
    th = load_thresholds(a.thresholds)
    a.out = os.path.abspath(a.out)
    os.makedirs(a.out, exist_ok=True)
    scenes = [s for s in a.scenes.split(",") if s]
    for s in scenes:
        if s not in SCENES and not a.compare:
            ap.error("unknown scene %r (--list)" % s)

    if a.compare:  # two folders made by this tool (one run each, or pick with A_DIR=folder:tag)
        tags, info = [], {}
        for i, spec in enumerate(a.compare):
            folder, _, tag = spec.partition("=")
            src = {}
            if os.path.exists(os.path.join(folder, "report.json")):
                with open(os.path.join(folder, "report.json"), encoding="utf-8") as f:
                    src = json.load(f)
            tag = tag or (src.get("reference") or "run")
            new = "%s-%s" % ("a" if i == 0 else "b", tag)
            for sc in os.listdir(folder):
                for p in glob.glob(os.path.join(folder, sc, "%s_[0-9].png" % tag)):
                    os.makedirs(os.path.join(a.out, sc), exist_ok=True)
                    shutil.copy(p, os.path.join(a.out, sc, new + p[len(os.path.join(folder, sc, tag)):]))
            tags.append(new)
            info[new] = "%s from %s (%s)" % (tag, folder, src.get("host", "?"))
        found = sorted(d for d in os.listdir(a.out) if os.path.isdir(os.path.join(a.out, d)))
        rep = build_report(a.out, tags, [s for s in found if s in scenes] or found, th, info)
    else:
        for need in ("exe", "iso", "data"):
            if not getattr(a, need):
                ap.error("--%s is required (or --compare / --list / --selftest)" % need)
        PORT = mod_compare.PORT = a.port
        if gamectl.available(PORT):
            sys.exit("port %d already answers: another game is there (never drive someone else's game); pick a free --port" % PORT)
        specs = [s for s in a.backends.split(",") if s]
        tags = run_tags(specs)
        work = tempfile.mkdtemp(prefix="backend_parity_")
        # the same settings for every run: perf_check's fixed set (no sound, vsync, frame cap or frame interpolation;
        # defaults otherwise); the user's sa.ini is never read
        from perf_check import FIXED_INI
        a.ini_lines = ["iso=" + os.path.abspath(a.iso)] + FIXED_INI
        info = {}
        t0 = time.time()
        try:
            for spec, tag in zip(specs, tags):
                if a.resume and all(os.path.exists(os.path.join(a.out, sc, "%s_%d.png" % (tag, n)))
                                    for sc in scenes for n in range(a.shots)):
                    prev = os.path.join(a.out, "run_info.json")
                    info[tag] = "pictures of an earlier run"
                    if os.path.exists(prev):
                        with open(prev, encoding="utf-8") as f:
                            info[tag] = json.load(f).get(tag, info[tag])
                    print("[%s] pictures there already (--resume): not run again" % tag, flush=True)
                    continue
                for attempt in (1, 2):
                    # every run (and retry) starts from its own fresh copy of the data: a game writes its data folder
                    data = os.path.join(work, "data_%s_%d" % (tag.replace("#", "_"), attempt))
                    shutil.copytree(a.data, data, ignore=shutil.ignore_patterns(*gamectl.SKIP_DATA))
                    try:
                        info[tag] = capture_run(a, spec, tag, scenes, work, data)
                        break
                    except BootStuck as e:
                        print("%s%s" % (e, "; trying again" if attempt == 1 else ""), flush=True)
                        if attempt == 2:
                            raise SystemExit(str(e))
                with open(os.path.join(a.out, "run_info.json"), "w") as f:
                    json.dump(info, f, indent=1)
        finally:
            os.makedirs(a.out, exist_ok=True)
            for f in glob.glob(os.path.join(work, "game_*.log")):  # the logs stay with the report (no game data)
                shutil.copy(f, a.out)
            if not a.keep:
                shutil.rmtree(work, ignore_errors=True)
            else:
                print("scratch kept:", work)
        rep = build_report(a.out, tags, scenes, th, info)
        rep["seconds"] = round(time.time() - t0)
    print(markdown(rep))
    if a.zip:
        print("zip:", zip_report(a.out))
    print("report: %s/report.md (pictures: never commit them)" % a.out)
    worst = [m["verdict"] for e in rep["scenes"].values() for m in e.get("runs", {}).values()]
    return 1 if "DIFF" in worst or any("error" in e for e in rep["scenes"].values()) else 0


if __name__ == "__main__":
    sys.exit(main())
