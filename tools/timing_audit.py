#!/usr/bin/env python3
"""Hidden-run timing audit: world rates per GAME second at fixed frame steps (30 / 60 / 120 fps logic).

    python tools/timing_audit.py --port 47980 [--steps 34,17,8] [--seconds 24] [--probes clock,walk,peds,vehs] [--out audit.json]

Needs a running hidden game (PS2X_HIDDEN=1 PS2X_CONTROL=1 PS2X_CONTROL_PORT=<port>), the player on foot outdoors where the
traffic and pedestrians are (e.g. `trainer tp 2488.5 -1666.9 14`, Grove Street). For every step `timing step <ms>` fixes the
game time of each frame (unpaced), so the same code runs at 34 ms (the PS2's 30 fps), 17 ms (60) and 8 ms (120). A rate that
differs between steps is something the game counts in frames. Probes (each over --seconds game seconds):
- clock: game clock minutes per game second (CClock)
- walk:  the player holds W; distance per game second after the first 2 s
- peds / vehs: every used pool slot is sampled; for entities present in two samples about 3 game seconds apart the speed
  (straight-line distance / game time) is taken; the median and the 90th percentile of the moving ones, and how many
"""
import argparse
import json
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

GP = 0x0066B0F0
PED_POOL, VEH_POOL = GP + 0x828, GP + 0x82C


def cmd(port, text):
    return gamectl.send(text, port, timeout=70.0)


def peek(port, addr, n):
    r = cmd(port, "peek 0x%X %d" % (addr, n)).split()
    return bytes.fromhex(r[1]) if len(r) > 1 else b""


def u32(b, o=0):
    return struct.unpack_from("<I", b, o)[0] & 0x1FFFFFFF if len(b) >= o + 4 else 0


def timing(port):
    return gamectl.reply_fields(cmd(port, "timing"), 1)  # the key=value words after the "ok"


_last = {}


def game_ms(port):
    """CTimer ms; a game whose clock stands still for 10 s has hung (it does now and then at fixed steps): exit 3"""
    t = int(timing(port)["time_ms"])
    now = time.time()
    v = _last.get(port)
    if v is None or v[0] != t:
        _last[port] = (t, now)
    elif now - v[1] > 10.0:
        print("game hung (clock stands still)", file=sys.stderr)
        sys.exit(3)
    return t


def snapshot(port, pool_ptr):
    """{slot: (x, y, z)} of the used slots of a pool, plus the game time of the snapshot"""
    t = game_ms(port)
    pool = u32(peek(port, pool_ptr, 4))
    if not pool:
        return t, {}
    h = peek(port, pool, 12)
    objs, flags, n = u32(h, 0), u32(h, 4), struct.unpack_from("<i", h, 8)[0]
    if not (0 < n <= 512):
        return t, {}
    fl = peek(port, flags, n)
    esize = 0x810 if pool_ptr == PED_POOL else 0xA80
    out = {}
    for i in range(n):
        if fl[i] & 0x80:
            continue
        e = objs + i * esize
        mat = u32(peek(port, e + 0x14, 4))
        if not mat:
            continue
        p = peek(port, mat + 0x30, 12)
        if len(p) == 12:
            out[(i, fl[i] & 0x7F)] = struct.unpack("<3f", p)
    return t, out


def speeds(snaps, window_ms):
    res = []
    for i, (t0, a) in enumerate(snaps):
        for t1, b in snaps[i + 1:]:
            if t1 - t0 < window_ms:
                continue
            dt = (t1 - t0) / 1000.0
            for k, p in a.items():
                q = b.get(k)
                if q:
                    res.append(((p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2 + (p[2] - q[2]) ** 2) ** 0.5 / dt)
            break
    return res


def pct(v, p):
    v = sorted(v)
    return round(v[min(len(v) - 1, int(p / 100.0 * (len(v) - 1) + 0.5))], 3) if v else None


def clock_probe(port, seconds):
    def mins():
        c = timing(port).get("clock", "00:00:00").split(":")
        return int(c[0]) * 60 + int(c[1]) + int(c[2]) / 60.0, game_ms(port)
    m0, t0 = mins()
    while game_ms(port) - t0 < seconds * 1000:
        time.sleep(0.1)
    m1, t1 = mins()
    d = (m1 - m0) % 1440
    return {"game_min_per_game_s": round(d / ((t1 - t0) / 1000.0), 4)}


def walk_probe(port, seconds):
    cmd(port, "key W down")
    try:
        def pos():
            t = timing(port)
            return int(t["time_ms"]), [float(x) for x in t["pos"].split(",")]
        t_start = game_ms(port)
        while game_ms(port) - t_start < 2000:
            time.sleep(0.05)
        t0, p0 = pos()
        while game_ms(port) - t0 < seconds * 1000:
            time.sleep(0.1)
        t1, p1 = pos()
    finally:
        cmd(port, "key W up")
    d = sum((a - b) ** 2 for a, b in zip(p0, p1)) ** 0.5
    return {"units_per_game_s": round(d / ((t1 - t0) / 1000.0), 3)}


def pool_probe(port, ptr, seconds, window_s=3.0):
    snaps = []
    t_start = game_ms(port)
    while game_ms(port) - t_start < seconds * 1000:
        snaps.append(snapshot(port, ptr))
    v = speeds(snaps, window_s * 1000)
    moving = [s for s in v if s > 0.3]
    return {"entities": len(v), "moving": len(moving), "median": pct(moving, 50), "p90": pct(moving, 90),
            "mean": round(sum(moving) / len(moving), 3) if moving else None}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=gamectl.DEFAULT_PORT)
    ap.add_argument("--steps", default="34,17,8")
    ap.add_argument("--seconds", type=float, default=24.0)
    ap.add_argument("--probes", default="clock,walk,peds,vehs")
    ap.add_argument("--out")
    a = ap.parse_args()
    probes = a.probes.split(",")
    rows = []
    cmd(a.port, "timing cap 0")
    for step in [int(s) for s in a.steps.split(",")]:
        cmd(a.port, "timing step %d" % step)
        time.sleep(3)
        t_a = game_ms(a.port)
        time.sleep(3)
        if game_ms(a.port) == t_a:  # the game hangs now and then right after a step change: restart it and run again
            print("game hung after timing step %d" % step, file=sys.stderr)
            sys.exit(3)
        row = {"step_ms": step}
        if "clock" in probes:
            row["clock"] = clock_probe(a.port, a.seconds)
        if "walk" in probes:
            row["walk"] = walk_probe(a.port, a.seconds / 2)
        if "peds" in probes:
            row["peds"] = pool_probe(a.port, PED_POOL, a.seconds)
        if "vehs" in probes:
            row["vehs"] = pool_probe(a.port, VEH_POOL, a.seconds)
        print(json.dumps(row), flush=True)
        rows.append(row)
    cmd(a.port, "timing step 0")
    if a.out:
        with open(a.out, "w") as f:
            json.dump(rows, f, indent=1)


if __name__ == "__main__":
    main()
