#!/usr/bin/env python3
"""Exercise the shared clock and camera without starting a game.

    python3 tools/port_motion_check.py
    python3 tools/port_motion_check.py --samples path/to/comparable-runs.json --tolerance 0.02

A game probe can save a JSON list of intervals on the same route with the
same inputs. Put the reference first. Use actual counts, excluding pauses.
Optional metrics (jump height, stopping distance, animation loops per game
second, etc.) must have the same names and units in every interval.

[{"label":"stock", "wall_s":2, "game_s":2, "distance":8, "updates":60, "presents":60},
 {"label":"120", "wall_s":3, "game_s":3, "distance":12, "updates":360, "presents":180}]

The tolerance is a fraction of the reference value. A zero reference requires
an exact zero. This compares behavior, with achieved rates reported separately.
"""
import argparse
import json
import math
from pathlib import Path
import subprocess

import headless
from gamectl import Checks


def motion_samples(rows, tolerance):
    """Return each interval's achieved rates and differences from the first."""
    if not math.isfinite(tolerance) or tolerance < 0 or tolerance >= 1:
        raise ValueError("tolerance must be a fraction between 0 (inclusive) and 1 (exclusive)")
    if not isinstance(rows, list) or len(rows) < 2:
        raise ValueError("provide a reference and at least one comparison interval")
    result = {}
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError("each interval must be an object")
        label = row.get("label")
        if not isinstance(label, str) or not label.strip() or label in result:
            raise ValueError("each interval needs a unique nonempty label")
        metrics = row.get("metrics", {})
        if not isinstance(metrics, dict):
            raise ValueError(f"{label} metrics must be an object")
        for key in ("updates", "presents"):
            if type(row.get(key)) is not int or row[key] <= 0:
                raise ValueError(f"{label} needs a positive integer {key} count")
        for value in [row.get(key) for key in ("game_s", "wall_s", "distance")] + list(metrics.values()):
            if type(value) not in (int, float) or not math.isfinite(value):
                raise ValueError(f"{label} needs finite durations, distance and metrics")
        wall, game = row["wall_s"], row["game_s"]
        if min(wall, game) <= 0 or row["distance"] < 0:
            raise ValueError(f"{label} needs positive durations and nonnegative distance")
        values = {"game/wall": game / wall, "speed": row["distance"] / game}
        values.update(("metric." + k, v) for k, v in metrics.items())
        updates, presents = row["updates"] / wall, row["presents"] / wall
        if not all(math.isfinite(x) for x in (updates, presents, *values.values())):
            raise ValueError(f"{label} produced a nonfinite rate")
        if not result:
            reference = values
        if values.keys() != reference.keys():
            raise ValueError(f"{label} has different metrics from the reference")
        drift = [k for k in values if abs(values[k] - reference[k]) > tolerance * abs(reference[k])]
        result[label] = (updates, presents, values, drift)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--samples", type=Path)
    parser.add_argument("--tolerance", type=float, default=0.02)
    args = parser.parse_args()
    check = Checks()
    if args.samples:
        try:
            runs = motion_samples(json.loads(args.samples.read_text(encoding="utf-8")), args.tolerance)
        except (OSError, ValueError, OverflowError) as exc:
            parser.error(str(exc))
        for name, (updates, presents, values, drift) in runs.items():
            print(f"{name}  {updates:.3f} updates/s  {presents:.3f} presents/s  " +
                  " ".join(f"{k}={v:.6g}" for k, v in values.items()))
            if drift:
                check(False, f"{name} differs from reference in " + ", ".join(drift))
    else:
        exe = headless.build_test("port_motion", ["tests/port_motion/check.cpp"],
                                  deps=["src/core/timing/*.h", "src/core/rw/view_window.h", "src/core/display/aspect.h"])
        subprocess.run([exe], check=True)
        first = dict(label="base", wall_s=1, game_s=1, distance=5, updates=60, presents=60, metrics={"jump": 2})
        second = dict(first, label="fast", wall_s=2, game_s=2, distance=10, updates=240, presents=120)
        third = dict(second, label="drift", game_s=3, metrics={"jump": 3})
        compared = motion_samples([first, second, third], .02)
        check(compared["fast"][:2] == (120, 60) and not compared["fast"][3], "independent update and presentation rates")
        check(compared["drift"][3] == ["game/wall", "speed", "metric.jump"], "clock, movement and event drift detected")
        for field, invalid in (("label", "base"), ("game_s", 0), ("distance", math.nan), ("updates", 0), ("metrics", {})):
            try:
                motion_samples([first, dict(second, **{field: invalid})], .02)
            except ValueError:
                continue
            check(False, f"invalid {field} accepted")
    raise SystemExit(bool(check.fails))
