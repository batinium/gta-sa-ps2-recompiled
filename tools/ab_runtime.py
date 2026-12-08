#!/usr/bin/env python3
"""ABBA A/B of a runtime switch inside one hidden run, per scene (tools/native_survey.py scenes).

    python3 tools/ab_runtime.py EXE ISO DATA_DIR OUT_JSON PORT CMD_A CMD_B [SCENES=a,b] [ROUNDS=2] [SECS=8] [SETTLE=3] [K=V ...]

CMD_A / CMD_B are control commands (e.g. "untimed 0" / "untimed 1", "perfab all 0" / "perfab all 1"). Per scene the order
is A B B A repeated ROUNDS times; each leg settles SETTLE s, then SECS one-second `perf` readings are averaged. The result
lists per scene the mean game_fps / game_ms / worker_ms / gs_ms of each side and the machine's load average at the time,
so a noisy machine shows. One game start for all scenes: scene set-up as in native_survey.py."""
import json, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
from native_survey import SCENES, scene_setup


def main():
    pos, kv = gamectl.split_argv(sys.argv[1:], strict=True)
    exe_src, iso, data_src, out, port, cmd_a, cmd_b = pos[:7]
    port = int(port)
    names = kv.pop("SCENES", ",".join(SCENES)).split(",")
    rounds = int(kv.pop("ROUNDS", "2"))
    secs = int(kv.pop("SECS", "8"))
    settle = int(kv.pop("SETTLE", "3"))
    ini = kv.pop("INI", None)
    g = gamectl.HiddenGame(exe_src, iso, data_src, port, keep=True, prefix="ab_", skip=("mods*", "recordings"), ini=ini,
                           start=False, stop="kill", quit_timeout=40.0, kept_note=None, timeout=40.0)
    g.env.update(gamectl.PERF_ENV, PS2X_PERF_LOG=g.work + "/perf.csv")
    g.env.update(kv)
    g.start()
    cmd = g.send
    perf = g.perf

    keys = ("game_fps", "game_ms", "worker_ms", "gs_ms", "draws", "gs_draws")
    results = []
    with g:
        assert g.wait(240.0)
        g.skip_intro(key=os.environ.get("SURVEY_BOOTKEY", "Shift"), settle=12 + int(os.environ.get("SURVEY_PREWAIT", "0")))
        cmd("trainer god 1")
        cmd("timing cap 0")
        for name in names:
            s = SCENES[name]
            scene_setup(cmd, s, press=False)
            legs = {"A": [], "B": []}
            for r in range(rounds):
                for side in ("A", "B", "B", "A"):
                    cmd(cmd_a if side == "A" else cmd_b)
                    time.sleep(settle)
                    ps = []
                    for i in range(secs):
                        for c in s.get("each", []):
                            cmd(c)
                        ps.append(perf())
                        time.sleep(1)
                    load = os.getloadavg()[0]
                    legs[side].append({k: round(sum(float(p[k]) for p in ps if k in p) / max(1, len(ps)), 2) for k in keys} | {"load": round(load, 1)})
            for k in s.get("keys", []):
                cmd("key %s up" % k)

            def mean(side, k):
                v = [x[k] for x in legs[side]]
                return round(sum(v) / len(v), 2)
            res = {"scene": name, "A": {k: mean("A", k) for k in keys}, "B": {k: mean("B", k) for k in keys}, "legs": legs}
            results.append(res)
            print("%-16s A(%s) fps %6.1f game %5.2f worker %5.2f | B(%s) fps %6.1f game %5.2f worker %5.2f | load %.1f" % (
                name, cmd_a, res["A"]["game_fps"], res["A"]["game_ms"], res["A"]["worker_ms"], cmd_b, res["B"]["game_fps"],
                res["B"]["game_ms"], res["B"]["worker_ms"], os.getloadavg()[0]), flush=True)
            json.dump(results, open(out, "w"), indent=1)
    print("work", g.work)


if __name__ == "__main__":
    main()
