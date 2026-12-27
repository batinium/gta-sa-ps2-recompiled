#!/usr/bin/env python3
"""Dancing and the lowrider contest at different frame caps, played by a scripted player that presses every beat at beat + a fixed offset
(src/game/sa_timing_rhythm.cpp, `timing rhythm bot`). Hidden game, scratch folder, a copy of the test save `outside`. Both games are started
by themselves with their own scripts (DANCE of script.img, LOWGAME of main.scm), without the missions around them.

    python3 tools/rhythm_check.py play --exe build/sa --iso SA.iso --data DIR --out FOLDER --steps STEP,STEP,...
    python3 tools/rhythm_check.py rates --game dance|hop ... --out FOLDER     every frame rate in one start of the game (RATES below)
    python3 tools/rhythm_check.py serve --minutes 60 ...    holds one game open; play and rates with --attach use it as often as needed
    python3 tools/rhythm_check.py table FOLDER              the tables and the verdict again from the csv files of a run
    python3 tools/rhythm_check.py --selftest                no game: missing, empty and wrong answers and files must never pass

A step: GAME@CAP[:SECONDS[:OFFSETS[:SWITCHES]]]. GAME dance or hop; CAP 30, 60, 120, 144, 0 (no cap) or caps with + between them (changed in
the middle, evenly spread); SECONDS after which the song is broken off (0 or left out: the whole song); OFFSETS in ms joined by / (left out:
0), or `sweep`; SWITCHES: off = every rhythm fix off, nobeat = only the beat times as the driver gives them, wav = the sound chip's output is written too, mouse or touch = the contest is played by
flicks, hand = in the contest a flick of the mouse and of a finger in every direction at the end, with SA_HOP_DRAG and without, box = the dance on an upright phone:
"Hold to quit" and the grey box behind it stay together (not with --attach), pull = a car is put
5 m away and pulled back at every rate, with the fix and without. The contest on the pad is played by the game's own bot; everything else from here,
after a first step that only listens to learn the song.

Times are the song's: a beat is the moment the chip reaches it, a press is counted where it really was. The verdict compares every frame rate with
30 in the same start: the middle of the best hits (8 ms), their width (15 ms), the song's length and a whole song's points (5 %). A rate the
computer did not reach is compared at the rate it had, and two different ones are needed. A step without an answer, without a file, with too few
beats or without one real reading of each kind is NOT MEASURED, and then the exit code is 1: nothing is ok that was not seen."""
import argparse
import collections
import csv
import glob
import json
import os
import re
import statistics
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cleo_asm  # noqa: E402
import gamectl  # noqa: E402

SPACE, PLACE, ROOM = 0x6B1FF0, 255000, 600  # ScriptSpace; near the end of the mission buffer (no mission runs); each step has its own place, as
# the script of the step before may still wait there; a wait of theirs that lasts 20 s ends the script
SWEEP = [x for k in range(0, 130, 10) for x in ((k, -k) if k else (0,))]
FIXES = (("timing rhythm beat", "beat"), ("timing rhythm hydraulics", "hydraulics"), ("timing scripts rhythm", "rhythm"))
# both take place on the old airfield in the desert: open ground and little to draw, so that high frame rates are reached
DANCE = """
03A4 'RDANCE'
08A9 35
038B
0006 @20 0
:wait
0001 100
000A @20 1
00D6 0
0019 @20 200
004D @+wait_on
004E
:wait_on
00D6 0
08AB 35
004D @+wait
0913 35 250.0 2500.0 -100.0 0.0 %(song)d -1 END
004E
"""
HOP = """
03A4 'RHOP'
0247 536
038B
0006 @20 0
:model
0001 100
000A @20 1
00D6 0
0019 @20 200
004D @+model_on
004E
:model_on
00D6 0
0248 536
004D @+model
01B4 $8 0
00A5 536 %(x)s %(y)s %(z)s @0
00A5 536 %(x2)s %(y)s %(z)s @1
07FF @0 1
07FF @1 1
036A $12 @0
015F 264.98 2500.63 18.6 0.0 0.0 0.0
0160 250.0 2500.0 17.0 2
0004 $4080 -1
0004 $4084 -1
0004 $4088 3
0952 %(song)d
0006 @20 0
:song
0001 100
000A @20 1
00D6 0
0019 @20 200
004D @+song_on
004E
:song_on
0953 @2
00D6 0
0039 @2 2
004D @+song
0954
0001 500
01B4 $8 1
0004 $4068 1
004F @+arrows END
004F @+game @0 @1 -1 END
:play
0001 0
00D6 0
0038 $4068 0
004D @+play
0955
0001 1500
02EB
0362 $12 %(x)s %(y2)s %(z)s
00A6 @0
00A6 @1
0249 536
016A 500 1
01B4 $8 1
004E
"""
ARROWS, GAME = 120249, 108477  # BDISPLY and LOWGAME in main.scm of the v1.03 disc
PADS = {"x": "250.0", "x2": "256.0", "y": "2500.0", "y2": "2506.0", "z": "-100.0"}


CAPS = (30, 60, 120, 144, 0)  # 0 = no cap
KINDS = {"dance": 1, "hop": 2}
# one start: the window at every rate, the same without the fixes at three of them, whole songs with a steady player at 30 and 120, a cap change
RATES = ["%d:55:sweep" % c for c in CAPS] + ["%d:55:sweep:off" % c for c in (30, 120, 0)] + ["30:0:0", "120:0:0", "30+120+60+144:48:0"]
# the contest also: how far a car is pulled back, a song by mouse and one by finger, a flick each way
HOP_RATES = ["30:12:0:pull", "0:50:0:mouse", "0:50:0:touch", "30:12:0:hand"]
MIN_BEATS = 20


def host_ns():
    """the game's clock (std::chrono::steady_clock): on a Mac it counts the time asleep too, which perf_counter does not"""
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC_RAW) if sys.platform == "darwin" else time.perf_counter_ns()


class NoAnswer(Exception):
    pass


BUTTON = {1: 0x4000, 2: 0x8000, 3: 0x1000, 4: 0x2000}  # the dance: cross, square, triangle, circle
DANCE_TOUCH = {1: "DANCE_CROSS", 2: "DANCE_SQUARE", 3: "DANCE_TRIANGLE", 4: "DANCE_CIRCLE"}  # layout contexts, not the on-foot buttons
PUSH = {9: (-1, 0), 10: (1, 0), 11: (1, -1), 12: (-1, 1), 13: (0, -1), 14: (0, 1), 15: (-1, -1), 16: (1, 1)}  # the contest: right stick
SEND_MS = 9.0  # from here to the pad


def beat_times(rows, kind, fixed=True):
    """{beat: (when the chip reaches it, ms of the host's clock; button)} as the driver gave it; the fix's shift is taken off again"""
    seen, button = collections.defaultdict(list), {}
    for r in rows:
        if r["kind"] == kind and r["button"]:
            frame = r["step"] * 0.6
            seen[r["index"]].append(r["service"] / 1e6 + r["time"] - (round((1 - frame) * 0.5 * 100 / 3) if fixed and frame < 0.999 else 0))
            button[r["index"]] = r["button"]
    return {i: (statistics.median(v), button[i]) for i, v in seen.items()}


class Player(threading.Thread):
    """presses at beat + offset from outside the game, for what the game's own bot does not play: the dance's buttons, a flick of the mouse and
    of a finger. The clock is host_ns. `song`: the beats of an earlier step of this start"""
    def __init__(self, g, song, kind, offsets, how, folder, fixed):
        super().__init__(daemon=True)
        self.g, self.song, self.kind, self.offsets, self.how, self.folder, self.fixed = g, song, kind, offsets, how, folder, fixed
        self.over, self.rows, self.error = False, [], None

    def anchor(self):
        path = os.path.join(self.folder, "anchor.tmp")
        ask(self.g, "timing rhythm dump " + path)
        now = beat_times(read_rows(path), self.kind, self.fixed)
        d = [now[i][0] - self.song[i][0] for i in sorted(now) if i in self.song][-5:]  # a hitch holds the song back: the latest count
        return statistics.median(d) if len(d) > 1 else None

    def press(self, button):
        if self.how == "pad":
            ask(self.g, "padhold %x" % BUTTON[button])
            at = host_ns()
            time.sleep(0.075)
            ask(self.g, "padhold 0")
            return at
        if self.how == "touch" and self.kind == KINDS["dance"]:
            target = "@" + DANCE_TOUCH[button]
            ask(self.g, "touch down 1 " + target)
            at = host_ns()
            time.sleep(0.075)
            ask(self.g, "touch up 1 " + target)
            return at
        x, y = PUSH[button]
        if self.how == "mouse":
            ask(self.g, "mouse rate %d %d 60" % (x * 10000, y * 10000))
            return host_ns()
        ask(self.g, "touch down 1 0.7 0.4")
        at = host_ns()
        for i in range(1, 7):
            ask(self.g, "touch move 1 %.4f %.4f" % (0.7 + 0.03 * i * x, 0.4 + 0.05 * i * y))
            time.sleep(0.008)
        ask(self.g, "touch up 1 %.4f %.4f" % (0.7 + 0.18 * x, 0.4 + 0.30 * y))
        return at

    def run(self):
        try:
            base = None
            while base is None and not self.over:
                time.sleep(0.3)
                if number_in(ask(self.g, "timing rhythm"), "rows") > 60:
                    base = self.anchor()
            played = 0
            for i in sorted(self.song):
                if self.song[i][1] not in (BUTTON if self.kind == 1 else PUSH):  # the script's own marks (33 at the end of the dance)
                    continue
                offset = self.offsets[max(i, 0) % len(self.offsets)]
                if base + self.song[i][0] + offset - SEND_MS - host_ns() / 1e6 < 20:
                    continue
                if played in (4, 20, 50):  # a hitch moves the song against the host's clock
                    base = self.anchor() or base
                played += 1
                beat = base + self.song[i][0]
                while host_ns() / 1e6 < beat + offset - SEND_MS:
                    if self.over:
                        return
                    if host_ns() / 1e6 < beat + offset - SEND_MS - 3:
                        time.sleep(0.001)
                at = self.press(self.song[i][1])
                self.rows.append((at, i, offset, self.song[i][1], (at / 1e6 - beat) * 1000))
        except (NoAnswer, OSError, ValueError, KeyError, TypeError) as e:
            self.error = e

    def write(self, path):
        with open(path, "a") as f:
            for r in self.rows:
                f.write("%d,0,0,0,10,%d,%d,%d,0,0,0,%d,0,0,0,0\n" % r)


class Stuck(NoAnswer):
    """the last game did not end: nothing that follows in this start would be worth anything"""


def ask(g, line, timeout=None):
    """the game's answer, which must say ok; no answer, an empty one and an error stop the step"""
    try:
        r = g.send(line) if timeout is None else g.send(line, timeout)
    except OSError as e:
        raise NoAnswer("%s -> no answer (%s)" % (line[:60], e))
    if not isinstance(r, str) or not r.startswith("ok"):
        raise NoAnswer("%s -> %r" % (line[:60], r))
    return r


def number_in(reply, name):
    for word in reply.split():
        if word.startswith(name + "=") and word[len(name) + 1:].lstrip("-").isdigit():
            return int(word[len(name) + 1:])
    raise NoAnswer("no %s= in %r" % (name, reply))


def set_cap(g, cap):
    got = number_in(ask(g, "timing cap %d" % cap), "cap")
    if got != cap:
        raise NoAnswer("asked for cap %d, the game has %d" % (cap, got))


def peek_int(g, address):
    r = ask(g, "peek 0x%X 4" % address).split()
    if len(r) != 2 or len(r[1]) != 8:
        raise NoAnswer("peek -> %r" % (r,))
    return int.from_bytes(bytes.fromhex(r[1]), "little", signed=True)


def bytecode(text, place=PLACE):
    text = text.replace("@+arrows", "%d" % ARROWS).replace("@+game", "%d" % GAME)
    return cleo_asm.assemble(text, base=place)


def start_script(g, text, place):
    code = bytecode(text, place)
    if len(code) > ROOM:
        raise NoAnswer("the test script is too long")
    for i in range(0, len(code), 200):
        ask(g, "poke 0x%X %s" % (SPACE + place + i, code[i:i + 200].hex()))
    time.sleep(PAUSE)  # written at the next frame
    got = ask(g, "peek 0x%X %d" % (SPACE + place, len(code))).split()[-1]
    if got != code.hex():
        raise NoAnswer("the test script is not in the game's memory")
    ask(g, "timing rhythm start %d" % place)


PAUSE = 0.5


WAYS = {"up": (0, -1), "down": (0, 1), "left": (-1, 0), "right": (1, 0), "up right": (1, -1), "up left": (-1, -1), "down right": (1, 1), "down left": (-1, 1)}


def stick_seen(g, wait, clock):
    """the furthest the contest's own variables saw the right stick within 0.35 s"""
    best, end = (0, 0), clock() + 0.35
    while clock() < end:
        r = ask(g, "peek 0x%X 16" % (SPACE + 68)).split()
        if len(r) != 2 or len(r[1]) != 32:
            raise NoAnswer("peek -> %r" % (r,))
        x, y = (int.from_bytes(bytes.fromhex(r[1][i:i + 8]), "little", signed=True) for i in (16, 24))
        best = max(best, (x, y), key=lambda v: v[0] ** 2 + v[1] ** 2)
        wait(0.01)
    return best


def flicks(g, wait, clock):
    """mouse and finger, eight ways each, with the fix and without it: [how, fix, way, x, y seen by the contest, when]"""
    seen = []
    for how in ("mouse", "touch"):
        if how == "touch":
            ask(g, "touch on")
            wait(0.5)
        for fix in (1, 0):
            ask(g, "timing rhythm drag %d" % fix)
            for way, (x, y) in WAYS.items():
                if number_in(ask(g, "timing rhythm"), "hopping") != fix:
                    raise NoAnswer("the contest does not read the stick any more")
                t0 = number_in(ask(g, "mouse rate %d %d %d" % ((x * 10000, y * 10000, 60) if how == "mouse" else (0, 0, 0))), "t0")
                if how == "touch":
                    ask(g, "touch down 1 0.7 0.4")
                    for i in range(1, 7):
                        ask(g, "touch move 1 %.4f %.4f" % (0.7 + 0.03 * i * x, 0.4 + 0.05 * i * y))
                        wait(0.01)
                at = stick_seen(g, wait, clock)
                if how == "touch":
                    ask(g, "touch up 1 %.4f %.4f" % (0.7 + 0.18 * x, 0.4 + 0.30 * y))
                seen.append([how, fix, way, at[0], at[1], t0])
                wait(0.4)
    ask(g, "timing rhythm drag 1")
    ask(g, "touch auto")
    return seen


def right_way(x, y, way):
    """did the contest see the push, far enough (half way) and on the right side"""
    wx, wy = WAYS[way]
    side = lambda v: 0 if abs(v) < 0.27 * max(abs(x), abs(y)) else (1 if v > 0 else -1)  # noqa: E731  (15 degrees, as the contest has it)
    return x * x + y * y > 64 * 64 and (side(x), side(y)) == (wx, wy)


def play_step(g, text, number, out, songs, wait=time.sleep, clock=time.time):
    """plays one step and writes its csv; raises NoAnswer when the game does not answer as it should"""
    parts = (text + ":::").split(":")
    game, caps = parts[0].split("@")
    caps = [int(c) for c in caps.split("+")]
    seconds = float(parts[1] or 0)
    offsets = ",".join(str(o) for o in SWEEP) if parts[2] == "sweep" else (parts[2] or "0").replace("/", ",")
    fixes = 0 if "off" in parts[3] else 1
    beat = fixes if "nobeat" not in parts[3] else 0
    hand = "hand" in parts[3] and game == "hop"
    how = "mouse" if "mouse" in parts[3] else "touch" if "touch" in parts[3] else "pad"
    own = game == "hop" and how == "pad"  # the game's own bot plays the contest on the pad
    kind = "listen" if "listen" in parts[3] else ("sweep" if parts[2] == "sweep" else "steady") + ("" if how == "pad" else "_" + how) + ("_off" if not fixes else "" if beat else "_nobeat") + ("" if seconds else "_whole")
    name = os.path.abspath(os.path.join(out, "%02d_%s_%s_%s" % (number, game, "+".join(map(str, caps)), kind)))
    print("== %s" % text, flush=True)
    for command, name_ in FIXES:
        on = beat if name_ == "beat" else fixes
        if number_in(ask(g, "%s %d" % (command, on)), name_) != on:
            raise NoAnswer("`%s %d` had no effect" % (command, on))
    set_cap(g, caps[0])
    wait(3)
    ask(g, "timing rhythm log 390000")
    ask(g, "timing rhythm bot " + (offsets if own else "off"))
    player = None
    if how == "touch":
        ask(g, "touch on")
    if "wav" in parts[3]:
        ask(g, "audio dump " + name + ".wav")
    before = number_in(ask(g, "timing scripts"), "pulls")
    t0 = clock()
    start_script(g, DANCE % {"song": 2} if game == "dance" else HOP % dict(PADS, song=0), PLACE + number * ROOM)
    if not own and songs.get(game):
        player = g.player(songs[game], KINDS[game], [int(o) for o in offsets.split(",")], how, out, beat)
        player.start()
    try:
        if "box" in parts[3]:
            box_with_text(g, wait, name + ".png")
        watch_song(g, name, seconds, caps, wait, clock, t0)
    finally:
        if player:
            player.over = True
            player.join(10)
    if player and player.error:
        raise NoAnswer("the player stopped: %s" % player.error)
    if how == "touch":
        ask(g, "touch auto")
    ask(g, "timing rhythm bot off")
    extra = {"cap": caps[-1], "fixes": fixes, "fps": fps_of(ask(g, "perf")), "flicks": [], "pulls": []}
    if seconds and game == "hop":
        wait(4)  # nobody touches the stick: the raised car sinks back
        if hand:
            extra["flicks"] = flicks(g, wait, clock)
        if "pull" in parts[3]:
            extra["pulls"] = pulled(g, wait, clock)
    print("score %d, %s" % (peek_int(g, SPACE + (21180 if game == "dance" else 4072)), ask(g, "timing rhythm")), flush=True)
    print(ask(g, "timing scripts"), flush=True)
    if number_in(ask(g, "timing rhythm dump " + name + ".csv"), "rows") < 60:
        raise NoAnswer("hardly any rows were written")
    if player:
        player.write(name + ".csv")
    song = beat_times(read_rows(name + ".csv"), KINDS[game], beat)
    if len(song) > len(songs.get(game, ())):
        songs[game] = song
    with open(name + ".json", "w") as f:
        json.dump(extra, f)
    ask(g, "timing rhythm log 0")
    if "wav" in parts[3]:
        ask(g, "audio dump stop")
    end_song(g, game, seconds, wait)


def end_song(g, game, broken_off, wait):
    """until the dance or contest is over: a second one over it is no case of the game (its texts then ran out of their list, stopped)"""
    if broken_off:  # break the song off: the dance has a variable for it, the contest a button
        if game == "dance":
            ask(g, "poke 0x%X 01000000" % (SPACE + 21188))
        else:
            ask(g, "padhold 1000")
            wait(0.6)
            ask(g, "padhold 0")
    quiet = 0
    for _ in range(60):  # over: no script reads a beat and the player sits in no car
        wait(1)
        n = number_in(ask(g, "timing rhythm log 390000"), "rows")
        wait(0.5)
        quiet = quiet + 1 if n == 0 and number_in(ask(g, "timing rhythm"), "rows") == 0 else 0
        if quiet == 3:
            ask(g, "timing rhythm log 0")
            wait(3)
            return
    raise Stuck("the game did not end")


def watch_song(g, name, seconds, caps, wait, clock, t0):
    """until the seconds are over or the song is"""
    last, still, begun, cap, shot = -1, 0, None, 0, False
    while True:
        wait(1.0)
        if clock() - t0 > 420:
            raise NoAnswer("the song did not end in 7 minutes")
        n = number_in(ask(g, "timing rhythm"), "rows")
        if n >= 390000:
            raise NoAnswer("more rows than the game keeps")
        if begun is None:
            if n > 60:
                begun = clock()
            elif clock() - t0 > 60:
                raise NoAnswer("no beat was read within 60 s")
            continue
        t = clock() - begun
        if not shot and t > 14:
            shot = True
            ask(g, "screenshot " + name + ".png", 60)
        if seconds and cap + 1 < len(caps) and t > seconds * (cap + 1) / len(caps):
            cap += 1
            set_cap(g, caps[cap])
        still = still + 1 if n == last else 0
        if still >= 3:
            if seconds and t < seconds:
                raise NoAnswer("the song stopped after %.0f of %.0f s" % (t, seconds))
            break
        if seconds and t >= seconds:
            break
        last = n


def car_y(g):
    word = [w for w in ask(g, "timing").split() if w.startswith("pos=")]
    try:
        return float(word[0][4:].split(",")[1])
    except (IndexError, ValueError):
        raise NoAnswer("no pos= in the answer to `timing`")


def pulled(g, wait, clock):
    """the contest pulls a car back that is more than 3 m from its place, by a push in every frame: put 5 m away, with the fix and without:
    [cap, fix, fps, pushes scaled, s until within 3 m (None: never), furthest beyond the place in m]"""
    seen = []
    car = ask(g, "native 03C0 %d $" % peek_int(g, SPACE + 12)).split()[1].split("(")[0]
    if not car.isdigit():
        raise NoAnswer("no car: %r" % car)
    x, y = float(PADS["x"]), float(PADS["y"])
    for cap in CAPS:
        set_cap(g, cap)
        for fix in (1, 0):
            ask(g, "timing scripts rhythm %d" % fix)
            ask(g, "native 00AB %s %.1ff %.1ff 16.2f" % (car, x, y))
            wait(1)
            before = number_in(ask(g, "timing scripts"), "pulls")
            ask(g, "native 00AB %s %.1ff %.1ff 16.2f" % (car, x, y + 5))
            t0, back, low = clock(), None, 5.0
            while clock() < t0 + 3:
                at = car_y(g) - y
                low = min(low, at)
                back = clock() - t0 if back is None and at < 3 else back
                wait(0.004)
            seen.append([cap, fix, fps_of(ask(g, "perf")), number_in(ask(g, "timing scripts"), "pulls") - before, back, low])
    ask(g, "timing scripts rhythm 1")
    return seen


def fps_of(reply):
    for word in reply.replace(",", " ").split():
        if word.startswith("game_fps="):
            return float(word[9:])
    raise NoAnswer("no game_fps= in %r" % reply[:80])


def box_with_text(g, wait, shot):
    """the dance's "Hold to quit" on an upright phone: the box behind it goes where its text goes (sa_hudscript.cpp)"""
    for line in ("touch viewport 720 1600", "touch on"):
        ask(g, line)
    at = {"box": set(), "text": set()}
    with open(g.log_path, errors="replace") as f:
        for _ in range(12):  # it comes some seconds after the start
            wait(3)
            f.seek(0, 2)
            ask(g, "hud log 3000")
            wait(1)
            for prog, x0, y0, x1, y1, anchor in re.findall(r"prog=(\w+) .*?bbox=\((-?\d+),(-?\d+)\)-\((-?\d+),(-?\d+)\).* anchor=(\w+)", f.read()):
                x0, y0, x1, y1 = int(x0), int(y0), int(x1), int(y1)
                if prog == "a2f3" and x0 < 40 and 180 < x1 < 260 and 20 < y0 < 40 and y1 < 70:
                    at["box"].add(anchor)
                elif prog == "cb88" and x1 < 230 and 25 < y0 < 40 and y1 < 60:
                    at["text"].add(anchor)
            if at["box"] and at["text"]:
                break
    ask(g, "screenshot " + shot)
    for line in ("hud log 0", "touch viewport 1280 720", "touch auto"):
        ask(g, line)
    if not at["box"] or not at["text"]:
        raise NoAnswer("the box or its text was not seen: %s" % at)
    if at["box"] != at["text"]:
        raise NoAnswer("the grey box and its text are apart: anchors %s" % at)
    print("  upright: the box is with its text (anchor %s): ok" % ", ".join(sorted(at["box"])))


def play_steps(g, steps, out, wait=time.sleep, clock=time.time):
    """all steps in one start of the game; the ones that failed. A step that fails does not stop the others unless the game is gone"""
    failed, songs = [], {}  # the beats of a song, learned from its first step: outside presses need them
    if any(s.startswith("dance") or "mouse" in s or "touch" in s for s in steps):
        for game in sorted({s.split("@")[0] for s in steps}):
            whole = any(s.split("@")[0] == game and float((s + ":::").split(":")[1] or 0) == 0 for s in steps)
            steps = [game + ("@120:0::listen" if whole else "@120:60::listen")] + steps
    for i, text in enumerate(steps):
        try:
            play_step(g, text, i, out, songs, wait, clock)
        except NoAnswer as e:
            print("NOT MEASURED %s: %s" % (text, e), flush=True)
            failed.append(text)
            if isinstance(e, Stuck):
                failed += steps[i + 1:]
                print("the steps after it were not started: %s" % steps[i + 1:])
                break
            for line in ("timing rhythm bot off", "timing rhythm log 0", "timing rhythm drag 1", "touch auto", "padhold 0"):
                try:
                    g.send(line)
                except OSError:
                    pass
            try:
                end_song(g, text.split("@")[0], True, wait)
            except NoAnswer as end:
                failed += steps[i + 1:]
                print("the steps after it were not started (%s): %s" % (end, steps[i + 1:]))
                break
    return failed


def read_rows(path):
    with open(path, newline="") as f:
        return [{k: float(v) if k in ("step", "z", "ahead", "queued") else int(v) for k, v in r.items()} for r in csv.DictReader(f)]


def quantile(values, q):
    values = sorted(values)
    return values[min(len(values) - 1, int(q * len(values)))] if values else 0.0


def facts_of(path):
    """prints one step's table; its numbers, or None when there is too little in the file"""
    try:
        rows = read_rows(path)
    except (OSError, ValueError, TypeError, KeyError) as e:
        print("\n%s: NOT MEASURED, the file cannot be read (%s)" % (os.path.basename(path), e))
        return None
    game = 1 if "dance" in os.path.basename(path) else 2
    seen = [r for r in rows if r["kind"] == game]
    if len(seen) < 10:
        print("\n%s: NOT MEASURED, no beats read" % os.path.basename(path))
        return None
    fixed = "_off" not in path and "_nobeat" not in path
    beats = {i: b[0] for i, b in beat_times(rows, game, fixed).items()}  # the chip's own clock: when each beat really was
    if len(beats) < MIN_BEATS:
        print("\n%s: NOT MEASURED, only %d beats" % (os.path.basename(path), len(beats)))
        return None
    try:
        with open(path[:-4] + ".json") as f:
            extra = json.load(f)
        pulls, fps_said, hand, fixes = list(extra["pulls"]), float(extra["fps"]), list(extra["flicks"]), int(extra["fixes"])
    except (OSError, ValueError, TypeError, KeyError) as e:
        print("\n%s: NOT MEASURED, what the game said beside it cannot be read (%s)" % (os.path.basename(path), e))
        return None
    first, last = min(i for i in beats if i > -2), max(beats)  # -2: the script's own marks
    spread = quantile([abs(r["service"] / 1e6 + r["time"] - beats[r["index"]]) for r in seen if r["button"]], 0.95)
    frames = len({r["frame"] for r in seen})
    span = (seen[-1]["ns"] - seen[0]["ns"]) / 1e9
    age = statistics.median((r["ns"] - r["service"]) / 1e6 for r in seen)
    press = {r["index"]: r for r in rows if r["kind"] == 10}
    judged = {}
    for a, b in zip(seen, seen[1:]):
        if b["judged"] != a["judged"] and b["judged"] in press:
            judged[b["judged"]] = b["score"] - a["score"], b
    points = {i: p for i, (p, _) in judged.items()}
    print("\n%s: %.1f fps, step %.3f; beats %d..%d in %.3f s; a beat's time wobbles %.1f ms (95 %%); a script sees it %.1f ms old; final %s, other %s"
          % (os.path.basename(path), frames / span if span else 0, statistics.median(r["step"] for r in seen), first, last, (beats[last] - beats[first]) / 1000,
             spread, age, seen[-1]["score"], seen[-1]["other"]))
    offsets = by = collections.defaultdict(list)
    real = []  # (when it was pressed, ms after the beat; what it earned)
    for i, r in press.items():
        if i in beats and i in points:
            real.append((r["ns"] / 1e6 - beats[i], points[i]))
            by[round(real[-1][0] / 10) * 10].append(points[i])
    if sum(points.values()) < 0.9 * seen[-1]["score"]:
        print("\n%s: NOT MEASURED, only %d of %d points belong to a press" % (os.path.basename(path), sum(points.values()), seen[-1]["score"]))
        return None
    print("  points by the ms after the beat it was pressed: " + "  ".join("%d:%s" % (o, "/".join("-" if p is None else str(p) for p in by[o][:4])) for o in sorted(by)))
    back = [r for r in seen if r["button"] and r["index"] > -2 and 200 < r["service"] / 1e6 + r["time"] - beats[r["index"]] < 400]
    exact = [p for ms, p in real if abs(ms) <= 20]
    print("  exact hits (20 ms) lost: %d of %d; answers a block of the song back that the script saw: %d in %d frames" % (sum(p == 0 for p in exact), len(exact), len(back), frames))
    late = [r["other"] / 1000 - r["time"] for r in press.values()]
    if late:
        print("  presses %d, seen by the pad %.1f ms after their moment on average" % (len(late), statistics.mean(late)))
    mid = [judged[i][1]["time"] + press[i]["time"] for i in judged if judged[i][1]["index"] == i]
    if mid:
        print("  the script's time to the beat + the offset of the press: mean %.1f, sd %.1f ms (n %d of %d)" % (statistics.mean(mid), statistics.pstdev(mid), len(mid), len(judged)))
    arrows = [r for r in rows if r["kind"] == 3]
    flash, began = [], None
    for a, b in zip(arrows, arrows[1:]):
        if a["result"] == 2 and b["result"] == 3:
            began = b["ns"], b["judged"]
        if began and a["result"] == 3 and b["result"] != 3:
            flash.append(((b["ns"] - began[0]) / 1e6, began[1]))
            began = None
    if flash:
        by = collections.defaultdict(list)
        for ms, peak in flash:
            by[peak].append(ms)
        print("  hit flash fades in (brightness: ms): " + ", ".join("%d: %.0f" % (p, statistics.median(v)) for p, v in sorted(by.items())))
    queued = [r["queued"] for r in seen]
    print("  sound waiting to be heard: %.0f ms (%.0f .. %.0f); made ahead of the clock %.0f ms" % (statistics.median(queued), min(queued), max(queued), statistics.median(r["ahead"] for r in seen)))
    w = window(real)
    if w:
        print("  best hits from %.0f to %.0f ms: middle %.1f, width %.0f" % (w[0] - w[1] / 2, w[0] + w[1] / 2, w[0], w[1]))
    car, sinks = [r for r in rows if r["kind"] == 11], []
    if car:
        hops = []
        at = None
        for i in sorted(press):
            t = beats.get(i)
            z = [r["z"] for r in car if t and t - 100 <= r["ns"] / 1e6 <= t + 450]
            if len(z) > 5:
                hops.append((max(z) - min(z)) * 100)
        for a, b in zip(car, car[1:]):
            if a["index"] == 60 and b["index"] == 59:
                at = b["ns"]
            if b["index"] > a["index"]:
                at = None
            if at and b["index"] == 0:
                sinks.append((b["ns"] - at) / 1e9)
                at = None
        if hops:
            print("  hop, body up and down: median %.1f cm, 10 %% %.1f, 90 %% %.1f (n %d); least upright %.3f; way of the car's height %.2f m" %
                  (statistics.median(hops), quantile(hops, 0.1), quantile(hops, 0.9), len(hops), min(r["time"] for r in car) / 10000, max(r["z"] for r in car) - min(r["z"] for r in car)))
        for how in ("mouse", "touch"):
            for fix in (1, 0):
                part = [h for h in hand if h[0] == how and h[1] == fix]
                if part:
                    print("  %s, %s: %d of 8 ways right; %s" % (how, "as a flick" if fix else "as before", sum(right_way(h[3], h[4], h[2]) for h in part), ", ".join(
                        "%s %d/%d (car %.0f cm)" % (h[2], h[3], h[4], 100 * (lambda z: max(z) - min(z) if z else 0)([r["z"] for r in car if 0 <= r["ns"] - h[5] < 6e8])) for h in part)))
        for cap, fix, fps, n, back, low in pulls:
            print("  pulled back at %.0f fps, %s: %d pushes scaled, within 3 m after %s s, %.2f m beyond its place" % (fps, "fixed" if fix else "as before", n, "%.2f" % back if back else "-", -low))
        print("  the raised car sank back %d times, after %s s" % (len(sinks), "/".join("%.2f" % s for s in sinks[:6]) or "-"))
    return dict(pulls=pulls, fps_said=fps_said, hand=hand, fixes=fixes, spread=spread, sinks=sinks, game="dance" if game == 1 else "hop", fps=frames / span if span else 0.0, beats=beats,
                window=w, judged=len(judged), pressed=len(press), score=seen[-1]["score"])


BEST = (50, 100, 500)  # points of a best hit: alone, and in a streak


def window(presses):
    """middle and width in ms of the best hits, by where they begin and end (the split with the fewest misfits on either side)"""
    ends = []
    for side in (-1, 1):
        part = [(ms * side, points in BEST) for ms, points in presses if ms * side > -5]
        if len(part) < 5 or not any(ok for _, ok in part) or all(ok for _, ok in part):
            return None
        wrong = [sum((ms <= cut) != ok for ms, ok in part) for cut in range(151)]
        cuts = [cut for cut, n in enumerate(wrong) if n == min(wrong)]
        ends.append(side * (cuts[0] + cuts[-1]) / 2)
    return (ends[0] + ends[1]) / 2, ends[1] - ends[0]


def readings(f):
    """one real reading of each kind that the comparison needs: the missing ones"""
    want = [("song position", f["spread"] < 40, "%d beats known to %.1f ms" % (f["judged"], f["spread"])),
            ("hit window", f["window"] is not None, "%d hits judged" % f["judged"]),
            ("frame rate", abs(f["fps"] - f["fps_said"]) < 0.3 * f["fps_said"], "%.1f from the rows, %.1f from the game" % (f["fps"], f["fps_said"]))]
    if f["game"] == "hop":
        want += [("idle time", bool(f["sinks"]), "%s s" % "/".join("%.2f" % x for x in f["sinks"][:4]))]
    missing = []
    for name, ok, text in want:
        print("  reading %-14s %s  %s" % (name, "ok     " if ok else "MISSING", text))
        if not ok:
            missing.append(name)
    return missing


def drift(a, b):
    """by how many ms the same stretch of the song took longer in one of them (a hitch of the computer holds the sound for as long)"""
    both = sorted(i for i in a["beats"] if i > 0 and i in b["beats"])
    if len(both) < MIN_BEATS:
        return 1e9
    return abs((a["beats"][both[-1]] - a["beats"][both[0]]) - (b["beats"][both[-1]] - b["beats"][both[0]]))


def compare_rates(facts):
    """facts {(cap, kind): numbers or None}: prints one line per rate against 30; True only when all five were measured and agree"""
    good = True
    print("\n%-22s %8s %10s %10s" % ("against 30 fps", "fps", "middle ms", "width ms"))
    base = facts.get((30, "sweep"))
    speeds = []
    for cap in CAPS:
        f = facts.get((cap, "sweep"))
        w, ref = (f or {}).get("window"), (base or {}).get("window")
        note = ""
        why = "NOT MEASURED" if not w or f["judged"] < MIN_BEATS else "NOT MEASURED: nothing to compare with" if not ref else ""
        if not why and cap and abs(f["fps"] - cap) > 0.06 * cap:
            note = "  (%d fps not reached)" % cap
        if not why:
            why = "ok" if abs(w[0] - ref[0]) <= 8 and abs(w[1] - ref[1]) <= 15 and drift(f, base) <= 150 else "DIFFERS"
            speeds.append(f["fps"])
        good &= why == "ok"
        print("%-22s %8s %10s %10s  %s" % ("no cap" if cap == 0 else cap, "%.1f" % f["fps"] if f else "-", "%.1f" % w[0] if w else "-", "%.0f" % w[1] if w else "-", why + note))
    if not speeds or max(speeds) < 1.4 * min(speeds):
        print("NOT MEASURED: no two different frame rates")
        good = False
    songs = [facts.get((c, "steady_whole")) for c in (30, 120)]
    if not all(songs):
        print("whole song: NOT MEASURED")
        good = False
    else:
        same = songs[0]["score"] > 0 and abs(songs[0]["score"] - songs[1]["score"]) <= 0.05 * songs[0]["score"] and len(songs[0]["beats"]) == len(songs[1]["beats"]) and drift(*songs) <= 150
        print("whole song: %d points at 30, %d at 120; %d and %d beats, %.0f ms apart: %s" % (songs[0]["score"], songs[1]["score"], len(songs[0]["beats"]), len(songs[1]["beats"]), drift(*songs), "ok" if same else "DIFFERS"))
        good &= same
    return good


def judge_folder(folder, compare=True):
    games, good = {}, True
    for path in sorted(glob.glob(os.path.join(folder, "*.csv"))):
        part = os.path.basename(path)[:-4].split("_", 3)
        f = facts_of(path)
        if len(part) == 4 and part[2].isdigit():
            games.setdefault(part[1], {})[int(part[2]), part[3]] = f
        good &= f is not None and (not part[3].startswith("sweep") or not readings(f))
    if not games:
        print("NOT MEASURED: no files in %s" % folder)
        return False
    for game in games if compare else ():
        print("\n#### %s" % game)
        good &= compare_rates(games[game])
    return good


class FakePlayer:
    error = None

    def start(self):
        pass

    def join(self, _):
        pass

    def write(self, _):
        pass


class FakeGame:
    """answers as the game does; `bad` spoils the answers whose command begins with it"""
    def __init__(self, bad=None, answer=None, shift=0.0, slow=False, stuck=False, still=False):
        self.bad, self.answer, self.shift, self.slow, self.stuck, self.still = bad, answer, shift, slow, stuck, still
        self.now, self.cap, self.end, self.memory, self.offsets = 0.0, 30, 0, "", [0]
        self.began, self.over, self.pulls, self.drag, self.stick, self.finger = None, 0.0, 0, 1, (0, 0), None
        self.fix, self.moved, self.overlaps = 1, None, 0

    def wait(self, s):
        self.now += s

    def clock(self):
        return self.now

    def player(self, song, kind, offsets, *_):
        """nobody has to press here: the rows are written with the presses in them"""
        self.offsets = offsets
        return FakePlayer()

    def running(self):
        return self.began is not None and (self.stuck or self.now < self.over)

    def send(self, line, timeout=None):
        if self.bad is not None and line.startswith(self.bad):
            if isinstance(self.answer, Exception):
                raise self.answer
            return self.answer
        w = line.split()
        self.now += 0.002
        if line.startswith("timing cap"):
            self.cap = int(w[2])
            return "ok cap=%d" % self.cap
        if line.startswith("poke"):
            if w[2] == "01000000":
                self.over = self.now + 2
            self.memory = w[2] if int(w[1], 16) != self.end else self.memory + w[2]
            self.end = int(w[1], 16) + len(w[2]) // 2
        elif line.startswith("padhold 1000"):
            self.over = self.now + 2
        elif line.startswith("peek"):
            if w[2] == "16":
                (x, y), self.stick = self.stick, (0, 0)
                return "ok " + "0" * 16 + "".join(int(v).to_bytes(4, "little", signed=True).hex() for v in (x, y))
            return "ok " + (self.memory if int(w[2]) != 4 else "05000000")
        elif line.startswith("timing rhythm bot") and w[3] != "off":
            self.offsets = [int(x) for x in w[3].split(",")]
        elif line.startswith("timing rhythm drag"):
            self.drag = int(w[3])
        elif line.startswith("timing rhythm start"):
            self.overlaps += self.running()
            self.began, self.over = self.now, self.now + 75
        elif line.startswith("timing rhythm log"):
            return "ok hopping=0 rows=0"
        elif line == "timing rhythm":
            return "ok beat=1 hopping=%d rows=%d" % (self.drag, 100 + 100 * (self.now - self.began) if self.running() else (0 if self.now > self.over + 5 else 7600))
        elif line == "timing":
            back = 1 if self.still else 20
            return "ok fps=30 pos=250.000,%.3f,16.1 speed=0" % (2500 + max(-1.5, 5 - back * (self.now - self.moved)) if self.moved else 2500)
        elif line.startswith("native 03C0"):
            return "ok 4367(0x110F)"
        elif line.startswith("native 00AB"):
            self.moved = self.now if w[5] == "2505.0f" else None
        elif len(w) == 4 and w[-2] in ("beat", "hydraulics", "rhythm") and w[-1] in "01":
            self.fix = int(w[-1])
            return "ok %s=%s" % (w[-2], w[-1])
        elif line == "timing scripts":
            self.pulls += 0 if self.still else 50
            return "ok scripts=1 pulls=%d" % self.pulls
        elif line == "perf":
            return "ok game_fps=%.1f" % ((40 if self.slow else self.cap) or 300)
        elif line.startswith("mouse rate"):
            self.stick = (int(w[2]) / 100, int(w[3]) / 100 * (1 if self.drag else -1))
            return "ok t0=5"
        elif line.startswith("touch down"):
            self.finger = float(w[3]), float(w[4])
        elif line.startswith("touch move"):
            self.stick = ((float(w[3]) - self.finger[0]) * 500, (float(w[4]) - self.finger[1]) * 300 * (1 if self.drag else -1))
        elif line.startswith("timing rhythm dump"):
            self.write(line[len("timing rhythm dump "):])
            return "ok rows=5000"
        return "ok"

    def write(self, path):
        """a song of 60 beats, 500 ms apart: a press is worth what the contest gives for |offset + shift|"""
        fps = (40 if self.slow else self.cap) or 300
        kind = 1 if "_dance_" in path else 2
        score, step, row = 0, 50.0 / fps, "%d,%d,0,%d,%d,%d,%d,14,%d,0,%d,0,%.5f,0,0,0\n"
        given = round((1 - step * 0.6) * 50 / 3) if self.fix and step * 0.6 < 0.999 else 0  # the fix is in the time the game notes
        with open(path, "w") as f:
            f.write("ns,service,gameMs,frame,kind,index,time,button,judged,result,score,other,step,z,ahead,queued\n")
            for frame in range(30 * fps):
                ns = int(frame * 1e9 / fps)
                i = frame // (fps // 2)
                done = frame % (fps // 2) >= fps // 4  # judged and paid in the same pass, as in both scripts
                offset = self.offsets[i % len(self.offsets)]
                if frame % (fps // 2) == fps // 4:
                    f.write(row % ((i * 500 + offset) * 1000000, ns, frame, 10, i, offset, i - 1, score, step))
                    off = abs(offset + (self.shift if self.cap != 30 else 0))
                    score += 50 if off <= 35 else 20 if off <= 60 else 10 if off <= 110 else 0
                f.write(row % (ns, ns, frame, kind, i, i * 500 - ns // 1000000 + given, i if done else i - 1, score, step))
                if kind == 2:  # the car: pushed, then left alone for two seconds
                    f.write(row % (ns, ns, frame, 11, 60 if self.still else max(0, 60 - max(0, frame - 27 * fps) * 30 // fps), 10000, 0, 0, step))


def no_game_test():
    from unittest.mock import Mock, call, patch

    check = gamectl.Checks()
    touch = Mock()
    touch.send.return_value = "ok"
    player = Player(touch, {}, KINDS["dance"], [0], "touch", ".", True)
    with patch("time.sleep"):
        for button in BUTTON:
            player.press(button)
    expected = [call("touch %s 1 @DANCE_%s" % (phase, symbol))
                for symbol in ("CROSS", "SQUARE", "TRIANGLE", "CIRCLE") for phase in ("down", "up")]
    check(touch.send.call_args_list == expected, "dance touch presses and releases the four dance controls")
    with patch(__name__ + ".play_step") as step:
        play_steps(None, ["dance@30:0:0:touch", "dance@144:0:0:touch"], ".")
        check(step.call_args_list[0].args[1] == "dance@120:0::listen", "whole songs learn every beat before the first player starts")
        step.reset_mock()
        play_steps(None, ["dance@30:12:0:touch"], ".")
        check(step.call_args_list[0].args[1] == "dance@120:60::listen", "short steps still listen for 60 seconds")
    steps = ["dance@" + r for r in RATES]
    hops = ["hop@" + r for r in RATES + HOP_RATES]

    def run(steps=steps, **kw):
        with tempfile.TemporaryDirectory(prefix="rhythm_selftest_") as out:
            g = FakeGame(**kw)
            failed = play_steps(g, steps, out, g.wait, g.clock)
            return not failed, judge_folder(out)
    global PAUSE
    PAUSE = 0
    check(run() == (True, True), "a good game passes")
    check(run(hops) == (True, True), "a good contest passes")
    check(run(hops, still=True) == (True, False), "a contest whose car never comes to rest does not pass")
    check(run(hops, stuck=True) == (False, False), "a contest that does not end stops the start")
    for what, some in (("dance", steps), ("contest", hops)):
        with tempfile.TemporaryDirectory(prefix="rhythm_selftest_") as out:
            g = FakeGame(bad="timing rhythm dump", answer="")
            check(play_steps(g, some, out, g.wait, g.clock) and not g.overlaps, "after a failed step the %s is over before the next begins (%d over a running one)" % (what, g.overlaps))
    check(all(right_way(x * 100, y * 100, w) and not right_way(x * 100, -y * 100, w) or not y for w, (x, y) in WAYS.items()), "up and down swapped is not the right way")
    for command in ("native 03C0", "mouse rate", "touch down", "touch move", "peek", "timing rhythm drag"):
        for name, answer in (("no", OSError("nobody listens")), ("an empty", ""), ("a bare ok", "ok")):
            if name == "a bare ok" and command not in ("mouse rate", "peek"):
                continue
            check(run(hops, bad=command, answer=answer) != (True, True), "contest: %s answer to `%s` does not pass" % (name, command))
    commands = ["perf", "timing cap", "timing rhythm log", "timing rhythm bot", "poke", "peek", "timing rhythm start", "timing rhythm", "timing rhythm dump", "timing scripts",
                "screenshot", "timing rhythm beat"]
    for command in commands:
        for name, answer in (("no", OSError("nobody listens")), ("an empty", ""), ("a missing", None), ("an error", "error usage"), ("a bare ok", "ok")):
            if name == "a bare ok" and command not in ("perf", "timing cap", "peek", "timing rhythm", "timing rhythm dump", "timing scripts"):
                continue  # their whole answer is ok
            played, judged = run(bad=command, answer=answer)
            check(not (played and judged), "%s answer to `%s` does not pass" % (name, command))
    check(run(bad="timing scripts", answer="ok steps=0") == (False, False), "the answer of another command does not pass")
    check(run(shift=20) == (True, False), "a window 20 ms off above 30 fps is seen")
    check(run(slow=True)[1] is False, "one and the same frame rate everywhere does not pass")
    with tempfile.TemporaryDirectory(prefix="rhythm_selftest_") as out:
        check(not judge_folder(out), "a folder without files does not pass")
        for text in ("", "ns,service\n", "ns,service,gameMs,frame,kind,index,time,button,judged,result,score,other,step,z,ahead,queued\n1,2\n"):
            with open(os.path.join(out, "00_dance_30_sweep.csv"), "w") as f:
                f.write(text)
            check(not judge_folder(out), "a file with %d characters does not pass" % len(text))
    print("selftest %s" % ("FAILED: %d" % len(check.fails) if check.fails else "ok"))
    return 1 if check.fails else 0


def main(argv=None):
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return no_game_test()
    if len(sys.argv) == 3 and sys.argv[1] == "table":
        return 0 if judge_folder(sys.argv[2]) else 1
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["play", "rates", "serve"])
    gamectl.add_hidden_args(ap, 47934)
    ap.add_argument("--out")
    ap.add_argument("--steps", help="for play")
    ap.add_argument("--game", choices=["dance", "hop"], help="for rates")
    ap.add_argument("--attach", action="store_true", help="for play and rates: the game that `serve` holds open")
    ap.add_argument("--minutes", type=float, default=60, help="for serve: ends after that (or `gamectl.py quit`)")
    a = ap.parse_args(argv)
    if a.what == "serve":
        with rhythm_game(a) as g:
            get_ready(g)
            print("ready", flush=True)
            end = time.time() + a.minutes * 60
            while g.proc.poll() is None and time.time() < end:
                time.sleep(1)
            print("the game ended with %s" % g.proc.poll() if g.proc.poll() is not None else "the time is over", flush=True)
        return 0
    if not a.out or not (a.steps if a.what == "play" else a.game):
        ap.error("play needs --out and --steps, rates needs --out and --game")
    steps = a.steps.split(",") if a.what == "play" else [a.game + "@" + r for r in RATES + (HOP_RATES if a.game == "hop" else [])]
    os.makedirs(a.out, exist_ok=True)
    if glob.glob(os.path.join(a.out, "*.csv")):
        ap.error("%s has the files of another run" % a.out)  # they would be judged as this run's
    if a.attach:
        failed = play_steps(Attached(a.port), steps, a.out)
    else:
        with rhythm_game(a) as g:
            get_ready(g)
            failed = play_steps(g, steps, a.out)
    good = judge_folder(a.out, a.what == "rates")
    for text in failed:
        print("NOT MEASURED: %s" % text)
    return 0 if good and not failed else 1


class Attached:
    """the game another process holds open"""
    def __init__(self, port):
        self.port = port

    def send(self, line, timeout=30.0):
        return gamectl.send(line, self.port, timeout)

    def player(self, *how):
        return Player(self, *how)


def rhythm_game(a):
    g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="rhythm_", save="outside", keep=a.keep, env={"PS2X_CONTROL": "1"})
    g.player = lambda *how: Player(g, *how)
    return g


def get_ready(g):
    g.boot()
    for line in ("trainer god 1", "trainer neverwanted 1", "trainer weather 1", "trainer time 12 0 freeze", "density 0", "trainer tp 250 2500 18"):
        print(line, ask(g, line), flush=True)
    time.sleep(10)


if __name__ == "__main__":
    sys.exit(main())
