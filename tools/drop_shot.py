#!/usr/bin/env python3
"""Hidden run: drive docks / airport legs; when gs_verts is above HEAVY (default 90000) take a picture, then `untimed drop NAME`,
a second picture and the perf numbers, then `untimed drop off`. What the dropped program drew is what differs.

    python3 tools/drop_shot.py EXE ISO DATA OUT_DIR PORT NAME [HEAVY=90000] [MINUTES=5] [INI=sa.ini] [K=V ...]"""
import os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
from soak import PLACES


def main():
    pos, kv = gamectl.split_argv(sys.argv[1:])
    exe_src, iso, data_src, outdir, port, name = pos[:6]
    port = int(port)
    heavy = float(kv.pop("HEAVY", "90000"))
    minutes = float(kv.pop("MINUTES", "5"))
    ini = kv.pop("INI", None)
    os.makedirs(outdir, exist_ok=True)
    env = dict(gamectl.PERF_ENV, **gamectl.DRAW_STATS_ENV)
    env.update(kv)
    g = gamectl.HiddenGame(exe_src, iso, data_src, port, env=env, keep=True, prefix="dropshot_", skip=("mods*", "recordings"),
                           ini=ini, stop="kill", quit_timeout=60.0, kept_note=None, timeout=60.0)
    cmd = g.send
    perf = g.perf
    shots = 0
    with g:
        assert g.wait(900.0)
        g.skip_intro()
        cmd("trainer god 1"); cmd("timing cap 0"); cmd("trainer time 4 12 freeze"); cmd("trainer weather 1")
        t0, last, li = time.time(), -1e9, 0
        places = [p for p in PLACES if p[0] in ("docks", "airport")]
        while time.time() - t0 < minutes * 60 and shots < 2:
            if time.time() - last > 45:
                cmd("key W up")
                cmd("trainer tp %s 0" % places[li % len(places)][1]); li += 1
                time.sleep(4); cmd("trainer veh 445 drive"); time.sleep(2); cmd("key W down")
                last = time.time()
            time.sleep(5)
            p = perf()
            v = float(p.get("gs_verts", 0))
            print("verts %.0f game %s worker %s" % (v, p.get("game_ms"), p.get("worker_ms")), flush=True)
            if v >= heavy:
                cmd("key W up"); time.sleep(1.5)  # hold the picture still
                n = shots
                cmd("screenshot %s/%s_%d_normal.png" % (os.path.abspath(outdir), name, n)); time.sleep(0.5)
                a = perf()
                cmd("untimed drop %s" % name); time.sleep(3)
                cmd("screenshot %s/%s_%d_dropped.png" % (os.path.abspath(outdir), name, n)); time.sleep(0.5)
                b = perf()
                cmd("untimed drop off")
                f = lambda p: "verts %s game %s worker %s gs %s gl %s host_fps %s" % tuple(p.get(k) for k in ("gs_verts", "game_ms", "worker_ms", "gs_ms", "gl_ms", "host_fps"))
                print("HEAVY shot %d: normal %s | dropped %s" % (n, f(a), f(b)), flush=True)
                shots += 1
                cmd("key W down"); time.sleep(8)
    print("work", g.work)


if __name__ == "__main__":
    main()
