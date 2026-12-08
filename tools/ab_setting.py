#!/usr/bin/env python3
"""Hidden-run ABBA of one runtime setting at fixed places: tp, stand still, then A B B A (setting values) with perf readings.

    python3 tools/ab_setting.py EXE ISO DATA OUT_JSON PORT KEY A B [PLACES=docks,airport] [ROUNDS=2] [INI=sa.ini] [K=V ...]
e.g. KEY=graphics.foliage_distance A=300 B=100. Prints per place and value: game_ms, worker_ms, gs_verts (means of 3 one-second readings)."""
import json, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
from soak import PLACES


def main():
    pos, kv = gamectl.split_argv(sys.argv[1:])
    exe_src, iso, data_src, out, port, key, va, vb = pos[:8]
    va, vb = va.replace("_", " "), vb.replace("_", " ")
    port = int(port)
    only = kv.pop("PLACES", "docks,airport").split(",")
    rounds = int(kv.pop("ROUNDS", "2"))
    ini = kv.pop("INI", None)
    env = dict(gamectl.PERF_ENV, **gamectl.DRAW_STATS_ENV)
    env.update(kv)
    g = gamectl.HiddenGame(exe_src, iso, data_src, port, env=env, keep=True, prefix="absetting_", skip=("mods*", "recordings"),
                           ini=ini, stop="kill", quit_timeout=60.0, kept_note=None, timeout=60.0)
    cmd = g.send
    res = []

    def read():
        v = []
        for _ in range(3):
            v.append(g.perf())
            time.sleep(1)
        f = lambda k: round(sum(float(x[k]) for x in v) / len(v), 2)
        return f("game_ms"), f("worker_ms"), f("gs_verts")

    with g:
        assert g.wait(900.0)
        g.skip_intro()
        cmd("trainer god 1"); cmd("timing cap 0"); cmd("trainer time 4 12 freeze"); cmd("trainer weather 1")
        for name, xyz in [p for p in PLACES if p[0] in only]:
            cmd("trainer tp %s 0" % xyz)
            time.sleep(4)
            cmd("trainer veh 445 drive")
            time.sleep(10)
            for r in range(rounds):
                for val in (va, vb, vb, va):
                    cmd(("trainer time %s freeze" % val) if key == "time" else "setting %s %s" % (key, val))  # KEY=time: A / B are 'H M' ("4 12" "12 0"), written with _ instead of the space
                    time.sleep(4)
                    g, w, v = read()
                    res.append({"place": name, "value": val, "game_ms": g, "worker_ms": w, "gs_verts": v})
                    print("%-9s %s=%-5s game=%s worker=%s verts=%s" % (name, key, val, g, w, v), flush=True)
        json.dump(res, open(out, "w"), indent=1)
    print("work", g.work)


if __name__ == "__main__":
    main()
