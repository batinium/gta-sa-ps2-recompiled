#!/usr/bin/env python3
"""Hidden-run frame pacing audit: frame time distribution per game frame rate / V-sync / frame interpolation.

    python3 tools/pacing_audit.py EXE ISO DATA_DIR OUT_JSON [PORT] [CAPS=30,60,120,144,0] [VSYNC=0,1] [INTERP=0,1]
                                  [SECS=20] [TP="x y z"] [INI=sa.ini] [K=V ...]

One game start (hidden, own port, scratch copy of the data dir). For each combination the settings are switched over the
control channel (`timing cap`, `setting display.vsync`, `setting display.frame_interp`), the game settles 4 s, then
SECS seconds of the per-game-frame perf log (PS2X_PERF_LOG: t_s, frame_ms, host_ms, host_max_ms) are read: the interval
between game frames (t_s deltas) and the host's frame times, p50 / p95 / p99 / max and the count of frames above 1.5x the
target (1000 / cap ms; unlimited: 1.5x the median). Hidden runs have no display: V-sync is accepted but cannot change
the pacing there (the layer is not presented to a monitor); the numbers are the host-side cost of the game's own pacing."""
import csv, json, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(round(p / 100.0 * (len(v) - 1))))] if v else None


def main():
    pos, kv = gamectl.split_argv(sys.argv[1:])
    exe_src, iso, data_src, out = pos[:4]
    port = int(pos[4]) if len(pos) > 4 else 47981
    caps = [int(x) for x in kv.pop("CAPS", "30,60,120,144,0").split(",")]
    vsyncs = [int(x) for x in kv.pop("VSYNC", "0,1").split(",")]
    interps = [int(x) for x in kv.pop("INTERP", "0,1").split(",")]
    secs = int(kv.pop("SECS", "20"))
    tp = kv.pop("TP", "2488.5 -1666.0 13.3")
    ini = kv.pop("INI", None)
    g = gamectl.HiddenGame(exe_src, iso, data_src, port, keep=True, prefix="pacing_", skip=("mods*", "recordings"), ini=ini,
                           start=False, stop="kill", quit_timeout=40.0, kept_note=None, timeout=40.0)
    g.env.update(gamectl.PERF_ENV, PS2X_PERF_LOG=g.work + "/perf.csv")
    g.env.update(kv)
    g.start()
    work = g.work
    cmd = g.send

    results = []
    with g:
        assert g.wait(240.0)
        g.skip_intro(key=os.environ.get("SURVEY_BOOTKEY", "Shift"))
        cmd("trainer god 1")
        cmd("trainer time 12 0 freeze")
        cmd("trainer weather 1")
        cmd("trainer tp " + tp)
        time.sleep(8)
        combos = []
        for cap in caps:
            for vs in vsyncs:
                for ip in (interps if cap not in (30,) else [0]):
                    combos.append((cap, vs, ip))
        for cap, vs, ip in combos:
            cmd("setting display.vsync %d" % vs)
            cmd("setting display.frame_interp %d" % ip)
            cmd("timing cap %d" % cap)
            time.sleep(4)
            t0 = None
            # mark: the newest CSV time
            rows0 = [r for r in csv.DictReader(open(work + "/perf.csv")) if r.get("t_s")]
            t0 = float(rows0[-1]["t_s"]) if rows0 else 0.0
            time.sleep(secs)
            rows = [r for r in csv.DictReader(open(work + "/perf.csv"))
                    if r.get("t_s") and r.get("frame_ms") and r.get("host_max_ms") is not None and float(r["t_s"]) > t0]
            ts = [float(r["t_s"]) for r in rows]
            iv = [(b - a) * 1000.0 for a, b in zip(ts, ts[1:])]
            hostm = [float(r["host_max_ms"]) for r in rows if r.get("host_max_ms")]
            frm = [float(r["frame_ms"]) for r in rows]
            target = 1000.0 / cap if cap else (pct(iv, 50) or 0)
            res = {"cap": cap, "vsync": vs, "interp": ip, "rows": len(rows), "target_ms": round(target, 2),
                   "fps": round(1000.0 / (sum(iv) / len(iv)), 1) if iv else None,
                   "iv_p50": pct(iv, 50), "iv_p95": pct(iv, 95), "iv_p99": pct(iv, 99), "iv_max": max(iv) if iv else None,
                   "over_1_5x": sum(1 for x in iv if x > 1.5 * target), "over_2x": sum(1 for x in iv if x > 2 * target),
                   "frame_p50": pct(frm, 50), "frame_p99": pct(frm, 99), "host_max_p99": pct(hostm, 99), "host_max_max": max(hostm) if hostm else None,
                   "perf": cmd("perf")[:300]}
            for k in list(res):
                if isinstance(res[k], float):
                    res[k] = round(res[k], 2)
            results.append(res)
            print("cap=%-4d vsync=%d interp=%d n=%d fps=%s iv p50=%s p95=%s p99=%s max=%s >1.5x=%d >2x=%d" % (
                cap, vs, ip, len(rows), res["fps"], res["iv_p50"], res["iv_p95"], res["iv_p99"], res["iv_max"], res["over_1_5x"], res["over_2x"]), flush=True)
            json.dump(results, open(out, "w"), indent=1)
    print("work", work)


main()
