#!/usr/bin/env python3
"""Fast forward in mission scenes (src/game/sa_sceneskip.cpp) in a hidden game: starts missions by number, gets over what the game skips
itself with Cross, and compares the scenes it cannot skip watched and run fast: how long each lasted, and where the mission, CJ, its people and
cars, the clock and the sound are when the player has the controls again.
python3 tools/scene_skip_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--missions 44,62,112] [--modes fast,watched] [--secs 90]
[--shots DIR] [--at "44:X,Y,Z"] (teleport there once the player has the controls, to reach the next scene; may be given more than once)
The number is the mission's scenePlace in main.scm (mission_start_check.py). The test save has none of the story behind it."""
import math
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import mission_start_check as ms  # noqa: E402

CONTROLS, CAMERA, FADE, CLOCK, HOURS, MINUTES = 0x700BAE, 0x6FE530, 0x66B1FC, 0x66BA14, 0x66B7AC, 0x66B7B0
PLAYER, POOLS, HEALTH, WEATHER = 0x7095D0, {"people": (0x66B918, 0x810, 0x4BC), "cars": (0x66B91C, 0xA80, 0x4AC)}, 0x580, 0x66BD34
FAIL_MISSION = 0x66B564


def sceneValue(g, at, form="<I"):
    return struct.unpack(form, ms.guest_bytes(g, at, struct.calcsize(form)))[0]


def scenePlace(g, entity):
    matrix = sceneValue(g, entity + 0x14)
    return struct.unpack("<3f", ms.guest_bytes(g, matrix + 0x30 if matrix else entity + 4, 12))


def made_by_script(g, kind):
    """where the mission's own people or cars stand"""
    pool, size, made = POOLS[kind]
    base, flags, count = struct.unpack("<3I", ms.guest_bytes(g, sceneValue(g, pool), 12))
    used = ms.guest_bytes(g, flags, count)
    me = sceneValue(g, PLAYER)
    return [scenePlace(g, base + i * size) for i in range(count) if not used[i] & 0x80 and base + i * size != me and sceneValue(g, base + i * size + made, "<B") == 2]


def end_state(g):
    script = next(((n, v[2] - v[1]) for n, v in ms.scripts(g).items() if v[3]), None)
    me = sceneValue(g, PLAYER)
    return {"script": script, "cj": scenePlace(g, me), "health": round(sceneValue(g, me + HEALTH, "<f")), "people": made_by_script(g, "people"), "cars": made_by_script(g, "cars"),
            "camera": sceneValue(g, CAMERA + 0x180 + 0x238 * sceneValue(g, CAMERA + 0x59, "<B"), "<h"), "clock": "%02d:%02d" % (sceneValue(g, HOURS, "<B"), sceneValue(g, MINUTES, "<B")),
            "weather": sceneValue(g, WEATHER), "muted": "muted=1" in g.send("focus"), "timing": gamectl.reply_fields(g.send("timing")).get("fixed_ms")}


def scene_kind(g):
    return gamectl.reply_fields(g.send("sceneskip"))


def playSceneMission(g, number, fast, a, targets):
    """(scenes [(scenePlace in the script, game s, real s)], end states)"""
    if not ms.start_mission(g, number):
        return None
    scenes, ends, began, pressed, free, ran_fast = [], [], None, False, None, False
    end = time.time() + a.secs
    while time.time() < end and g.proc.poll() is None:
        state = scene_kind(g)
        kind = state["kind"]
        ran_fast |= state.get("fast") == "1"
        busy = sceneValue(g, CONTROLS, "<H") or sceneValue(g, CAMERA + 0x3D, "<B")
        if kind == "skip":
            g.send("press Shift 150")
        if kind == "fast":
            if began is None:
                script = next((v[2] - v[1] for v in ms.scripts(g).values() if v[3]), 0)
                began, pressed = (script, sceneValue(g, CLOCK), time.time()), False
            elif fast and not pressed and time.time() - began[2] > 0.7:
                g.send("press Shift 150")
                pressed = True
                if a.shots:
                    time.sleep(0.5)
                    g.send("screenshot " + os.path.join(os.path.abspath(a.shots), "m%03d_during%d.png" % (number, len(scenes))))
        elif began:
            scenes.append((began[0], (sceneValue(g, CLOCK) - began[1]) / 1000.0, time.time() - began[2]))
            began = None
        free = None if busy or kind != "none" else free or time.time()
        if free and time.time() - free > 5:
            if not next((1 for v in ms.scripts(g).values() if v[3]), 0) or len(ends) >= len(targets) + 1:
                break
            ends.append(end_state(g))
            if a.shots:
                g.send("screenshot " + os.path.join(os.path.abspath(a.shots), "m%03d_%s%d.png" % (number, "fast" if fast else "watched", len(ends))))
            if len(ends) > len(targets):
                break
            g.send("trainer tp %s" % " ".join(targets[len(ends) - 1]))
            free, end = None, time.time() + a.secs
        time.sleep(0.1)
    return scenes, ends, ran_fast


def finishSceneMission(g):
    if any(v[3] for v in ms.scripts(g).values()):
        g.send("poke 0x%x 02" % FAIL_MISSION)
        time.sleep(4)
    if any(v[3] for v in ms.scripts(g).values()):
        ms.end_mission(g, 60)
        g.send("trainer god 1")


def sceneDifferences(one, two):
    """what a player would notice"""
    out = []
    for key in ("script", "camera", "muted", "timing", "health"):
        if one[key] != two[key]:
            out.append("%s %s / %s" % (key, one[key], two[key]))
    if math.dist(one["cj"], two["cj"]) > 3:
        out.append("CJ stands %.0f m away" % math.dist(one["cj"], two["cj"]))
    for key in ("people", "cars"):
        if len(one[key]) != len(two[key]):
            out.append("%d / %d %s" % (len(one[key]), len(two[key]), key))
        elif one[key]:
            far = max(min(math.dist(p, q) for q in two[key]) for p in one[key])
            if far > 5:
                out.append("one of the %s %.0f m away" % (key, far))
    return out


def main():
    p = gamectl.hidden_parser(__doc__, 49610, save="outside")
    p.add_argument("--missions", default="44,62,112")
    p.add_argument("--modes", default="fast,watched")
    p.add_argument("--secs", type=float, default=90)
    p.add_argument("--shots")
    p.add_argument("--at", action="append", default=[])
    a = p.parse_args()
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    targets = {}
    for t in a.at:
        n, _, xyz = t.partition(":")
        targets.setdefault(int(n), []).append(xyz.split(","))
    bad, incomplete = 0, False
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="sceneskip_", save=a.save) as g:
        g.boot()
        g.load_save()
        g.send("trainer god 1")
        for n in (int(x) for x in a.missions.split(",")):
            got = {}
            for mode in a.modes.split(","):
                g.send("trainer time 12 0")
                got[mode] = playSceneMission(g, n, mode == "fast", a, targets.get(n, []))
                incomplete |= got[mode] is None
                print("%3d %-7s" % (n, mode), "not started" if got[mode] is None else " ".join("[at %d: %.1f s of game in %.1f s]" % s for s in got[mode][0]) or "no such scene", flush=True)
                for e in (got[mode] or ((), ()))[1]:
                    print("      then", {k: [tuple(round(c) for c in q) for q in v] if k in ("people", "cars") else tuple(round(c, 1) for c in v) if k == "cj" else v for k, v in e.items()}, flush=True)
                finishSceneMission(g)
            if len(got) == 2 and all(got.values()):
                if not got.get("fast", (None, None, False))[2] or not all(v[0] and v[1] for v in got.values()) or len(got["fast"][1]) != len(got["watched"][1]):
                    print("%3d INCOMPLETE: fast scene or comparable end states missing" % n, flush=True)
                    incomplete = True
                for one, two in zip(*(v[1] for v in got.values())):
                    d = sceneDifferences(one, two)
                    print("%3d %s" % (n, "DIFFERENT: " + "; ".join(d) if d else "the same afterwards"), flush=True)
                    bad += bool(d)
        with open(g.log_path, errors="replace") as f:
            stops = [line.strip()[:200] for line in f if ms.STOP.search(line)]
    print("stops:", stops or "none")
    return 1 if bad or stops else 3 if incomplete else 0


if __name__ == "__main__":
    sys.exit(main())
