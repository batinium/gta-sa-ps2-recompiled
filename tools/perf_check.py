#!/usr/bin/env python3
"""Render-time regression check: a short fixed set of hidden scenes against a per-machine baseline.

    python3 tools/perf_check.py --update-baseline          measure and write tests/perf_check/baseline_<host>.json
    python3 tools/perf_check.py                            measure and compare; exit 1 when a metric regressed
    python3 tools/perf_check.py --binary PATH --tolerance 0.15 --scenes day_grove,drive_fast

Scenes (the definitions of tools/native_survey.py): day_grove, downtown_day, drive_fast, casino_4dragons, countryside.
Fixed settings: a generated sa.ini with the defaults except the iso, no sound, vsync and frame cap off; hidden window
1920x1080, capture 960x672, scratch copy of the data (no mods), the binary copied and ad-hoc signed (the build itself is
never touched). Per scene: --readings one-second `perf` readings after the scene settled; the MEDIAN of each metric
(game_fps, game_ms, worker_ms) is kept, so one slow second does not count. A scene that looks regressed is measured once
more and the better median wins. The baseline also keeps each metric's spread (p10..p90 over the median) and a comparison
tolerates max(--tolerance, 1.5 x that spread), at most twice --tolerance, so a noisy scene does not fail on noise.
Exit codes: 0 ok, 1 regression, 2 the game died, 3 inconclusive (a slow scene while the load average was above
--max-load, default cores / 3: other jobs on the machine). fps is "higher is better", the two ms values "lower is better". Compare on the same machine, with nothing else running
(the load average is printed; a game from another agent holds a slot, see tools/slots.py --status)."""
import argparse, json, os, platform, re, shutil, statistics, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
import sa_paths  # main_checkout: the builds a worktree shares
from native_survey import SCENES, scene_setup

SCENE_SET = ["day_grove", "downtown_day", "drive_fast", "casino_4dragons", "countryside"]
METRICS = {"game_fps": +1, "game_ms": -1, "worker_ms": -1}  # +1: higher is better
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIXED_INI = ["audio.volume=0", "display.vsync=0", "display.frame_cap=0", "display.frame_interp=0", "graphics.perf_overlay=0",
             "game.ram_mb=64", "game.limits=1", "graphics.model_memory_auto=1"]


def host():
    return re.sub(r"[^A-Za-z0-9_.-]+", "_", platform.node().split(".")[0]) or "host"


def baseline_path():
    return os.path.join(ROOT, "tests", "perf_check", "baseline_%s.json" % host())


def spread(vals, med):
    s = sorted(vals)
    lo, hi = s[int(0.1 * (len(s) - 1))], s[int(round(0.9 * (len(s) - 1)))]
    return round((hi - lo) / med, 4) if med else 0.0


def measure(a):
    """Runs the scenes in one hidden game; returns {scene: {metric: {median, spread}}}."""
    main_root = sa_paths.main_checkout(ROOT)
    binary = a.binary or os.path.join(main_root, "build/play_release/sa_play")
    ini_src = os.path.join(main_root, "build/play_release/sa.ini")
    iso = a.iso
    if not iso and os.path.exists(ini_src):
        iso = next((l.split("=", 1)[1] for l in open(ini_src).read().splitlines() if l.startswith("iso=")), None)
    iso = iso or os.path.join(main_root, "build/iso/sa_usa_v103.iso")
    data_src = a.data or os.path.join(main_root, "build/play_release/data")
    env = dict(gamectl.PERF_ENV)
    for kv in a.env:
        k, v = kv.split("=", 1)
        env[k] = v
    g = gamectl.HiddenGame(binary, iso, data_src, a.port, env=env, keep=True, prefix="perfcheck_",
                           skip=("mods*", "recordings", "backups"), ini_lines=["iso=" + iso] + FIXED_INI, stop="kill",
                           quit_timeout=None, kept_note=None)
    work, data, proc = g.work, g.data, g.proc

    def cmd(c, t=40.0):
        try:
            return gamectl.send(c, a.port, t)
        except OSError as e:
            if proc.poll() is not None or not gamectl.available(a.port):
                print("error: the game died during '%s' (%s); log %s/game.log" % (c, e, work), flush=True)
                proc.kill()
                os._exit(2)  # a crash is not a number: neither a pass nor a regression
            raise

    def readings(n):
        out = []
        for _ in range(n):
            out.append({k: float(v) for k, v in gamectl.numbers(cmd("perf")).items() if k in METRICS})
            time.sleep(1)
        return out

    def summarize(rs):
        res = {}
        for m in METRICS:
            v = [r[m] for r in rs if m in r]
            med = statistics.median(v) if v else 0.0
            res[m] = {"median": round(med, 3), "spread": spread(v, med) if v else 0.0}
        return res

    results = {}
    try:
        if not g.wait(a.boot_timeout):
            raise SystemExit("error: the game did not answer within %ds (see %s/game.log)" % (a.boot_timeout, work))
        g.skip_intro()
        cmd("trainer god 1")
        cmd("timing cap 0")
        base = a.baseline_data.get("scenes", {}) if a.baseline_data else {}
        for name in a.scenes:
            s = SCENES[name]
            scene_setup(cmd, s, extras=False, press=False)
            load0 = os.getloadavg()[0]
            res = summarize(readings(a.readings))
            for _ in range(a.retries):  # looks slow: measure again (other jobs come and go), the best median of each metric wins
                if not (base.get(name) and regressions(name, res, base[name], a)):
                    break
                time.sleep(5)
                again = summarize(readings(a.readings))
                for m, d in METRICS.items():
                    if (again[m]["median"] - res[m]["median"]) * d > 0:
                        res[m] = again[m]
            for k in s.get("keys", []):
                cmd("key %s up" % k)
            res["load"] = round(max(load0, os.getloadavg()[0]), 1)
            results[name] = res
            print("%-16s fps %7.1f  game %6.2f ms  worker %6.2f ms  (load %.1f)" % (
                name, res["game_fps"]["median"], res["game_ms"]["median"], res["worker_ms"]["median"], os.getloadavg()[0]), flush=True)
    finally:
        try:
            cmd("quit", 10)  # through cmd(): a game that died at the end still exits 2
        except Exception:
            pass
        g.stop()
        shutil.rmtree(data, ignore_errors=True)
    results["_meta"] = {"binary_size": os.path.getsize(binary), "binary_mtime": int(os.path.getmtime(binary))}
    return results


def regressions(name, cur, base, a):
    """List of 'metric: base -> now (+x%)' strings for the metrics that are worse than the baseline by more than the tolerance."""
    bad = []
    for m, d in METRICS.items():
        if m not in base or m not in cur or not base[m]["median"]:
            continue
        b, c = base[m]["median"], cur[m]["median"]
        tol = min(max(a.tolerance, 1.5 * base[m].get("spread", 0.0)), 2 * a.tolerance)
        worse = (b - c) / b if d > 0 else (c - b) / b  # fraction by which it got worse
        floor = 8.0 if d > 0 else 0.5  # fps / ms: a smaller absolute change is the counters' resolution and noise, never a regression
        if worse > tol and abs(b - c) > floor:
            bad.append("%s %s: %.2f -> %.2f (%+.0f%% worse, tolerance %.0f%%)" % (name, m, b, c, 100 * worse, 100 * tol))
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--update-baseline", action="store_true", help="write the measurement as this host's baseline")
    ap.add_argument("--baseline", default=None, help="baseline file (default tests/perf_check/baseline_<host>.json)")
    ap.add_argument("--binary", default=None, help="default: build/play_release/sa_play of the main checkout")
    ap.add_argument("--iso", default=None)
    ap.add_argument("--data", default=None)
    ap.add_argument("--scenes", default=",".join(SCENE_SET))
    ap.add_argument("--readings", type=int, default=10, help="one-second perf readings per scene")
    ap.add_argument("--max-load", type=float, default=(os.cpu_count() or 4) / 3.0,
                    help="1-minute load average above which a slow scene is inconclusive (exit 3) instead of a regression (exit 1)")
    ap.add_argument("--retries", type=int, default=2, help="extra measurements of a scene that looks regressed")
    ap.add_argument("--tolerance", type=float, default=0.15, help="allowed fraction worse than the baseline")
    ap.add_argument("--env", action="append", default=[], metavar="K=V", help="extra environment for the game (e.g. SA_REALISTIC_SPAWN=0)")
    ap.add_argument("--port", type=int, default=47985)
    ap.add_argument("--boot-timeout", type=float, default=900.0)
    a = ap.parse_args()
    a.scenes = a.scenes.split(",")
    # the game starts in a scratch folder: a relative path would not be found there (the game died at start, silently)
    a.binary, a.iso, a.data, a.baseline = (os.path.abspath(p) if p else p for p in (a.binary, a.iso, a.data, a.baseline))
    if a.update_baseline:
        a.readings = max(a.readings, 20)  # a baseline deserves more readings than a check
    for s in a.scenes:
        if s not in SCENES:
            sys.exit("error: unknown scene " + s)
    path = a.baseline or baseline_path()
    a.baseline_data = None
    if not a.update_baseline:
        if not os.path.exists(path):
            sys.exit("error: no baseline %s; create it with --update-baseline" % path)
        a.baseline_data = json.load(open(path))
    res = measure(a)
    meta = res.pop("_meta")
    if a.update_baseline:
        old = {}
        if os.path.exists(path):
            old = json.load(open(path)).get("scenes", {})
        old.update(res)  # a partial --scenes run updates only those scenes
        os.makedirs(os.path.dirname(path), exist_ok=True)
        json.dump({"host": host(), "machine": platform.platform(), "date": time.strftime("%Y-%m-%d"), "readings": a.readings, **meta, "scenes": old},
                  open(path, "w"), indent=1)
        print("baseline written:", path)
        return
    bad, busy = [], False
    for name in a.scenes:
        if name in a.baseline_data["scenes"]:
            r = regressions(name, res[name], a.baseline_data["scenes"][name], a)
            bad += r
            busy = busy or (bool(r) and res[name]["load"] > a.max_load)
        else:
            print("note: no baseline for", name)
    if bad and busy:  # the machine was busy while a scene looked slow: no verdict
        print("INCONCLUSIVE (load average above %.1f while measuring; run again when the machine is quiet):\n  " % a.max_load + "\n  ".join(bad))
        sys.exit(3)
    if bad:
        print("REGRESSIONS:\n  " + "\n  ".join(bad))
        sys.exit(1)
    print("perf_check: OK (%d scenes within tolerance)" % len(a.scenes))


if __name__ == "__main__":
    main()
