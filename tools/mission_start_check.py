#!/usr/bin/env python3
"""Starts missions by number in hidden games and looks for stops: each mission gets a new game from the test save, its opening scene
is skipped with Cross after a moment, then it runs on. Reported: a game that ended, a guest fault, a game thread that stopped.
python3 tools/mission_start_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--missions 73,66 | 11-134] [--jobs 3] [--secs 60]
The number is the mission's place in main.scm's list (11 Big Smoke, 12 Ryder, 73 Supply Lines). The save has none of the story
behind it, so a mission may behave oddly or fail at once: only a stop counts. `--watch` lets the scene play to its end unskipped.
The default is the missions that clear their cutscene twice (73 Supply Lines, 66 Mike Toreno): they stopped until 0.1.2 (issue #33).

Missions 36 (a lowrider, its handle in $8788) and 132 (a mountain bike, the course 1 to 3 in $7196) need what their launcher
script sets first. Started on foot they stop the game on a vehicle that does not exist: the test's fault, not the game's.

--gym N: instead, N times the call after Drive-Thru and the scene that shows the gym (public issue 53): CJ answers the phone, still holds
it when the picture goes black and the camera leaves for the gym. Each from another street of the gangs, with the PS2's 32 MB of game
memory (--ram): there the hands of the gang signs were made from models the game had already dropped. A model that is none
(`[sa-list]`) and a damaged heap count as a stop too.
"""
import os
import re
import struct
import sys
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

SCRIPT_SPACE, ACTIVE_SCRIPTS, ON_MISSION = 0x6B1FF0, 0x66B508, 1636
MAIN_SCRIPT_END = 190000
MAIN_SPACE = 200000  # the main script's room in the script space; the missions' shared block begins behind it
PLACE, WAKE, NEVER = 0x14, 0xCC, 0x7FFFFFFF  # of a running script: where it is, the game time it goes on at
STOP = re.compile(r"guest-branch:missing-target|guest fault|game thread stopped|no function for|Segmentation|unhandled", re.I)


def guest_bytes(g, address, size):
    return bytes.fromhex(g.send("peek 0x%x %d" % (address, size)).split()[1])


def scripts(g):
    """the running scripts: name -> (address, base, place, is a mission, stack depth)"""
    out, p = {}, struct.unpack("<I", guest_bytes(g, ACTIVE_SCRIPTS, 4))[0]
    while p and len(out) < 96:
        h = guest_bytes(g, p, 0xE0)
        base, place = struct.unpack_from("<II", h, 0x10)
        out[h[8:16].split(b"\0")[0].decode("latin1")] = (p, base, place, bool(h[0xDC]), struct.unpack_from("<H", h, 0x38)[0])
        p = struct.unpack_from("<I", h, 0)[0]
    return out


def free_place(g, size):
    """`size` bytes of the script space behind the main script, which the game never reads into nor runs. 0: none (a mod's main.scm)"""
    word = lambda at: struct.unpack("<I", guest_bytes(g, SCRIPT_SPACE + at, 4))[0]  # noqa: E731
    end = (word(word(word(3) + 3) + 8) + 15) & ~15  # the header's second part: the main script's size
    return SCRIPT_SPACE + end if 16 < end <= MAIN_SPACE - size else 0


def start_mission(g, number):
    """A waiting main script is sent through "start mission N, wait" for a moment, then goes on where it was. The two commands stand in
    unused memory and the script sleeps while it is moved. They were once written over its own code at the place read from outside,
    which 1 look in 400 finds in the middle of the script's turn: the next turn began 2 bytes before the new bytes and read them from
    the middle ("05 30" of the wait = command 3005), a wild jump at 0x55667C that only the tool could cause.
    False while another mission runs (give it 10 s to end): all missions share one block of memory, and a mission started over a
    living one leaves the old thread in the new one's code, the same wild jump, and again none a player can cause. CJ killed by a
    command inside a cutscene does NOT end the mission: it lives until the scene is over."""
    end = time.time() + 10
    while running := [n for n, v in scripts(g).items() if v[3]]:
        if time.time() > end:
            print("mission %d not started: mission %s still runs" % (number, running[0]), flush=True)
            return False
        time.sleep(0.25)
    code = struct.pack("<HBhHBh", 0x0417, 5, number, 0x0001, 5, 30000)
    place = free_place(g, len(code))
    if not place:
        print("mission %d not started: no free room behind the main script" % number, flush=True)
        return False

    def put(at, *words):
        g.send("poke 0x%x %s" % (at, struct.pack("<%dI" % len(words), *words).hex()))

    for script, _, at, mission, depth in scripts(g).values():
        if mission or depth or not 0 < at - SCRIPT_SPACE < MAIN_SCRIPT_END:
            continue
        wake = struct.unpack("<I", guest_bytes(g, script + WAKE, 4))[0]
        put(script + WAKE, NEVER)  # from here on it stands still
        now = guest_bytes(g, script, 0xE0)
        at, depth = struct.unpack_from("<I", now, PLACE)[0], struct.unpack_from("<H", now, 0x38)[0]
        if not depth and 0 < at - SCRIPT_SPACE < MAIN_SCRIPT_END:
            break
        put(script + WAKE, wake)  # it went into a subroutine meanwhile: another one
    else:
        return False
    g.send("poke 0x%x %s" % (place, code.hex()))
    put(script + PLACE, place)
    put(script + WAKE, 0)
    after, end = struct.pack("<I", place + len(code)), time.time() + 20
    while time.time() < end and guest_bytes(g, script + PLACE, 4) != after:
        time.sleep(0.05)
    put(script + WAKE, NEVER)
    started = guest_bytes(g, script + PLACE, 4) == after
    put(script + PLACE, at)
    put(script + WAKE, wake)
    return started


def end_mission(g, secs=90):
    """Ends the mission that runs as a player would: its scenes skipped, then CJ dies (god mode goes off and stays off). True when no
    mission runs and he is back on his feet."""
    end, dead = time.time() + secs, False
    g.send("trainer god 0")
    while any(v[3] for v in scripts(g).values()):
        if time.time() > end:
            return False
        g.send("press Shift 150")
        time.sleep(3.0)
        if not dead and time.time() > end - secs + 25:
            g.send("native 0223 1 0")
            dead = True
    if dead:
        time.sleep(15.0)  # WASTED, the hospital
    return True


GYM_SCRIPT, GYM_CALL, GYM_SCENE, GYM_END = "mob_la1", 183067, 183131, 183609  # main.scm: the calls to CJ's phone in Los Santos; the one about the gym, its scene
CALL_ANSWERED, L1, TRIANGLE = 5656, "0400", "1000"
GYM_STREETS = ((2495, -1668, 13.4), (2230, -1400, 24), (2070, -1600, 13.5), (2430, -1500, 24), (2780, -1390, 22), (1950, -1770, 13.5),
               (2300, -1650, 14.6), (2660, -1110, 69))
GYM_STOP = re.compile(STOP.pattern + r"|\[sa-list\]|which is no task|walk problems [1-9]|\[sa-heap\] CORRUPT", re.I)


def gym(a):
    """The gym's scene a.gym times; the number of faults."""
    why, played = "", 0
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="gym_", save="outside", env={"SA_RAM_MB": str(a.ram), "SA_LIMITS": "0", "SA_HEAPCHECK": "30"}) as g:
        try:
            g.boot()
            g.send("trainer god 1")
            for i in range(a.gym):
                g.send("trainer tp %g %g %g" % GYM_STREETS[i % len(GYM_STREETS)])
                time.sleep(14)  # the street fills, its people greet each other
                at = scripts(g)[GYM_SCRIPT][0]
                g.send("poke 0x%x %s" % (at + PLACE, struct.pack("<I", SCRIPT_SPACE + GYM_CALL).hex()))
                end, seen, pad = time.time() + 120, False, ""
                while True:
                    time.sleep(0.5)
                    place = struct.unpack("<I", guest_bytes(g, at + PLACE, 4))[0] - SCRIPT_SPACE
                    answered = guest_bytes(g, SCRIPT_SPACE + CALL_ANSWERED, 4) == b"\1\0\0\0"
                    seen = seen or GYM_SCENE < place < GYM_END
                    if seen and place < GYM_CALL:
                        break
                    if time.time() > end:
                        raise TimeoutError("the call or its scene stands at %d" % place)
                    # L1 takes the call; once CJ talks, Triangle ends it
                    pad = "0" if seen or pad not in ("", "0") else TRIANGLE if answered else L1
                    g.send("padhold " + pad)
                played += 1
        except (OSError, TimeoutError, KeyError, SystemExit) as e:
            why = "%r, exit code %s" % (e, g.proc.poll())
        with open(g.log_path, errors="replace") as f:
            hits = [line.strip() for line in f if GYM_STOP.search(line)]
    for line in [why] * bool(why) + hits[:8]:
        print("FAIL " + line[:300])
    print("gym scene: %d of %d played, %d faults in the log" % (played, a.gym, len(hits)))
    return bool(why) + len(hits)


def one(a, number, port):
    state = why = ""
    with gamectl.HiddenGame(a.exe, a.iso, a.data, port, prefix="mission_%d_" % number, save="outside") as g:
        try:
            g.boot()
            g.load_save()
            g.send("trainer god 1")
            if not start_mission(g, number):
                return number, "", "could not start it"
            begin, places = time.time(), []
            while time.time() - begin < a.secs:
                if g.proc.poll() is not None:
                    why = "the game ended, code %s" % g.proc.poll()
                    break
                now = [(n, v[2] - v[1]) for n, v in scripts(g).items() if v[3]]
                places += [p for p in now if p not in places]
                if not a.watch and 5 < time.time() - begin < a.secs * 0.6:
                    g.send("press Shift 150")
                time.sleep(1.5)
                if not now:
                    places.append(("ended", 0))
                    break
            state = "%s at %d (%d places seen)" % (places[-1] + (len(places),)) if places else "never ran"
            if a.shots and not why:
                g.send("screenshot " + os.path.join(os.path.abspath(a.shots), "mission_%03d.png" % number))
                time.sleep(1)
        except (OSError, TimeoutError, StopIteration, SystemExit) as e:
            why = why or "no answer: %r, exit code %s" % (e, g.proc.poll())
        with open(g.log_path, errors="replace") as f:
            hits = [line.strip() for line in f if STOP.search(line)]
        if hits:
            why = (why + " " + hits[0][:170]).strip()
    return number, state, why


def main():
    p = gamectl.hidden_parser(__doc__.split("\n")[0], 48400)
    p.add_argument("--missions", default="73,66")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--secs", type=float, default=60)
    p.add_argument("--watch", action="store_true")
    p.add_argument("--shots", help="folder for a picture of each mission")
    p.add_argument("--gym", type=int, metavar="N", help="the gym's scene after Drive-Thru N times instead")
    p.add_argument("--ram", type=int, default=32, help="--gym: MB of game memory")
    a = p.parse_args()
    if a.gym:
        return 1 if gym(a) else 0
    numbers = []
    for part in a.missions.split(","):
        lo, _, hi = part.partition("-")
        numbers += range(int(lo), int(hi or lo) + 1)
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    bad = 0
    with ThreadPoolExecutor(min(a.jobs, 8)) as pool:
        for number, state, why in pool.map(lambda kn: one(a, kn[1], a.port + 2 * kn[0]), enumerate(numbers)):
            bad += bool(why)
            print("%s mission %3d: %s%s" % ("FAIL" if why else "ok  ", number, state, "  " + why if why else ""), flush=True)
    print("mission starts: %d of %d without a stop" % (len(numbers) - bad, len(numbers)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
