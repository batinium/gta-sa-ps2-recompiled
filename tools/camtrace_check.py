#!/usr/bin/env python3
"""Look for a shaking camera in a camera trace (SA_CAMTRACE=1, docs/REPORTING.md "Camera trace").

    python tools/camtrace_check.py camtrace-20261122-153000.csv [--min 0.01] [--runs 3]

A shake is the camera's height relative to the player (cam_z - ply_z), or its pitch (fwd_z), changing direction from one
frame to the next for at least --runs frames in a row, each move larger than --min (units; pitch: --min / 4). Prints the
frame rate and step, then each such stretch: frames, time, camera mode, mouse state, size and the steps in it.
"""
import argparse
import csv
import statistics
import sys


def stretches(rows, key, minimum, runs):
    out = []
    start = None
    count = 0
    prev = None
    for i in range(1, len(rows)):
        d = key(rows[i]) - key(rows[i - 1])
        if abs(d) < minimum:
            if count >= runs:
                out.append((start, i - 1))
            start, count, prev = None, 0, None
            continue
        if prev is not None and (d > 0) != (prev > 0):
            count += 1
            if start is None:
                start = i - 2
        else:
            if count >= runs:
                out.append((start, i - 1))
            start, count = None, 0
        prev = d
    if count >= runs:
        out.append((start, len(rows) - 1))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("trace")
    ap.add_argument("--min", type=float, default=0.01, help="smallest move counted (units; pitch: a quarter of it)")
    ap.add_argument("--runs", type=int, default=3, help="direction changes in a row that make a shake")
    a = ap.parse_args()
    with open(a.trace, newline="") as f:
        rows = [{k: float(v) for k, v in r.items()} for r in csv.DictReader(f)]
    if len(rows) < 3:
        sys.exit("too few frames")
    secs = (rows[-1]["host_ms"] - rows[0]["host_ms"]) / 1000.0
    steps = [r["step"] for r in rows]
    print("%d frames in %.1f s (%.1f fps), step %.3f avg, %.3f - %.3f" % (
        len(rows), secs, len(rows) / max(secs, 1e-6), statistics.mean(steps), min(steps), max(steps)))
    found = 0
    for name, key, minimum in (("height", lambda r: r["cam_z"] - r["ply_z"], a.min),
                               ("pitch", lambda r: r["fwd_z"], a.min / 4)):
        for s, e in stretches(rows, key, minimum, a.runs):
            found += 1
            part = rows[s:e + 1]
            vals = [key(r) for r in part]
            print("%s shake: frames %d-%d (%.0f ms at %.1f s), mode %s, mouse %s, size %.4f, step %.3f - %.3f" % (
                name, int(part[0]["frame"]), int(part[-1]["frame"]), part[-1]["host_ms"] - part[0]["host_ms"],
                part[0]["host_ms"] / 1000.0, sorted({int(r["mode"]) for r in part}), sorted({int(r["mouse"]) for r in part}),
                max(vals) - min(vals), min(r["step"] for r in part), max(r["step"] for r in part)))
    if not found:
        print("no shake found (moves of at least %.3f changing direction %d times in a row)" % (a.min, a.runs))


if __name__ == "__main__":
    main()
