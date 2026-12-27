#!/usr/bin/env python3
"""Cars in a slide: does one recorded pad leave them at the same place, heading and speed at every frame length?

    python3 tools/slide_check.py --exe build/sa --iso ISO --data EMPTY_DIR [--steps 33,33+11,16,7,4] [--courses ...] [--cars ...] [--part grip] [--out DIR]

A hidden game on the airstrip, without traffic: each vehicle starts with the course's speed and the pad acts by game time. Every run is made with the
repair (--part: a name of `timing phys`) and without it. <ms>+<later>: the pad that much later, which shows how much the course forgives. "pull away" also prints way and speed over time. Printed: metres driven,
degrees turned, the speed at the end, and how far from the first run it ends. Exit 1: with the repair a run ends farther from the first one than
without it by more than 3 m ("pull away": and 3 % of the way), or the repair acted in frames of 33 ms or more."""
import math
import os
import re
import struct
import sys
import time
from random import Random

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from checkpoint_drive_check import pad, word  # noqa: E402
from school_check import PED_VEHICLE, PLAYER_PED, TIMER_MS, guest_bytes, load  # noqa: E402

RUNWAY, DIRT = (200.0, 2502.3, 16.6), (60.0, 2430.0, 16.6)
VEHICLES, VEHICLE_SIZE = 0x66B91C, 0xA80  # kVehPoolPtr, kVehPoolStride
# name: (place, weather, m/s at the start, pad by game time, ms)
COURSES = {
    "handbrake turn": (RUNWAY, 1, 25, "0:4000:0,500:0:1,700:800:1,1900:0:0,2600:8000:0", 5000),
    "donut": (RUNWAY, 1, 8, "0:0:0,300:4800:1,2300:4000:1", 4500),
    "turn from reverse": (RUNWAY, 1, 0, "0:8000:0,2050:8000:1,3080:4000:-1,3650:4000:0,4930:8000:0", 5600),  # the schools' Spin and Go
    "full brake": (RUNWAY, 1, 30, "0:4000:0,500:8000:0", 5000),
    "brake in a bend": (RUNWAY, 1, 25, "0:4000:0,500:4000:0.7,1000:8000:0.7", 5000),
    "fast bend": (RUNWAY, 1, 25, "0:4000:0,500:4000:0.6", 5000),
    "slide in rain": (RUNWAY, 8, 20, "0:4000:0,500:0:1,700:800:1,1900:0:0,2600:8000:0", 5000),
    "pull away": ((400.0, 2502.3, 16.6), 1, 0, "0:0:0,500:4000:0", 10500),  # from standing, full gas for 10 s
    "slide on dirt": (DIRT, 1, 20, "0:4000:0,500:0:1,700:800:1,1900:0:0,2600:8000:0", 5000),
}
CARS = {"Infernus": 411, "Premier": 426, "Admiral": 445, "Club": 589, "Linerunner": 403, "NRG-500": 522, "Roadtrain": 515, "Patriot": 470}
TRAILER = 435  # a car's name + "+trailer": drawn by it


def driven_wheels(g, vehicle):
    """F, R or 4: the letter in the vehicle's handling data (drive, then petrol, diesel or electric)"""
    raw = guest_bytes(g, word(g, vehicle + 0x38C), 0xE0)
    return "/".join(sorted({raw[i:i + 1].decode() for i in range(len(raw) - 1) if raw[i] in b"FR4" and raw[i + 1] in b"PDE"})) or "?"


def slid(g):
    return int(g.send("timing phys").partition("slid=")[2].split()[0])


def script_command_answer(g, command):
    """what a script command gives back, as numbers"""
    answer = g.send("native " + command)
    if not answer.startswith("ok"):
        sys.exit("%s: %s" % (command, answer[:120]))
    return [float(v) for v in re.findall(r"-?\d+(?:\.\d+)?", re.sub(r"\(0x\w+\)", "", answer[2:]))]


def hitch(g, place):
    """the player's lorry at the place, a new trailer behind it, attached"""
    unhitch(g)
    cab, vehicle = script_command_answer(g, "03C0 1 $")[0], word(g, word(g, PLAYER_PED) + PED_VEHICLE)
    script_command_answer(g, "00AB %d %.1ff %.1ff %.1ff" % (cab, *place))
    script_command_answer(g, "0175 %d 90.0f" % cab)
    g.send("poke 0x%x %s" % (vehicle + 0x44, "00" * 24))
    script_command_answer(g, "0247 %d" % TRAILER)
    script_command_answer(g, "038B")
    time.sleep(1)
    hitch.last = script_command_answer(g, "00A5 %d %.1ff %.1ff %.1ff $" % (TRAILER, place[0] + 9, place[1], place[2] + 1))[0]
    script_command_answer(g, "0175 %d 90.0f" % hitch.last)
    time.sleep(1)
    script_command_answer(g, "0893 %d %d" % (hitch.last, cab))  # ATTACH_TRAILER_TO_CAB
    time.sleep(1)
    if not hitched(g):
        sys.exit("the trailer does not hang on the lorry")


def hitched(g):
    return "cond=1" in g.send("native 07AB %d %d" % (hitch.last, script_command_answer(g, "03C0 1 $")[0]))  # IS_TRAILER_ATTACHED_TO_CAB


def unhitch(g):
    """the trailer of the run before goes, before anything moves the lorry it hangs on"""
    if hitch.last and g.send("native 056E %d" % hitch.last).startswith("ok cond=1"):  # DOES_VEHICLE_EXIST
        script_command_answer(g, "07AC %d %d" % (hitch.last, script_command_answer(g, "03C0 1 $")[0]))  # DETACH_TRAILER_FROM_CAB
        script_command_answer(g, "00A6 %d" % hitch.last)
        time.sleep(0.3)


hitch.last = 0


def run_course(g, course, step, later, path, watch="", trailer=False):
    place, weather, speed, pad, last = COURSES[course]
    g.send("timing script")
    g.send("timing step 16")
    g.send("native 01B6 %d" % weather)
    vehicle = word(g, word(g, PLAYER_PED) + PED_VEHICLE)
    g.send("tuning repair")
    if trailer:
        hitch(g, place)
    for push in () if trailer else (0.0, speed / 50):  # first it settles on its springs, then it gets the speed
        g.send("poke 0x%x %s" % (word(g, vehicle + 0x14), struct.pack("<16f", 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, *place, 1).hex()))
        g.send("poke 0x%x %s" % (vehicle + 0x44, struct.pack("<6f", *[0.0] * 6).hex()))
        if not push:
            time.sleep(1.2)
            place = struct.unpack("<3f", guest_bytes(g, word(g, vehicle + 0x14) + 0x30, 12))
    g.send("timing cap %d" % round(3000 / step))  # at three times the speed
    g.send("timing step %d" % step)
    before = slid(g)
    g.send("timing script " + ",".join("%d:%s" % (int(p.split(":")[0]) + (later if i else 0), p.split(":", 1)[1] + ":0") for i, p in enumerate(pad.split(","))))
    g.send("poke 0x%x %s" % (vehicle + 0x44, struct.pack("<2f", -speed / 50, 0).hex()))
    g.send("timing trace 100000 m:10,m:14,m:28,v:58" + (watch and "," + watch))
    begin, waited = word(g, TIMER_MS), time.time()
    while word(g, TIMER_MS) - begin < last + 60 and time.time() - waited < 60:
        time.sleep(0.05)
    g.send("timing tracedump " + path)
    g.send("timing trace 0")
    g.send("timing script")
    rows = [r for r in load(path) if r["t"] <= last]
    way = sum(math.dist((a["x"], a["y"]), (b["x"], b["y"])) for a, b in zip(rows, rows[1:]))
    turned, nose = 0.0, [math.atan2(r["w1"], r["w0"]) for r in rows]
    for a, b in zip(nose, nose[1:]):
        turned += math.degrees((b - a + math.pi) % (2 * math.pi) - math.pi)
    a, b = rows[max(0, len(rows) - 1 - max(1, round(100 / step)))], rows[-1]
    end = math.dist((a["x"], a["y"]), (b["x"], b["y"])) * 1000 / max(b["t"] - a["t"], 1)
    if trailer:
        if not hitched(g):
            print("     no valid run: the trailer came off", flush=True)
        begun = math.dist((rows[0]["x"], rows[0]["y"]), COURSES[course][0][:2])
        if begun > 1:
            print("     no valid run: it began %.1f m from its place" % begun, flush=True)
    marks = []  # way and speed every second second
    for t in range(2000, last + 1, 2000):
        t += last % 1000
        near = min(rows, key=lambda r: abs(r["t"] - t))
        back = min(rows, key=lambda r: abs(r["t"] - t + 200))
        marks.append("%.1f/%.1f" % (math.dist((near["x"], near["y"]), (rows[0]["x"], rows[0]["y"])), math.dist((near["x"], near["y"]), (back["x"], back["y"])) * 1000 / max(near["t"] - back["t"], 1)))
    return {"marks": " ".join(marks), "way": way, "turned": turned, "speed": end, "at": (b["x"], b["y"]), "slid": slid(g) - before, "up": min(r["w2"] for r in rows)}


def traffic(g, minutes, on, part):
    """Other people's cars downtown, then the police after him while he drives: how many spin? (samples of moving vehicles, over 3.5 rad/s, fastest)"""
    g.send("timing phys %s %d" % (part, on))
    for command in ("native 01EB 1f", "native 03DE 1f", "trainer neverwanted 0", "trainer wanted 0", "trainer tp 1530 -1660 14", "trainer veh 445 drive"):
        g.send(command)
    time.sleep(4)
    rng, out, begin, chase, pad_until = Random(5), {"traffic": [0, 0, 0.0], "police": [0, 0, 0.0]}, time.time(), False, 0.0
    pool = word(g, VEHICLES)
    first, flags, size = struct.unpack("<3I", guest_bytes(g, pool, 12))
    before = slid(g)
    while (gone := time.time() - begin) < minutes * 60:
        if gone > minutes * 30 and not chase:
            chase = bool(g.send("trainer wanted 4"))
        if chase and time.time() > pad_until:
            pad_until = time.time() + 8
            g.send("timing trace 0")
            g.send("timing script " + pad(rng, "car"))
            g.send("timing trace 100000")
        used = guest_bytes(g, flags, size)
        for n in (n for n in range(size) if not used[n] & 0x80):
            speed = struct.unpack("<6f", guest_bytes(g, first + n * VEHICLE_SIZE + 0x44, 24))
            if math.hypot(*speed[:2]) * 50 < 1 or not all(map(math.isfinite, speed)):
                continue
            seen = out["police" if chase else "traffic"]
            seen[0], seen[1], seen[2] = seen[0] + 1, seen[1] + (abs(speed[5]) * 50 > 3.5), max(seen[2], abs(speed[5]) * 50)
    g.send("timing script")
    g.send("timing trace 0")
    for name, (moving, spins, fastest) in out.items():
        print("%s, %s: %d moving vehicles seen, %d turned faster than 3.5 rad/s (%.2f %%), fastest %.1f; wheels %d; %s" % (
            name, "repair" if on else "before", moving, spins, 100 * spins / max(moving, 1), fastest, slid(g) - before, g.send("trainer status")[:60]), flush=True)


def main():
    ap = gamectl.hidden_parser(__doc__, 47910, save="outside")
    ap.add_argument("--steps", default="33,33+11,16,7,4")
    ap.add_argument("--courses", default=",".join(COURSES), help="their names, - for a space")
    ap.add_argument("--cars", default=",".join(CARS), help="their names; Linerunner+trailer: with one")
    ap.add_argument("--part", default="grip")
    ap.add_argument("--after", action="store_true", help="only with the repair")
    ap.add_argument("--repeat", type=int, default=1, help="so often each: how far do equal runs differ? (the first name of --steps is the one compared with)")
    ap.add_argument("--watch", default="", help="more of the vehicle in the traces: v:680,... (control command `timing trace`)")
    ap.add_argument("--traffic", type=float, default=0, metavar="MINUTES", help="instead: other people's cars and a police chase, so long without and with it")
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    bad = 0
    with gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, env={"SA_TRAINER_DEBUG": "1"}, prefix="slide_", save=a.save) as g:
        g.boot()
        out = os.path.abspath(a.out or g.work)
        os.makedirs(out, exist_ok=True)
        print(g.save_state(), flush=True)
        g.send("trainer god 1")
        if a.traffic:
            g.send("timing step " + a.steps.split(",")[-1])
            for on in (0, 1):
                traffic(g, a.traffic, on, a.part)
            sys.exit(0)
        for command in ("trainer neverwanted 1", "native 01EB 0f", "native 03DE 0f"):  # no traffic, nobody
            g.send(command)
        for car in a.cars.split(","):
            g.send("timing step 16")
            g.send("trainer tp 210 2510 18")
            time.sleep(3)
            g.send("trainer veh %d drive" % CARS[car.partition("+")[0]])
            time.sleep(3)
            print("%s, drive %s" % (car, driven_wheels(g, word(g, word(g, PLAYER_PED) + PED_VEHICLE))), flush=True)
            for course in a.courses.replace("-", " ").split(","):
                first, off, runs = None, {}, 0
                for on in (1,) if a.after else (0, 1):
                    g.send("timing phys %s %d" % (a.part, on))
                    for name in a.steps.split(",") * a.repeat:
                        step, _, later = name.partition("+")
                        if on and later:
                            continue
                        r = run_course(g, course, int(step), int(later or 0), os.path.join(out, "%s_%s_%s_%d_%d.csv" % (car, course.replace(" ", "-"), name, on, runs)), a.watch, "+trailer" in car)
                        runs += 1
                        first = first or r
                        apart = math.dist(r["at"], first["at"])
                        wrong = on and (apart > off.get(name, 0) + (3 + 0.03 * r["way"] if course == "pull away" else 3) or int(step) >= 33 and r["slid"] > 0)
                        off.setdefault(name, apart)
                        bad += bool(wrong)
                        print("%s %-15s %-7s %-6s %5.1f m %6.0f deg %5.1f m/s, ends %4.1f m apart%s%s" % (
                            "FAIL" if wrong else "ok  ", course, "repair" if on else "before", name, r["way"], r["turned"], r["speed"], apart,
                            ", wheels %d" % r["slid"] if on else "", ", rolled over" if r["up"] < 0.3 else ""), flush=True)
                        if course == "pull away":
                            print("     m / m/s after 2, 4 .. s: " + r["marks"], flush=True)
    print("slides: %d faults" % bad)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
