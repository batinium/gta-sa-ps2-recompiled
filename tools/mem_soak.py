#!/usr/bin/env python3
"""Hidden memory soak test: does the game's memory plateau while the player keeps moving across the map?

    python3 tools/mem_soak.py --minutes 30 --model-memory-auto 1 --out /tmp/soak_on
    python3 tools/mem_soak.py --minutes 30 --model-memory-auto 0 --binary build/play_release/sa_play --out /tmp/soak_off

Boots the game hidden on a scratch copy of the data (mods, cache, recordings left out; the binary is copied and
ad-hoc signed, the deployed build and its sa.ini are never touched), then loops: teleport to the next of several far-apart
map points every --hop seconds, spawn a car and hold forward on every other hop. Every --fine seconds it reads `limits`
(heap free, streaming used / budget) and the process RSS (`ps`); every --sample seconds (default 60) it also reads `perf`
(game_fps, game_ms, worker_ms) and `drawdist` (model memory in use, target, headroom).

Output in --out: soak.csv (one row per --sample), fine.csv (one row per --fine), summary.json and summary.txt (start / end /
min / max / slope per minute for each column). Exit code 1 when the game died, or when the slope of RSS or of the streaming
total over the last half of the run is above --max-rss-slope / --max-stream-slope (MB per minute), or heap free ended
under --min-heap-free MB. Exit 0 otherwise. Hidden runs wait for a game slot (tools/slots.py); one game at a time."""
import argparse, csv, json, os, re, shutil, signal, subprocess, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
import sa_paths

# far-apart map points: Grove, Las Venturas strip, San Fierro bridge, countryside, desert, Los Santos downtown, Chilliad foot
POINTS = [
    ("grove", "2488.5 -1666.0 13.3"),
    ("lv_strip", "2040.0 1280.0 11.0"),
    ("sf_bridge", "-2670.0 1600.0 56.0"),
    ("downtown", "1480.0 -1710.0 14.0"),
    ("countryside", "-2150.0 -2400.0 31.0"),
    ("desert", "400.0 2500.0 16.5"),
    ("docks", "1267.9 -2252.1 14.8"),
    ("sf_city", "-1700.0 700.0 25.0"),
]
CARS = [411, 477, 445, 560]


def num(pattern, text, default=None):
    m = re.search(pattern, text)
    return float(m.group(1)) if m else default


rss_mb = gamectl.rss_mb              # process memory (tools/gamectl.py)
footprint_mb = gamectl.footprint_mb


def slope(xs, ys):
    """Least-squares slope of ys over xs (units of y per unit of x)."""
    pts = [(x, y) for x, y in zip(xs, ys) if y is not None]
    if len(pts) < 3:
        return 0.0
    mx = sum(p[0] for p in pts) / len(pts)
    my = sum(p[1] for p in pts) / len(pts)
    den = sum((p[0] - mx) ** 2 for p in pts)
    return sum((p[0] - mx) * (p[1] - my) for p in pts) / den if den else 0.0


def block_slope(ts, ys, width=5.0):
    """Slope of the per-block means (blocks of `width` minutes): a sawtooth of +-100 MB (streaming fills and empties as the
    player moves) must not look like growth, a staircase must."""
    blocks = {}
    for t, y in zip(ts, ys):
        blocks.setdefault(int(t // width), []).append((t, y))
    mt = [sum(p[0] for p in b) / len(b) for _, b in sorted(blocks.items())]
    my = [sum(p[1] for p in b) / len(b) for _, b in sorted(blocks.items())]
    return slope(mt, my) if len(mt) >= 3 else slope(ts, ys)


class Interrupted(Exception):
    """The soak itself was stopped (SIGINT / SIGTERM / SIGHUP), e.g. by the 10-minute limit of a foreground shell call."""


def exit_reason(log_path):
    """Why the game ended, from its log: who asked for the stop ([stop] lines), or the crash / unexpected-exit report."""
    try:
        lines = open(log_path, errors="replace").read().splitlines()
    except OSError:
        return ""
    keys = ("[stop]", "[crash]", "[exit]", "window close requested", "[diag]", "[guest-branch")
    hits = [l.strip()[:160] for l in lines if any(k in l for k in keys)]
    return " (log: %s)" % " | ".join(hits[-3:]) if hits else " (log has no [stop] / [crash] line: nothing asked the game to stop)"


def main():
    root = sa_paths.main_checkout()  # the main checkout (holds build/), also from a worktree
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--minutes", type=float, default=30.0)
    ap.add_argument("--model-memory-auto", type=int, choices=(0, 1), default=1, help="graphics.model_memory_auto for the run")
    ap.add_argument("--binary", default=os.path.join(root, "build/play_release/sa_play"))
    ap.add_argument("--iso", default=None, help="default: the iso= line of --ini")
    ap.add_argument("--data", default=os.path.join(root, "build/play_release/data"), help="copied to scratch, minus mods / recordings / backups")
    ap.add_argument("--ini", default=os.path.join(root, "build/play_release/sa.ini"), help="settings to start from (copied, never edited in place)")
    ap.add_argument("--out", default=None, help="output folder (default: a new temp folder)")
    ap.add_argument("--port", type=int, default=47983)
    ap.add_argument("--hop", type=float, default=45.0, help="seconds between teleports")
    ap.add_argument("--sample", type=float, default=60.0, help="seconds between full samples (CSV row, perf, drawdist)")
    ap.add_argument("--fine", type=float, default=10.0, help="seconds between cheap samples (heap, stream, RSS)")
    ap.add_argument("--max-rss-slope", type=float, default=5.0, help="MB per minute, slope of 5-minute block means over the last half of the run (RSS swings +-100 MB with the streaming)")
    ap.add_argument("--max-stream-slope", type=float, default=0.5, help="MB per minute, as --max-rss-slope")
    ap.add_argument("--min-heap-free", type=float, default=1.0, help="MB of game heap that must be free at the end")
    ap.add_argument("--boot-timeout", type=float, default=900.0, help="seconds to wait for the game (it queues for a slot)")
    ap.add_argument("--realistic-spawn", type=int, choices=(0, 1), default=0,
                    help="SA_REALISTIC_SPAWN for the run (default 0 = the game's own spawning; 1 = the default setting of the game: use it "
                         "for a soak of the shipped behaviour). Run long soaks in the background: a foreground shell "
                         "call is killed after 10 minutes, which ends the soak and the game like a quit")
    ap.add_argument("--env", action="append", default=[], metavar="K=V", help="extra environment for the game")
    a = ap.parse_args()

    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="soak_out_"))
    os.makedirs(out, exist_ok=True)
    iso = a.iso
    ini_lines = []
    if os.path.exists(a.ini):
        for line in open(a.ini).read().splitlines():
            k = line.split("=", 1)[0]
            if k == "iso" and not iso:
                iso = line.split("=", 1)[1]
            if k in ("graphics.model_memory_auto", "audio.volume") or k.startswith("window."):
                continue
            ini_lines.append(line)
    if not iso:
        sys.exit("error: no --iso and no iso= in --ini")
    ini_lines += ["graphics.model_memory_auto=%d" % a.model_memory_auto, "audio.volume=0"]
    env = dict(gamectl.PERF_ENV, SA_MODEL_MEM_AUTO=str(a.model_memory_auto), SA_REALISTIC_SPAWN=str(a.realistic_spawn))
    for kv in a.env:
        k, v = kv.split("=", 1)
        env[k] = v
    g = gamectl.HiddenGame(a.binary, iso, a.data, a.port, env=env, keep=True, prefix="soak_",
                           skip=("mods*", "recordings", "backups"), ini_lines=ini_lines, stop="kill", quit_timeout=10,
                           kept_note=None)
    work, data, proc = g.work, g.data, g.proc
    print("soak: work %s out %s model_memory_auto=%d pid %d" % (work, out, a.model_memory_auto, proc.pid), flush=True)

    def cmd(c, t=40.0):
        return gamectl.send(c, a.port, t)

    def perf():
        return gamectl.numbers(cmd("perf"))

    def fine():
        lim = cmd("limits")
        return {"heap_free_mb": num(r" free=([\d.]+)MB", lim), "heap_minfree_mb": num(r"minfree=([\d.]+)MB", lim),
                "heap_total_mb": num(r"heap=0x\w+-0x\w+ \(([\d.]+)MB\)", lim), "stream_used_mb": num(r"stream=([\d.]+)/", lim),
                "stream_budget_mb": num(r"stream=[\d.]+/([\d.]+)MB", lim), "rss_mb": rss_mb(proc.pid), "footprint_mb": footprint_mb(proc.pid)}

    def on_signal(signum, frame):
        raise Interrupted("signal %d" % signum)
    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, on_signal)

    fine_rows, rows = [], []
    died = None
    t0 = None
    try:
        if not g.wait(a.boot_timeout):
            died = "no answer from the game within %ds (see %s/game.log)" % (a.boot_timeout, work)
            raise RuntimeError(died)
        g.skip_intro()
        cmd("trainer god 1")
        cmd("timing cap 0")
        cmd("trainer time 12 0")  # clock runs: day / night streams different models
        cmd("limits reset")
        cmd("drawdist reset")
        t0 = time.time()
        end = t0 + a.minutes * 60
        next_hop = next_fine = next_sample = t0
        hop = 0
        driving = False
        while time.time() < end:
            now = time.time()
            if proc.poll() is not None:
                died = "game exited with code %s at %.1f min%s" % (proc.returncode, (now - t0) / 60, exit_reason(work + "/game.log"))
                break
            try:
                if now >= next_hop:
                    name, pos = POINTS[hop % len(POINTS)]
                    for k in ("W", "S", "Space"):
                        cmd("key %s up" % k)
                    cmd("trainer weather %d" % (8 if hop % 6 == 5 else 1))
                    cmd("trainer tp %s 0" % pos)
                    hop += 1
                    next_hop = now + a.hop
                    driving = False
                    print("%5.1f min  tp %s" % ((now - t0) / 60, name), flush=True)
                if not driving and now >= next_hop - a.hop + 8 and hop % 2 == 0:  # car on every other hop, after the area has loaded
                    cmd("trainer veh %d drive" % CARS[(hop // 2) % len(CARS)])
                    cmd("key W down")
                    driving = True
                if now >= next_fine:
                    f = fine()
                    f["t_min"] = round((now - t0) / 60, 3)
                    fine_rows.append(f)
                    next_fine = now + a.fine
                    if now >= next_sample:
                        p = perf()
                        dd = cmd("drawdist")
                        row = dict(f)
                        row.update({"fps": float(p.get("game_fps", 0)), "game_ms": float(p.get("game_ms", 0)), "worker_ms": float(p.get("worker_ms", 0)),
                                    "mem_used_mb": num(r" mem=([\d.]+)/", dd), "mem_max_mb": num(r" mem=[\d.]+/([\d.]+)/", dd),
                                    "mem_avail_mb": num(r" mem=[\d.]+/[\d.]+/([\d.]+)MB", dd), "target_mb": num(r"target=([\d.]+)MB", dd),
                                    "extra_mb": num(r"extra=(-?\d+)MB", dd), "capped": num(r"capped=(\d+)", dd), "heapfull": dd.split("heapfull=")[1].split()[0] if "heapfull=" in dd else ""})
                        rows.append(row)
                        next_sample = now + a.sample
                        print("%5.1f min  rss %.0f MB (footprint %.0f)  heap free %s  stream %s/%s  fps %.1f worker %.1f" % (
                            row["t_min"], row["rss_mb"] or -1, row["footprint_mb"] or -1, row["heap_free_mb"], row["stream_used_mb"], row["stream_budget_mb"], row["fps"], row["worker_ms"]), flush=True)
            except OSError as e:
                if proc.poll() is not None:
                    died = "game exited with code %s at %.1f min" % (proc.returncode, (time.time() - t0) / 60)
                    break
                print("control error (retrying once): %s" % e, flush=True)
                time.sleep(3)
                if not gamectl.available(a.port):
                    died = "game stopped answering at %.1f min" % ((time.time() - t0) / 60)
                    break
            time.sleep(0.5)
    except RuntimeError:
        pass
    except Interrupted as e:
        # NOT a game death: the game gets `quit` below, exits 0 and logs "Game thread returned" - the signature that was once read as
        # "the game ended at minute 9 after a teleport" (a foreground shell call that is killed after 10 minutes does exactly this)
        died = "the soak itself was interrupted (%s) at %.1f min: the game did not die, it was told to quit" % (e, (time.time() - (t0 or time.time())) / 60)
    finally:
        g.stop()
        shutil.rmtree(data, ignore_errors=True)  # the scratch data copy; the log stays

    # ---- outputs
    def dump(path, data_rows):
        if not data_rows:
            return
        keys = list(data_rows[0].keys())
        with open(path, "w", newline="") as fh:
            w = csv.DictWriter(fh, fieldnames=keys)
            w.writeheader()
            w.writerows(data_rows)

    dump(out + "/soak.csv", rows)
    dump(out + "/fine.csv", fine_rows)
    shutil.copy(work + "/game.log", out + "/game.log")
    cols = ["rss_mb", "footprint_mb", "heap_free_mb", "heap_minfree_mb", "stream_used_mb", "stream_budget_mb", "mem_used_mb", "mem_avail_mb", "target_mb", "fps", "game_ms", "worker_ms"]
    summary = {"minutes": a.minutes, "model_memory_auto": a.model_memory_auto, "binary": a.binary, "samples": len(rows), "died": died, "columns": {}}
    fine_cols = ("rss_mb", "footprint_mb", "heap_free_mb", "heap_minfree_mb", "stream_used_mb", "stream_budget_mb")
    for c in cols:
        src = fine_rows if c in fine_cols else rows
        if True:
            vals = [r.get(c) for r in src if r.get(c) is not None]
            if not vals:
                continue
            ts = [r["t_min"] for r in src if r.get(c) is not None]
            half = [(t, v) for t, v in zip(ts, vals) if t >= (ts[-1] - ts[0]) / 2 + ts[0]]
            summary["columns"][c] = {"start": vals[0], "end": vals[-1], "min": min(vals), "max": max(vals), "mean": round(sum(vals) / len(vals), 2),
                                     "slope_per_min": round(slope(ts, vals), 4), "slope_last_half_per_min": round(slope([h[0] for h in half], [h[1] for h in half]), 4),
                                     "block_slope_last_half_per_min": round(block_slope([h[0] for h in half], [h[1] for h in half]), 4)}
    # how often did the streaming total go down between two cheap samples (the question: does it free things up?)
    su = [r["stream_used_mb"] for r in fine_rows if r.get("stream_used_mb") is not None]
    drops = [round(x - y, 2) for x, y in zip(su, su[1:]) if x - y >= 0.25]
    summary["stream_drops"] = {"count": len(drops), "total_mb": round(sum(drops), 2), "largest_mb": max(drops) if drops else 0, "fine_samples": len(su)}
    fails = []
    if died:
        fails.append("game died: " + died)
    c = summary["columns"]
    # the footprint (macOS) is what counts; RSS also holds the mapped disc image's clean pages, which grow as sectors are read and are
    # given back under pressure. Without a footprint reading (other systems) RSS is the check.
    grow = "footprint_mb" if "footprint_mb" in c else "rss_mb"
    if grow in c and c[grow]["block_slope_last_half_per_min"] > a.max_rss_slope:
        fails.append("%s grows %.2f MB/min over the last half (limit %.2f)" % (grow, c[grow]["block_slope_last_half_per_min"], a.max_rss_slope))
    if "stream_used_mb" in c and c["stream_used_mb"]["block_slope_last_half_per_min"] > a.max_stream_slope:
        fails.append("streaming total grows %.2f MB/min over the last half (limit %.2f)" % (c["stream_used_mb"]["block_slope_last_half_per_min"], a.max_stream_slope))
    if "heap_free_mb" in c and c["heap_free_mb"]["end"] < a.min_heap_free:
        fails.append("heap free ended at %.2f MB (limit %.2f)" % (c["heap_free_mb"]["end"], a.min_heap_free))
    summary["failures"] = fails
    json.dump(summary, open(out + "/summary.json", "w"), indent=1)
    lines = ["soak %.0f min, model_memory_auto=%d, %d samples, binary %s" % (a.minutes, a.model_memory_auto, len(rows), a.binary),
             "%-18s %9s %9s %9s %9s %12s %14s %14s" % ("column", "start", "end", "min", "max", "slope/min", "2nd half", "2nd half blocks")]
    for k, v in c.items():
        lines.append("%-18s %9.2f %9.2f %9.2f %9.2f %12.3f %14.3f %14.3f" % (k, v["start"], v["end"], v["min"], v["max"], v["slope_per_min"], v["slope_last_half_per_min"], v["block_slope_last_half_per_min"]))
    sd = summary["stream_drops"]
    lines.append("streaming total dropped >= 0.25 MB between two %.0f s samples %d times (%.1f MB in all, largest %.1f MB)" % (a.fine, sd["count"], sd["total_mb"], sd["largest_mb"]))
    lines += ["FAIL: " + f for f in fails] or ["PASS"]
    open(out + "/summary.txt", "w").write("\n".join(lines) + "\n")
    print("\n".join(lines))
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
