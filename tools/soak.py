#!/usr/bin/env python3
"""Hidden-run soak: a driving / teleport route across Los Santos east, a log line every INTERVAL s (perf, heap, streaming, draws).

    python3 tools/soak.py EXE ISO DATA_DIR OUT_JSONL [PORT] [MINUTES=12] [INTERVAL=15] [INI=sa.ini] [K=V ...]

K=V pairs are environment variables for the game (SA_RAM_MB=128 SA_MODEL_MEM=80). One game, hidden, own port. Each log line:
t, place, game_ms, worker_ms, gs_verts, gs_draws, heap free / largest / blocks, makespace, thrash, capped, lru, stream, the top
GS-path draw kinds (`gsdraws`, reset after each line) and the number of '[vu1] ... ran past one slice' lines so far."""
import json, os, re, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl

PLACES = [("docks", "1312.4 -2262.2 14.0"), ("ganton", "2495.0 -1670.0 13.5"), ("idlewood", "1980.0 -1700.0 15.5"),
          ("playa", "2780.0 -1920.0 13.5"), ("airport", "1700.0 -2250.0 13.5"), ("eastbeach", "2700.0 -1450.0 17.5"),
          ("downtown", "1480.0 -1710.0 14.0"), ("temple", "1100.0 -1230.0 15.5")]


def top(lines, n=6):
    """the GS-path draw kinds with the most vertices per frame: 'N draws M verts ...' lines"""
    rows = []
    for l in lines:
        m = re.match(r"\s*([\d.]+) draws\s+([\d.]+) verts\s+(.*)", l)
        if m:
            rows.append((float(m.group(2)), l.strip()[:160]))
    return [t for _, t in sorted(rows, reverse=True)[:n]]


def main():
    pos, kv = gamectl.split_argv(sys.argv[1:])
    exe_src, iso, data_src, out = pos[:4]
    port = int(pos[4]) if len(pos) > 4 else 47951
    minutes = float(kv.pop("MINUTES", "12"))
    interval = float(kv.pop("INTERVAL", "15"))
    ini = kv.pop("INI", None)
    leg = float(kv.pop("LEG", "30"))
    only = kv.pop("PLACES", "")
    places = [p for p in PLACES if not only or p[0] in only.split(",")]
    env = dict(gamectl.PERF_ENV, **gamectl.DRAW_STATS_ENV)
    env.update(kv)
    g = gamectl.HiddenGame(exe_src, iso, data_src, port, env=env, keep=True, prefix="soak_", skip=("mods*", "recordings"),
                           ini=ini, stop="kill", quit_timeout=60.0, kept_note=None, timeout=60.0)
    work = g.work
    cmd = g.send
    f = open(out, "w")
    with g:
        assert g.wait(900.0)
        g.skip_intro()
        cmd("trainer god 1")
        cmd("timing cap 0")
        cmd("trainer time 4 12 freeze")
        cmd("trainer weather 1")
        t0 = time.time()
        last_leg = -1e9
        li = 0
        place = "?"
        while time.time() - t0 < minutes * 60:
            now = time.time() - t0
            if now - last_leg >= leg:
                for k in ("W", "S", "Space"):
                    cmd("key %s up" % k)
                name, xyz = places[li % len(places)]
                li += 1
                place = name
                cmd("trainer tp %s 0" % xyz)
                time.sleep(4)
                cmd("trainer veh 445 drive")
                time.sleep(2)
                cmd("key W down")
                last_leg = time.time() - t0
            time.sleep(max(0.0, interval - 0.5))
            perf = g.perf()
            lim = cmd("limits")
            dd = cmd("drawdist")
            gs = cmd("gsdraws").replace("ok ", "", 1).split(" ;; ")
            cmd("gsdraws reset")
            g = lambda k, t: (re.search(k + r"=([^ ]+)", t) or [0, None])[1]
            try:
                slices = open(work + "/game.log", errors="ignore").read().count("ran past one slice")
            except Exception:
                slices = -1
            row = {"t": round(time.time() - t0), "place": place, "game_fps": perf.get("game_fps"), "game_ms": perf.get("game_ms"),
                   "worker_ms": perf.get("worker_ms"), "gs_ms": perf.get("gs_ms"), "gs_verts": perf.get("gs_verts"),
                   "gs_draws": perf.get("gs_draws"), "draws": perf.get("draws"), "heap_free": g("free", lim), "largest": g("largest", lim),
                   "blocks": g("blocks", lim), "stream": g("stream", lim), "makespace": g("makespace", dd), "thrash": g("thrash", dd),
                   "capped": g("capped", dd), "lru": g("lru", dd), "ptr_single": g("ptr_nodes_\\(single\\)", lim),
                   "slices": slices, "top": top(gs), "limits": lim[:700], "drawdist": dd[:500]}
            f.write(json.dumps(row) + "\n")
            f.flush()
            print("%4ds %-9s fps=%s game=%s worker=%s verts=%s free=%s mk=%s thr=%s cap=%s slices=%s" % (
                row["t"], place, row["game_fps"], row["game_ms"], row["worker_ms"], row["gs_verts"], row["heap_free"], row["makespace"],
                row["thrash"], row["capped"], slices), flush=True)
    print("work", work)


if __name__ == "__main__":
    main()
