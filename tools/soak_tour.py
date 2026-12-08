#!/usr/bin/env python3
"""Hidden soak with a teleport tour: tries to break the merged memory work (stream cap, TXD pixel arena, RAM 256).

    python3 tools/soak_tour.py --name a_user --mods "JeffersonRetextured" --minutes 15 --out build/scratch/soak/a_user
    python3 tools/soak_tour.py --name c_stock --mods "" --minutes 15 --out ...
    python3 tools/soak_tour.py --name ctl --mods JeffersonRetextured --env SA_TEX_ARENA=0 --ram 256 ...

Boots the game hidden (PS2X_HIDDEN=1) on an APFS clone of --data (cp -c; the deployed data folder is never written), writes
mods/modmanager.ini so exactly the --mods (comma separated folder names) are on, then loops a tour (Jefferson, Grove, LV, SF bridge,
downtown, countryside, desert, docks, airport): --dwell seconds per stop, a vehicle at each stop, weather / time changes, and two idle
stops (--idle seconds, at 1/3 and 2/3 of the run). Every --fine seconds: `limits` + RSS + footprint; every --snap seconds: the
`limits`, `texarena`, `drawdist`, `perf` and `memprobe` (SA_MEMPROBE=1) answers are appended to snaps.txt. The game's own watchdog:
the run is killed at --minutes + a margin. Output in --out: fine.csv, snaps.txt, game.log, summary.json, summary.txt."""
import argparse, csv, json, os, re, shutil, signal, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl

TOUR = [
    ("jefferson", "2232.0 -1159.0 26.0"),
    ("grove", "2488.5 -1666.0 13.3"),
    ("lv_strip", "2040.0 1280.0 11.0"),
    ("sf_bridge", "-2670.0 1600.0 56.0"),
    ("downtown", "1480.0 -1710.0 14.0"),
    ("countryside", "-2150.0 -2400.0 31.0"),
    ("desert", "400.0 2500.0 16.5"),
    ("docks", "1267.9 -2252.1 14.8"),
    ("airport", "1960.0 -2200.0 14.0"),
]
CARS = [411, 477, 445, 560, 487, 522, 429, 506]
WEATHERS = [1, 8, 2, 9, 0, 4, 11]
TIMES = [12, 22, 6, 3, 17, 9]


def num(p, t, d=None):
    m = re.search(p, t)
    return float(m.group(1)) if m else d


rss_mb = gamectl.rss_mb  # process memory (tools/gamectl.py)


def footprint_mb(pid):
    return gamectl.footprint_mb(pid, timeout=30)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", required=True)
    ap.add_argument("--mods", default="", help="comma separated mod folder names to enable (all others off)")
    ap.add_argument("--minutes", type=float, default=15.0)
    ap.add_argument("--dwell", type=float, default=25.0)
    ap.add_argument("--idle", type=float, default=120.0)
    ap.add_argument("--fine", type=float, default=10.0)
    ap.add_argument("--snap", type=float, default=120.0)
    ap.add_argument("--port", type=int, default=49142)
    ap.add_argument("--ram", type=int, default=None, help="game memory MB (default: SA_RAM_MB or 256)")
    ap.add_argument("--binary", required=True)
    ap.add_argument("--data", required=True, help="data folder to clone (cp -c)")
    ap.add_argument("--ini", required=True, help="sa.ini to start from (copied; game.ram_mb replaced)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--env", action="append", default=[], metavar="K=V")
    ap.add_argument("--boot-timeout", type=float, default=900.0)
    a = ap.parse_args()

    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    work = os.path.join(out, "work")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    data = work + "/data"
    subprocess.check_call(["cp", "-cR", a.data, data])
    for sub in ("recordings", "backups"):
        shutil.rmtree(os.path.join(data, sub), ignore_errors=True)
    # modmanager.ini: exactly the requested mods on
    mods_dir = data + "/mods"
    want = [m for m in a.mods.split(",") if m]
    lines = ["[enabled]"]
    for n in sorted(os.listdir(mods_dir)):
        if os.path.isdir(os.path.join(mods_dir, n)) and not n.startswith("_"):
            lines.append("%s=%d" % (n, 1 if n in want else 0))
    for w in want:
        if not os.path.isdir(os.path.join(mods_dir, w)):
            sys.exit("no such mod folder: " + w)
    lines += ["", "[priority]", "", "[allow]", ""]
    open(mods_dir + "/modmanager.ini", "w").write("\n".join(lines))
    ini = []
    for line in open(a.ini).read().splitlines():
        k = line.split("=", 1)[0]
        if k in ("game.ram_mb", "audio.volume") or k.startswith("window.") or k.startswith("display.vsync"):
            continue
        ini.append(line)
    ram_mb = a.ram if a.ram is not None else int(os.environ.get("SA_RAM_MB", "256"))
    ini += ["game.ram_mb=%d" % ram_mb, "audio.volume=0", "display.vsync=0"]
    open(work + "/sa.ini", "w").write("\n".join(ini) + "\n")
    iso = [l.split("=", 1)[1] for l in ini if l.startswith("iso=")][0]
    env = {"SA_SETTINGS_INI": work + "/sa.ini", "SA_RAM_MB": str(ram_mb), "SA_MEMPROBE": "1",
           "PS2X_GS": "hw", "PS2X_HW_SCALE": "1", "SA_NATIVE_WORLD": "1", "SA_NATIVE_VEHICLES": "1", "SA_NATIVE_PEDS": "1",
           "PS2X_CAPTURE_SIZE": "960x672", "PS2X_HIDDEN_WINDOW": "1920x1080"}
    for kv in a.env:
        k, v = kv.split("=", 1)
        env[k] = v
    merged = dict(os.environ, **env)
    if merged.get("PS2X_AUDIO_REAL") != "1" and "PS2X_AUDIO_SIM" not in merged:
        env["PS2X_AUDIO_SIM"] = "1"  # silent unless PS2X_AUDIO_REAL=1 (a PS2X_AUDIO_SIM of yours is kept)
    # --binary run in place in `work` (the data clone and sa.ini are there); leaving: quit (10 s), 3 s, kill, delete work
    g = gamectl.HiddenGame(a.binary, iso, data, a.port, copy_data=False, copy_exe=False, work=work, log=out + "/game.log",
                           env=env, audio_sim=False, stop="kill", grace=3, quit_timeout=10, kept_note=None)
    proc = g.proc
    print("soak %s: pid %d, mods=%s, ram=%d, env=%s" % (a.name, proc.pid, want, ram_mb, a.env), flush=True)
    snaps = open(out + "/snaps.txt", "w")

    def cmd(c, t=40.0):
        return gamectl.send(c, a.port, t)

    died = None
    fine_rows = []
    t0 = None
    stop = {"flag": False}
    signal.signal(signal.SIGTERM, lambda *_: stop.update(flag=True))
    signal.signal(signal.SIGINT, lambda *_: stop.update(flag=True))

    def snap(tag):
        parts = ["==== %s t=%.2f min" % (tag, (time.time() - t0) / 60)]
        for c in ("limits", "texarena", "drawdist", "perf", "memprobe"):
            try:
                parts.append("[%s] %s" % (c, cmd(c, 60)))
            except Exception as e:
                parts.append("[%s] ERROR %s" % (c, e))
        snaps.write("\n".join(parts) + "\n")
        snaps.flush()

    def fine(now):
        try:
            lim = cmd("limits")
        except OSError:
            lim = ""
        r = {"t_min": round((now - t0) / 60, 3), "heap_free_mb": num(r" free=([\d.]+)MB", lim), "heap_minfree_mb": num(r"minfree=([\d.]+)MB", lim),
             "stream_used_mb": num(r"stream=([\d.]+)/", lim), "stream_budget_mb": num(r"stream=[\d.]+/([\d.]+)MB", lim),
             "rss_mb": rss_mb(proc.pid), "footprint_mb": footprint_mb(proc.pid)}
        try:
            r["fps"] = num(r"game_fps=([\d.]+)", cmd("perf"))
        except OSError:
            r["fps"] = None
        fine_rows.append(r)
        return r

    try:
        if not gamectl.wait(a.port, a.boot_timeout):
            died = "no answer within %ds" % a.boot_timeout
            raise RuntimeError(died)
        for _ in range(8):
            cmd("press Shift 150")
            time.sleep(1.2)
        time.sleep(12)
        cmd("trainer god 1")
        cmd("timing cap 0")
        cmd("limits reset")
        cmd("drawdist reset")
        t0 = time.time()
        end = t0 + a.minutes * 60
        idle_at = [t0 + a.minutes * 60 / 3, t0 + a.minutes * 60 * 2 / 3]
        next_fine = next_snap = t0
        stopn = 0
        idle_until = 0
        stop_until = 0
        veh_at = 0
        drove = True
        while time.time() < end and not stop["flag"]:
            now = time.time()
            if proc.poll() is not None:
                died = "game exited with code %s at %.1f min" % (proc.returncode, (now - t0) / 60)
                break
            try:
                if idle_at and now >= idle_at[0]:
                    idle_at.pop(0)
                    idle_until = now + a.idle
                    stop_until = idle_until
                    for k in ("W", "S", "Space"):
                        cmd("key %s up" % k)
                    print("%5.1f min  IDLE %.0fs here" % ((now - t0) / 60, a.idle), flush=True)
                    snaps.write("---- idle start t=%.2f\n" % ((now - t0) / 60))
                elif now >= stop_until:
                    name, pos = TOUR[stopn % len(TOUR)]
                    for k in ("W", "S", "Space"):
                        cmd("key %s up" % k)
                    cmd("trainer weather %d" % WEATHERS[stopn % len(WEATHERS)])
                    cmd("trainer time %d 0" % TIMES[stopn % len(TIMES)])
                    cmd("trainer tp %s 0" % pos)
                    stopn += 1
                    stop_until = now + a.dwell
                    veh_at = now + 8
                    drove = False
                    print("%5.1f min  tp %s" % ((now - t0) / 60, name), flush=True)
                elif not drove and now >= veh_at and now >= idle_until:
                    cmd("trainer veh %d drive" % CARS[stopn % len(CARS)])
                    cmd("key W down")
                    drove = True
                if now >= next_fine:
                    r = fine(now)
                    next_fine = now + a.fine
                    if now >= next_snap:
                        snap("snap")
                        next_snap = now + a.snap
                        print("%5.1f min  rss %.0f fp %s heap free %s stream %s/%s fps %s" % (
                            r["t_min"], r["rss_mb"] or -1, r["footprint_mb"] and round(r["footprint_mb"]), r["heap_free_mb"], r["stream_used_mb"],
                            r["stream_budget_mb"], r["fps"]), flush=True)
            except OSError as e:
                if proc.poll() is not None:
                    died = "game exited with code %s at %.1f min" % (proc.returncode, (time.time() - t0) / 60)
                    break
                print("control error: %s" % e, flush=True)
                time.sleep(3)
                if not gamectl.available(a.port):
                    died = "game stopped answering at %.1f min (pid alive: %s)" % ((time.time() - t0) / 60, proc.poll() is None)
                    break
            time.sleep(0.5)
        if not died:
            snap("final")
    except RuntimeError:
        pass
    finally:
        g.close()

    if fine_rows:
        with open(out + "/fine.csv", "w", newline="") as fh:
            w = csv.DictWriter(fh, fieldnames=list(fine_rows[0].keys()))
            w.writeheader()
            w.writerows(fine_rows)
    summ = {"name": a.name, "minutes": a.minutes, "mods": want, "ram": a.ram, "env": a.env, "died": died, "samples": len(fine_rows)}
    for c in ("rss_mb", "footprint_mb", "heap_free_mb", "stream_used_mb", "stream_budget_mb", "fps"):
        v = [r[c] for r in fine_rows if r.get(c) is not None]
        if v:
            summ[c] = {"first": v[0], "last": v[-1], "min": min(v), "max": max(v), "mean": round(sum(v) / len(v), 2)}
    json.dump(summ, open(out + "/summary.json", "w"), indent=1)
    print(json.dumps(summ, indent=1))
    sys.exit(1 if died else 0)


if __name__ == "__main__":
    main()
