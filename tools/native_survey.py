#!/usr/bin/env python3
"""Hidden-run scene sweep: which draws still go through the emulated GS / VU1 path, per scene, and what the threads cost.

    python3 tools/native_survey.py EXE ISO DATA_DIR OUT_JSON [PORT] [SCENES=a,b,c] [SECS=8] [INI=sa.ini] [K=V ...]

Per scene: teleport / time / weather / vehicle / effect set-up, `gsdraws reset`, SECS one-second `perf` readings, then
`gsdraws` (the draws still made from GS primitives by kind: program id, framebuffer, state). The result is a JSON list
(one object per scene: mean perf counters + the gsdraws lines).
K=V pairs are environment variables for the game. The data dir is copied (mods, cache, recordings left out); the game
runs hidden on its own port with SA_DRAW_STATS=1 PS2X_HW_DRAW_SOURCES=1; a running game is never touched."""
import json, os, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl

GROVE = "2488.5 -1666.0 13.3"
# name: dict(tp, int (interior id), time ("h m"), wx (weather id), veh, run (list of commands), keys (held), after (cmds))
SCENES = {
    "day_grove":    dict(tp=GROVE, time="12 0", wx=1),
    "night_grove":  dict(tp=GROVE, time="2 0", wx=1),
    "dusk_grove":   dict(tp=GROVE, time="19 30", wx=1),
    "rain":         dict(tp=GROVE, time="14 0", wx=8),
    "fog":          dict(tp=GROVE, time="14 0", wx=9),
    "sandstorm":    dict(tp=GROVE, time="14 0", wx=19),
    "downtown_day": dict(tp="1480.0 -1710.0 14.0", time="12 0", wx=1, peds=12),
    "downtown_night": dict(tp="1480.0 -1710.0 14.0", time="1 0", wx=1, peds=12),
    "countryside":  dict(tp="-2150.0 -2400.0 31.0", time="12 0", wx=1),
    "desert":       dict(tp="400.0 2500.0 16.5", time="12 0", wx=1),
    "lv_strip_night": dict(tp="2040.0 1280.0 11.0", time="23 0", wx=1),
    "sf_bridge":    dict(tp="-2670.0 1600.0 56.0", time="12 0", wx=1),
    "water_pier":   dict(tp="836.0 -2033.0 2.0", time="12 0", wx=1),
    "gym":          dict(tp="771.0 -0.2 1001.0", int=5, time="12 0", wx=1),
    "casino_4dragons": dict(tp="1962.0 1007.0 995.0", int=10, time="12 0", wx=1),
    "caligulas":    dict(tp="2233.0 1714.0 1012.0", int=1, time="12 0", wx=1),
    "burgershot":   dict(tp="363.0 -74.0 1002.0", int=10, time="12 0", wx=1),
    "ammunation":   dict(tp="285.0 -41.0 1002.0", int=1, time="12 0", wx=1),
    "drive_fast":   dict(tp=GROVE, time="12 0", wx=1, veh=411, keys=["W"], settle=7),
    "drive_fast_night": dict(tp=GROVE, time="1 0", wx=1, veh=411, keys=["W"], settle=7),
    "car_idle":     dict(tp=GROVE, time="12 0", wx=1, veh=477),
    "car_night":    dict(tp=GROVE, time="1 0", wx=1, veh=477),
    "burnout":      dict(tp=GROVE, time="12 0", wx=1, veh=477, keys=["W", "S", "Space"], settle=3),
    "heli":         dict(tp="1960.0 -2200.0 40.0", time="12 0", wx=1, veh=487),
    "plane":        dict(tp="1960.0 -2200.0 40.0", time="12 0", wx=1, veh=513),
    "explosions":   dict(tp=GROVE, time="12 0", wx=1, each=["native 020C 2490f -1672f 13f 4", "native 020C 2494f -1672f 13f 4"]),
    "fire":         dict(tp=GROVE, time="12 0", wx=1, run=["native 02CF 2490f -1668f 13f 3 3 $", "native 02CF 2486f -1668f 13f 3 3 $"]),
    "muzzle_ak":    dict(tp=GROVE, time="12 0", wx=1, weapon=(30, 9000), keys=["MouseRight", "MouseLeft"], settle=2),
    "sniper_scope": dict(tp=GROVE, time="12 0", wx=1, weapon=(34, 500), keys=["MouseRight"], settle=3),
    "pickups_marker": dict(tp=GROVE, time="12 0", wx=1, run=["native 0213 1240 3 2492f -1668f 13f $", "native 0213 1242 3 2494f -1664f 13f $",
                                                          "native 06D5 0 2496f -1668f 13f 2496f -1668f 15f 3.0f $"]),
    "ped_crowd":    dict(tp="1480.0 -1710.0 14.0", time="12 0", wx=1, peds=30),
    "docks_car":    dict(tp="1267.9 -2252.1 14.8", time="4 12", wx=1, veh=445, settle=8),
    "docks_long":   dict(tp="1267.9 -2252.1 14.8", time="4 12", wx=1, veh=445, settle=90),
    "pause_menu":   dict(tp=GROVE, time="12 0", wx=1, press="Escape", settle=3),
}


def scene_setup(cmd, s, extras=True, press=True):
    """Puts the game into scene `s` (a SCENES entry) through `cmd` (send one control command): keys up, clock, weather,
    teleport, then (extras) the weapon, the vehicle, peds, (extras) the `run` commands, (press) the key press, held keys,
    and waits the scene's settle time. Shared by ab_runtime.py and perf_check.py (perf_check: extras=False, press=False)."""
    for k in ("W", "S", "Space", "MouseLeft", "MouseRight"):
        cmd("key %s up" % k)
    cmd("trainer time %s freeze" % s["time"])
    cmd("trainer weather %d" % s["wx"])
    cmd("trainer tp %s %d" % (s["tp"], s.get("int", 0)))
    time.sleep(8)
    if extras and "weapon" in s:
        cmd("trainer weapon %d %d" % s["weapon"])
    if s.get("veh"):
        cmd("trainer veh %d drive" % s["veh"])
        time.sleep(4)
    for i in range(s.get("peds", 0)):
        cmd("trainer ped %d" % (7 + i % 20))
    for c in (s.get("run", []) if extras else []):
        cmd(c)
    if press and "press" in s:
        cmd("press %s 150" % s["press"])
    for k in s.get("keys", []):
        cmd("key %s down" % k)
    time.sleep(s.get("settle", 5))


def main():
    pos, kv = gamectl.split_argv(sys.argv[1:])
    exe_src, iso, data_src, out = pos[:4]
    port = int(pos[4]) if len(pos) > 4 else 47977
    ini = kv.pop("INI", None)  # a sa.ini to start with (the user's settings: view distance, density)
    names = kv.pop("SCENES", ",".join(SCENES)).split(",")
    secs = int(kv.pop("SECS", "8"))
    sample = int(kv.pop("SAMPLE", "0"))  # seconds of `sample <pid>` per scene (call tree per thread, work folder)
    g = gamectl.HiddenGame(exe_src, iso, data_src, port, keep=True, prefix="survey_", skip=("mods*", "recordings"), ini=ini,
                           start=False, stop="kill", quit_timeout=40.0, kept_note=None, timeout=40.0)
    g.env.update(gamectl.PERF_ENV, **gamectl.DRAW_STATS_ENV)
    g.env.update(PS2X_RHI_STATS="1", PS2X_PERF_LOG=g.work + "/perf.csv")
    g.env.update(kv)
    proc = g.start()
    work = g.work

    def cmd(c, t=40.0):
        if os.environ.get("SURVEY_TRACE"):
            print("%.1f > %s" % (time.time() % 1000, c), flush=True)
        return g.send(c, t)

    def perf():
        return gamectl.numbers(cmd("perf"))

    results = []
    with g:
        assert g.wait(240.0)
        g.skip_intro(key=os.environ.get("SURVEY_BOOTKEY", "Shift"), settle=12 + int(os.environ.get("SURVEY_PREWAIT", "0")))
        for pre in filter(None, os.environ.get("SURVEY_PRE", "").split(";")):  # control commands before the first scene
            cmd(pre)
        cmd("trainer god 1")
        cmd("timing cap 0")
        for name in names:
            s = SCENES[name]
            scene_setup(cmd, s)
            cmd("gsdraws reset")
            ps = []
            sp = subprocess.Popen(["sample", str(proc.pid), str(sample), "-file", "%s/%s.sample" % (work, name)],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) if sample else None
            for i in range(secs):
                for c in s.get("each", []):
                    cmd(c)
                ps.append(perf())
                time.sleep(1)
            gs = cmd("gsdraws")
            if sp:
                sp.wait()
            for k in s.get("keys", []):
                cmd("key %s up" % k)
            if "press" in s:
                cmd("press %s 150" % s["press"])

            def avg(k):
                v = [float(p[k]) for p in ps if k in p]
                return round(sum(v) / len(v), 2) if v else None

            keys = ("game_fps", "frame_ms", "game_ms", "render_ms", "worker_ms", "gs_ms", "wait_ms", "draws", "verts",
                    "vu1_programs", "gs_draws", "native_draws")
            r = {"scene": name, **{k: avg(k) for k in keys}, "ctx": cmd("ctx"), "gsdraws": gs.split(" ;; ")}
            if os.environ.get("SURVEY_MEM"):  # heap / streaming budget lines per scene (limits, drawdist)
                r["limits"], r["drawdist"] = cmd("limits")[:400], cmd("drawdist")
            for k in ps[0]:
                if k not in r and k.startswith("sa_"):
                    r[k] = avg(k)
            results.append(r)
            print("%-16s fps=%s game=%s worker=%s gs=%s draws=%s native=%s gsdraws=%s vu1=%s" % (
                name, r["game_fps"], r["game_ms"], r["worker_ms"], r["gs_ms"], r["draws"], r["native_draws"], r["gs_draws"], r["vu1_programs"]), flush=True)
            json.dump(results, open(out, "w"), indent=1)
    print("work", work)


if __name__ == "__main__":
    main()
