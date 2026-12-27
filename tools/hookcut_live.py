#!/usr/bin/env python3
"""Hidden-run check: a hook that goes on after a game function finds that function finished (src/core/guest/whole_call.h).

    python3 tools/hookcut_live.py --exe build/sa --iso SA.iso --data EMPTY_DIR [--port 47970] [--minutes 4] [--natural] [--old] [--mods DIR]

Loads the test save and tours the three cities on foot and in a car. PS2X_HOOK_CUT_TEST=1 makes a checkpoint due at every such call, and
the control command `hookcalls` counts the calls that came back unfinished (cut) and those a wait left (waited). Pass: neither happened
at any place where checkpoints wait. (watch) places are only counted: long functions, or ones that can wait. --old: with the repair off
(PS2X_HOOK_WHOLE=0) calls must be cut. --natural: no forced checkpoints, what an ordinary run does. Exit 1 when it is not so."""
import re
import sys
import tempfile
import time
from argparse import ArgumentParser
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
from gamectl import HiddenGame  # noqa: E402

# a place, then what is driven there (0: on foot, shooting)
TOUR = [("Los Santos", "2488.5 -1666.0 13.3", 445), ("San Fierro", "-1990.0 300.0 35.0", 522), ("Las Venturas", "2040.0 1280.0 11.0", 411),
        ("Jefferson", "2232.0 -1159.0 26.0", 0), ("countryside", "-2150.0 -2400.0 31.0", 560), ("airport", "1960.0 -2200.0 14.0", 487)]
SITE = re.compile(r"\| (.+?)(\(watch\))? calls=(\d+) cut=(\d+) waited=(\d+) longest_us=([\d.]+)")


def tour(game, minutes):
    """the tour for so many minutes; the last answer of `hookcalls`"""
    for c in ("trainer god 1", "trainer weapon 28 9000", "timing cap 0"):
        game.send(c)
    end, stop = time.time() + minutes * 60, 0
    while time.time() < end:
        name, at, car = TOUR[stop % len(TOUR)]
        stop += 1
        for key in ("W", "D"):
            game.send(f"key {key} up")
        game.send(f"trainer tp {at} 0")
        time.sleep(6)
        if car:
            game.send(f"trainer veh {car} drive")
        game.send("key W down")
        for _ in range(6):
            game.send("press D 400")
            time.sleep(2)
        print(f"{name}: {game.send('perf')[:110]}", flush=True)
    game.send("key W up")
    print("texture arena: " + game.send("texarena"), flush=True)
    return game.send("hookcalls")


def main():
    ap = ArgumentParser(description=__doc__.splitlines()[0])
    for need in ("--exe", "--iso", "--data"):
        ap.add_argument(need, required=True)
    ap.add_argument("--port", type=int, default=47970)
    ap.add_argument("--minutes", type=float, default=4.0)
    ap.add_argument("--mods", help="a mods folder")
    ap.add_argument("--env", action="append", default=[], metavar="K=V")
    ap.add_argument("--old", action="store_true", help="repair off: calls must be cut")
    ap.add_argument("--natural", action="store_true", help="no forced checkpoints")
    ap.add_argument("--log", help="keep the game's log here")
    o = ap.parse_args()
    env = {"PS2X_CONTROL": "1", "PS2X_HOOK_TIME": "1", "PS2X_HOOK_WHOLE": "0" if o.old else "1", "PS2X_HOOK_CUT_TEST": "0" if o.natural else "1"}
    if o.mods:
        env["SA_MODS_DIR"] = str(Path(o.mods).resolve())
    env.update(kv.split("=", 1) for kv in o.env)
    with tempfile.TemporaryDirectory(prefix="hookcut_live_") as tmp:
        more = {"log": o.log} if o.log else {}
        game = HiddenGame(o.exe, o.iso, o.data, o.port, work=str(Path(tmp, "work")), env=env, save="outside", timeout=60, **more)
        try:
            game.boot(timeout=600)
            answer = tour(game, o.minutes)
        finally:
            game.stop()
    sites = [(n, bool(w), int(c), int(cut), int(left), float(us)) for n, w, c, cut, left, us in SITE.findall(answer)]
    for n, watch, calls, cut, left, us in sorted(sites, key=lambda s: (s[1], -s[2])):
        print(f"{'watch ' if watch else ''}{n}: {calls} calls, {cut} cut, {left} waited, longest {us:.1f} us")
    kept = [s for s in sites if not s[1]]
    calls, cut, left = (sum(s[k] for s in kept) for k in (2, 3, 4))
    good = calls > 0 and (cut > 0 if o.old else cut == 0 and left == 0)
    print(f"hookcut_live: {'ok' if good else 'FAILED'}: {calls} calls, {cut} cut, {left} left by a wait" + (" (repair off)" if o.old else ""))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
