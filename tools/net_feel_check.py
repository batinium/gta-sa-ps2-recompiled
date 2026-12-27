#!/usr/bin/env python3
"""How multiplayer feels (docs/MULTIPLAYER.md), with two real hidden games that write down every frame (`net trace`).

    python3 tools/net_feel_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--part aim] [--link 25 5 1] [--shots FOLDER]

aim    the guest rides in the host's car and shoots out of it while it looks all the way round, with the mouse, a controller and a finger, standing
       and driving, in a seat on the right and in the back: every bullet must go where the crosshair is, and the picture of the guest
       in the host's game must shoot the same way.

Both games use this computer's clock. Exits non-zero when a check fails.
"""
import statistics
import math
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from net_feel import how_late, first_seen, trace_rows, wrap  # noqa: E402
from net_play_check import together, waitFor  # noqa: E402

SPOT = (1490.0, -2493.0, 13.6)  # the airport's runway: flat, open, no traffic
FREE = (1455.0, -2545.0, 13.6)  # south of it: no cars left over from the parts before
ADDRESS = "127.0.0.1:7833"
LATE_MS = 150.0  # a shot, from one game to the other, over a line of 25 ms


def deg(a):
    return abs(math.degrees(wrap(a)))


class Pair:
    def __init__(self, a, check):
        self.a, self.check = a, check
        touch = {"SA_UI_TOUCH": "1", "SA_UI_DPI": "400", "PS2X_HIDDEN_WINDOW": "1600x900", "PS2X_CAPTURE_SIZE": "1600x900"}
        shot = {"PS2X_CAPTURE_SIZE": "1280x720"}
        mods = getattr(a, "mods", None)
        self.host = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, mods=mods, keep=a.keep, prefix="feel_host_", save=a.save, env=shot)
        self.guest = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 1, mods=mods, keep=a.keep, prefix="feel_guest_", save=a.save, env=touch if a.touch else shot)
        self.games = [self.host, self.guest]

    def start(self):
        together(*[g.boot for g in self.games])
        for g in self.games:
            g.run("trainer god 1", "trainer neverwanted 1", "trainer weather 1", "trainer time 12 0 freeze", "density 0 0")
        self.host.send("net host " + ADDRESS)
        self.guest.send("net join " + ADDRESS)
        ok = waitFor(lambda: all("players=3 " in g.send("net") for g in self.games), 30)
        if self.a.link:
            for g in self.games:
                g.send("net link %d %d %d" % tuple(self.a.link))
        return self.check(ok, "two games are in one session")

    def both(self, *commands):
        for g in self.games:
            g.run(*commands)

    def record(self, name):
        self.files = [os.path.join(g.work, name + ".trace") for g in self.games]
        for g, f in zip(self.games, self.files):
            g.send("net trace " + f)

    def recorded(self):
        for g in self.games:
            g.send("net trace")
        return [trace_rows(f) for f in self.files]

    def how(self, g):
        m = re.search(r" me=(\w+)", g.send("net"))
        return m.group(1) if m else ""

    def seat(self):
        m = re.search(r" me=.*? seat=(\d+)", self.guest.send("net"))
        return int(m.group(1)) if m else 0

    def picture(self, name):
        if self.a.shots:
            os.makedirs(self.a.shots, exist_ok=True)
            together(*[lambda g=g, n=n: g.send("screenshot %s" % os.path.join(os.path.abspath(self.a.shots), "%s_%s.png" % (name, n)))
                       for g, n in zip(self.games, ("host", "guest"))])

    def close(self):
        for g in self.games:
            g.close()


def afoot(p):
    for g in (p.guest, p.host):  # a passenger first
        if p.how(g) != "foot":
            if p.how(g) == "car":  # out of a car that still rolls the way out takes longer
                g.send("key Space down")
                time.sleep(2.5)
                g.send("key Space up")
            g.send("press F 200")
            waitFor(lambda g=g: p.how(g) == "foot", 8)


def board(p, model, seat=1):
    """both at the spot, the host at the wheel, the guest in the car"""
    afoot(p)  # a car comes along on the way, and the guest would take it, empty, instead of the seat
    p.boarded = getattr(p, "boarded", -1) + 1
    x = SPOT[0] + 15 * p.boarded  # the cars of the times before stand about: a guest would take one of them
    p.record("board_%d" % p.boarded)
    p.host.send("trainer tp %f %f %f" % (x, SPOT[1], SPOT[2]))
    p.guest.send("trainer tp %f %f %f" % (x + 3, SPOT[1] + 3, SPOT[2]))
    time.sleep(6)
    p.host.send("trainer veh %d drive" % model)
    waitFor(lambda: p.how(p.host) == "car", 10)
    waitFor(lambda: re.search(r" p0=car", p.guest.send("net")), 15)
    at = re.search(r" p0=car,([-\d.]+),([-\d.]+),([-\d.]+)", p.guest.send("net"))
    if at:  # the new car stands some metres ahead of where the host was: within reach of the button
        p.guest.send("trainer tp %f %f %f" % (float(at.group(1)) + 2.5, float(at.group(2)) + 2, SPOT[2]))
    time.sleep(2)
    if seat > 1:  # into a chosen seat with the game's own command, then the ride is this game's as after the button
        print("     ride:", p.guest.send("net ride %d" % (seat - 1)), flush=True)
    else:
        p.guest.send("press F 200")
    ok = waitFor(lambda: p.how(p.guest) == "ride", 8)
    p.recorded()
    if not ok:
        print("     host: %s\n     guest: %s" % (p.host.send("net")[:400], p.guest.send("net")[:400]), flush=True)
    return ok


def new_shots(rows, player):
    """(frame, shot) for every bullet of `player` in this trace"""
    last, out, key = None, [], "shot%d" % player
    for r in rows:
        s = r.get(key)
        if s and last is not None and s[0] != last:
            out.append((r, s))
        last = s[0] if s else (last or 0)
    return out


def crosshair_error(r, s):
    """degrees between where the bullet went and where the crosshair was, seen from the gun; the crosshair's place on the bullet's far end"""
    cam, gun, to = r["cam"], s[2:5], s[5:8]
    d = math.dist(gun, to)
    if d < 3.0:
        return None  # the car's own roof
    # the crosshair of this camera sits above the middle of the picture: compared as headings
    return deg(math.atan2(-(to[0] - cam[1]), to[1] - cam[2]) - math.atan2(-cam[4], cam[5]))


def circle(p, name, turn, seconds, hold, drive=False):
    """the guest shoots and looks all the way round; what both games saw"""
    p.record("aim_" + name.replace(" ", "_"))
    if drive:
        p.host.run("key W down", "key D down")
    hold(True)
    time.sleep(1.2)
    turn(True)
    time.sleep(seconds / 2)
    p.picture("aim_" + name.replace(" ", "_"))
    time.sleep(seconds / 2)
    turn(False)
    hold(False)
    if drive:
        p.host.run("key W up", "key D up", "key S down")
        time.sleep(1.5)
        p.host.send("key S up")
    time.sleep(1.0)
    host, guest = p.recorded()
    mine = new_shots(guest, 1)
    modes = {int(r["cam"][0]) for r, _ in mine}
    errors = [e for e in (crosshair_error(r, s) for r, s in mine) if e is not None]
    looked = {int((math.degrees(math.atan2(-r["cam"][4], r["cam"][5])) + 180) // 45) for r, _ in mine}
    errors.sort()
    ok = len(errors) > 10 and errors[int(len(errors) * 0.9)] < 8.0
    p.check(len(looked) >= 7, "%s: shots while looking into %d of 8 directions" % (name, len(looked)))
    p.check(ok, "%s: the bullets go where the crosshair is: %d shots, %.1f degrees off in the middle, %.1f for nine of ten, %.1f at most (camera %s)" %
            ((name, len(errors)) + ((errors[len(errors) // 2], errors[int(len(errors) * 0.9)], errors[-1]) if errors else (0, 0, 0)) + (sorted(modes),)))
    same_shots(p, name, guest, host, 1)


def same_shots(p, name, shooter, watcher, player, late_ms=LATE_MS):
    """every bullet of `player` in their own game against the one their picture shot in the other: the time between them, and how far apart they end"""
    own, theirs, late, apart, missing = new_shots(shooter, player), new_shots(watcher, player), [], [], 0
    by_number = {s[0]: s for _, s in theirs}  # both games count this player's bullets
    for _, s in own:
        t = by_number.get(s[0])
        if not t:
            missing += 1  # two in one frame: only the last is on the line
            continue
        late.append(t[1] - s[1])
        go = [math.atan2(-(b[5] - t[2]), b[6] - t[3]) for b in (s, t)]
        apart.append(deg(go[0] - go[1]))
    late.sort(), apart.sort()
    n = len(late)
    p.check(n > 5 and missing <= len(own) // 10 and late[int(n * 0.9)] < late_ms and apart[int(n * 0.9)] < 10.0,
            "%s: in the other game the same shots: %d of %d, %.0f ms later in the middle, %.0f for nine of ten; %.1f degrees off, %.1f for nine of ten" %
            ((name, n, len(own)) + ((late[n // 2], late[int(n * 0.9)], apart[n // 2], apart[int(n * 0.9)]) if n else (0, 0, 0, 0))))


def aim(p):
    if not p.check(board(p, 567), "the guest sits in the host's car"):
        return
    p.guest.send("trainer weapon 28 9000")
    time.sleep(1.5)

    circle(p, "mouse", mouse_turn(p), 14, mouse_fire(p))
    circle(p, "mouse, driving", mouse_turn(p), 14, mouse_fire(p), drive=True)

    p.guest.send("pad2 on")

    def stick(on):
        p.guest.send("pad2 stick 0 0 %.2f 0" % (0.75 if on else 0))

    def pad(on):
        p.guest.send("pad2 hold %x" % (0x102 if on else 0))  # L1 and Circle
    circle(p, "controller", stick, 14, pad)
    p.guest.send("pad2 off")
    p.guest.send("press F 200")
    waitFor(lambda: p.how(p.guest) == "foot", 8)


def mouse_turn(p):
    return lambda on: p.guest.send("mouse 5 0 4000" if on else "mouse 0 0 1")


def mouse_fire(p):
    return lambda on: [p.guest.send("key %s %s" % (k, "down" if on else "up")) for k in ("MouseRight", "MouseLeft")]


def back_seats(p):
    for seat, place in ((1, "in the back on the left"), (2, "in the back on the right")):
        if p.check(board(p, 567, seat + 1) and p.seat() == seat + 1, "the guest sits %s (seat %d)" % (place, p.seat())):
            p.guest.send("trainer weapon 28 9000")
            time.sleep(1.5)
            circle(p, place, mouse_turn(p), 10, mouse_fire(p))
        p.guest.send("press F 200")
        waitFor(lambda: p.how(p.guest) == "foot", 8)


def speed_of(rows, key, at=1):
    """(ms, x, y, metres a second) of a car by its places: what is drawn, not what its speed field says"""
    out = []
    for a, b in zip(rows, rows[1:]):
        p, q = a.get(key), b.get(key)
        dt = (b["t"][0] - a["t"][0]) / 1000.0
        if p and q and len(q) > at + 1 and dt > 0.002 and (at != 1 or not isinstance(p[0], float) or p[0] == q[0]):
            out.append((b["t"][0], q[at], q[at + 1], math.hypot(q[at] - p[at], q[at + 1] - p[at + 1]) / dt))
    return out


def moves_at(track, start, metres=0.15):
    """when the car has left its place by so much, counted from `start`"""
    before = [r for r in track if r[0] <= start]
    if not before:
        return None
    x, y = before[-1][1:3]
    for t, px, py, _ in track:
        if t > start and math.hypot(px - x, py - y) > metres:
            return t - start
    return None


def drive_at(g, key, seconds):
    """full throttle, steering at a thing of the report (`net`): a car, a person or another player"""
    held, until = "", time.time() + seconds
    g.send("key W down")
    while time.time() < until:
        line = g.send("net")
        me, it = re.search(r" me=car,(\S+)", line), re.search(r" %s=(\S+)" % key, line)
        want = ""
        if me and it:
            x, y, _, heading = [float(v) for v in me.group(1).split(",")[:4]]
            at = [float(v) for v in it.group(1).split(",")[1:3]]
            off = math.degrees(math.remainder(math.atan2(-(at[0] - x), at[1] - y) - heading, 2 * math.pi))
            if math.dist(at, (x, y)) > 5.5 and 2.0 < abs(off) < 80:
                want = "A" if off > 0 else "D"
        if want != held:
            for k, how in ((held, "up"), (want, "down")):
                if k:
                    g.send("key %s %s" % (k, how))
            held = want
        time.sleep(0.03)
    for k in ("W", held):
        if k:
            g.send("key %s up" % k)


def ram(p, name, hitter, watcher, theirs_here, theirs_there, throttle=1.9):
    """`hitter` drives straight into a standing thing; when it moves in both games, and how evenly"""
    name = "crash_" + name.replace(" ", "_").replace(",", "")
    p.record(name)
    time.sleep(0.5)
    drive_at(hitter, theirs_here if theirs_here == "car" else "p%d" % (0 if hitter is p.guest else 1), throttle)
    time.sleep(2.5)
    host, guest = p.recorded()
    here, there = (guest, host) if hitter is p.guest else (host, guest)
    number = 1 if hitter is p.guest else 0
    own = speed_of(here, "is%d" % number, 4)
    # the contact: the hitter's own car loses speed at once
    me = "is%d" % number
    hit = next((b["t"][0] for a, b in zip(here, here[1:]) if me in a and me in b and a[me][3] - b[me][3] > 2.0 and a[me][3] > 5.0), None)
    if not p.check(hit is not None, "%s: the car hits it" % name):
        return None
    for rows, key in ((here, theirs_here), (there, theirs_there)):
        if key in ("car", "man"):  # the one that was there at first, whatever passes nearer later
            first = next((r[key][0] for r in rows if key in r), None)
            for r in rows:
                if key in r and r[key][0] != first:
                    del r[key]
    a, b = speed_of(here, theirs_here, 1 if theirs_here in ("car", "man") else 4), speed_of(there, theirs_there, 1 if theirs_there in ("car", "man") else 4)
    start = hit - 60  # a frame or two before
    mine, other = moves_at(a, start), moves_at(b, start)
    # a jump: metres in one frame that no car's speed explains (30 m/s). Not metres a second: a frame of 8 ms makes 40 of a hop of 30 cm,
    # which is the overlap of the two cars pushed out at the contact
    jumps = [max(0.0, math.dist(q[1:3], r[1:3]) - 0.030 * (r[0] - q[0])) for t in (a, b) for q, r in zip(t, t[1:]) if r[0] > start]
    lost = [r[3] for r in own if hit - 100 < r[0] < hit + 400]
    last = min(t[-1][0] for t in (a, b)) if a and b else 0  # a car driving past can end one game's record of it earlier
    end = [min(t, key=lambda r: abs(r[0] - last))[1:3] for t in (a, b)] if a and b else None
    print("     %s: at %.1f m/s, moves after %s ms here, %s ms there; %.1f m/s left; largest jump %.2f m; %.2f m apart at the end" %
          (name, max(lost), *("never" if v is None else "%.0f" % (v - 60) for v in (mine, other)), min(lost), max(jumps) if jumps else 0, math.dist(*end) if end else -1), flush=True)
    return mine, other, jumps, end


def crash(p):
    p.both("trainer god 1")
    for by, name in ((p.guest, "guest"), (p.host, "host")):
        other = p.host if by is p.guest else p.guest
        ghost, me = ("is0", "is0") if by is p.guest else ("is1", "is1")
        for g in (by, other):
            if p.how(g) in ("car", "ride"):
                g.send("press F 200")
                waitFor(lambda g=g: p.how(g) == "foot", 8)
        p.both("density 0 0")
        # both face north: the one who is hit stands 16 metres ahead
        x = SPOT[0] - (30 if by is p.host else 0)  # the second pair beside the cars of the first
        other.send("trainer tp %f %f %f" % (x, SPOT[1] + 16, SPOT[2]))
        by.send("trainer tp %f %f %f" % (x, SPOT[1], SPOT[2]))
        time.sleep(4)
        for g in (other, by):
            g.send("trainer veh 567 drive")
            waitFor(lambda g=g: p.how(g) == "car", 10)
        time.sleep(3)
        r = ram(p, name + " hits friend", by, other, ghost, me)
        if r:
            judge_crash(p, name + " into the friend's car", r)
        # the friend gets out and walks away: their empty car
        other.send("press F 200")
        waitFor(lambda: p.how(other) == "foot", 8)
        other.run("trainer tp %f %f %f" % (x - 9, SPOT[1] + 20, SPOT[2]))
        by.run("trainer tp %f %f %f" % (x, SPOT[1] - 1, SPOT[2]))
        time.sleep(3)
        r = ram(p, name + " hits empty car", by, other, "car", "car")
        if r:
            judge_crash(p, name + " into the friend's empty car", r)


def person(p):
    """each runs over somebody who walks in the other one's streets"""
    for by, name in ((p.guest, "guest"), (p.host, "host")):
        other = p.host if by is p.guest else p.guest
        hit = None
        for turn in range(8):  # whoever is asked for walks off: not every run meets them
            x = SPOT[0] - 70 + 14 * turn + (7 if by is p.host else 0)  # who was run over before lies elsewhere
            for g in (by, other):
                if p.how(g) == "car":
                    g.send("press F 200")
                    waitFor(lambda g=g: p.how(g) == "foot", 8)
            other.send("trainer tp %f %f %f" % (x, SPOT[1] + 17, SPOT[2]))
            by.send("trainer tp %f %f %f" % (x, SPOT[1], SPOT[2]))
            time.sleep(3)
            by.send("trainer veh 567 drive")
            waitFor(lambda: p.how(by) == "car", 10)
            time.sleep(1)
            other.send("trainer ped 7")
            time.sleep(1.5)
            p.record("person_%s_%d" % (name, turn))
            drive_at(by, "man", 2.5)
            by.send("key S down")
            time.sleep(1.5)
            by.send("key S up")
            host, guest = p.recorded()
            here, there = (guest, host) if by is p.guest else (host, guest)
            hit, fell = hurt_at(here, "man"), hurt_at(there, "man")
            if (hit or fell) and not same_person(here, there, hit or fell):
                hit = fell = None  # each game's report names the person nearest to its own player: two different ones
                continue
            if hit or fell:
                break
        if not p.check(hit is not None or fell is not None, "%s: somebody is run over (try %d)" % (name, turn + 1)):
            continue
        if not p.check(hit is not None, "%s: the one who drives sees it, not only the other" % name):
            continue
        fastest = [max((r[3] for r in speed_of(t, "man")), default=0) for t in (here, there)]
        late = None if fell is None else fell - hit
        print("     %s: the person is hit here; in the other game %s ms later; fastest %.1f and %.1f m/s" %
              (name, "never" if late is None else "%.0f" % late, *fastest), flush=True)
        # a brush with the car's side can kill in the owner's game only: the news of it has to be here as fast
        p.check(late is not None and -250 < late < 350, "%s: they are hit in the other game too" % name)
        p.check(fastest[0] < 40, "%s: they never jump" % name)


def same_person(here, there, when):
    """just before, both games report somebody who lives, at the same place"""
    was = [next((r["man"] for r in reversed(t) if r["t"][0] < when - 100 and "man" in r), None) for t in (here, there)]
    return all(was) and all(m[7] > 0 for m in was) and math.dist(was[0][1:3], was[1][1:3]) < 2.0


def hurt_at(rows, key, to=1e9):
    """ms at which the person (or car) of the report loses health and has no more than `to` left"""
    for a, b in zip(rows, rows[1:]):
        if key in a and key in b and a[key][0] == b[key][0] and b[key][7] < a[key][7] and b[key][7] <= to:
            return b["t"][0]
    return None


def judge_crash(p, what, r, limit=LATE_MS):
    mine, other, jumps, end = r
    p.check(mine is not None and mine - 60 < 60, "%s: it moves at once in the game of the one who drives" % what)
    p.check(other is not None and other - 60 < limit, "%s: it moves in its owner's game within %.0f ms" % (what, limit))
    p.check(end is not None and math.dist(*end) < 0.6, "%s: it ends at the same place in both games" % what)
    p.check(bool(jumps) and max(jumps) < 0.4, "%s: it never jumps" % what)


def far(rows, number):
    """(ms, metres from the camera to the player, the way it looks in degrees, its mode) for every frame"""
    out = []
    for r in rows:
        me, cam, eye = r.get("is%d" % number), r.get("cam"), r.get("eye")
        if me and cam and eye:  # eye: what the picture is drawn from, the game glides from one camera to the next
            out.append((r["t"][0], math.dist(me[4:7], eye[:3]), math.degrees(math.atan2(-cam[4], cam[5])), int(cam[0])))
    return out


def let_go(p, g, number, name, corner=0.0, pad=False):
    """aim freely out of the car, let go: the camera goes back in one movement, not out and in again"""
    p.record("camera_" + name)
    time.sleep(1.0)
    g.run(*(["pad2 on", "pad2 hold 100"] if pad else ["key MouseRight down"]))
    time.sleep(2.0)
    g.run(*(["pad2 hold 0"] if pad else ["key MouseRight up"]))
    time.sleep(9.0)
    rows = far(p.recorded()[number], number)
    if pad:
        g.send("pad2 off")
    aims = [k for k, r in enumerate(rows) if r[3] in (55, 49)]
    if not p.check(bool(aims), "%s: the aim has a camera of its own" % name):
        return
    last = aims[-1]
    before, aimed, after = rows[aims[0] - 1][1], rows[last][1], rows[-1][1]
    # the car and the camera are noted at two moments of a frame: at speed the distance trembles by some tenths of a metre, so the middle of
    # 120 ms counts, and what it trembled before the aim is allowed on top
    calm = [statistics.median(q[1] for q in rows if abs(q[0] - r[0]) <= 60) for r in rows]
    still = calm[:aims[0]][:-4] or calm[:1]
    slack = max(still) - min(still)
    way = calm[last:]
    before, after = statistics.median(still), statistics.median(calm[-30:])
    # the way back ends where the camera has been home for 700 ms: a wall or a ramp the car comes to later moves it too
    times = [row[0] for row in rows[last:]]
    home = next((k for k in range(len(way)) if times[-1] - times[k] > 700 and
                 all(abs(v - after) < 0.15 + slack for v, t in zip(way[k:], times[k:]) if t - times[k] <= 700)), None)
    if home is not None:
        way = way[:next(k for k in range(home, len(way)) if times[k] - times[home] > 700)]
    low, high = min(aimed, after), max(aimed, after)
    beyond = max(max(way) - high, low - min(way))
    sign, best, back = (1 if after >= aimed else -1), None, 0.0
    for v in way:
        best = v if best is None else max(best * sign, v * sign) * sign
        back = max(back, (best - v) * sign)
    settled = -1 if home is None else times[home] - times[0]
    print("     %s: %.2f m before, %.2f m aiming, %.2f m after; on the way back %.2f m too far, %.2f m the wrong way; there after %.0f ms" %
          (name, before, aimed, after, beyond, back, settled), flush=True)
    p.check(beyond < 0.25 + slack + corner and back < 0.3 + slack + corner and slack < 1.5 and settled >= 0, "%s: the camera goes back in one movement" % name)


def camera(p):
    for g in p.games:
        if p.how(g) != "foot":
            g.send("press F 200")
            waitFor(lambda g=g: p.how(g) == "foot", 8)
    p.host.send("trainer tp %f %f %f" % SPOT)
    time.sleep(4)
    p.host.run("trainer veh 567 drive", "trainer weapon 28 9000")
    waitFor(lambda: p.how(p.host) == "car", 10)
    time.sleep(3)
    let_go(p, p.host, 0, "driver")
    p.host.run("key W down", "key D down")
    time.sleep(1.5)
    let_go(p, p.host, 0, "driver_driving", 0.5)  # the car turns, the aim does not: it cuts the corner a little
    let_go(p, p.host, 0, "driver_controller", 1.5, True)
    p.host.run("key W up", "key D up", "trainer tp %f %f %f" % SPOT)  # still, for somebody to get in
    time.sleep(4)
    if p.check(board(p, 567), "the guest sits in the host's car"):
        p.guest.send("trainer weapon 28 9000")
        time.sleep(2)
        let_go(p, p.guest, 1, "passenger")
        p.host.run("key W down", "key D down")
        time.sleep(1.5)
        let_go(p, p.guest, 1, "passenger_driving", 1.5)  # from beside the car to behind it: it cuts the corner a little
        let_go(p, p.guest, 1, "passenger_controller", 1.5, True)
        p.host.run("key W up", "key D up")


WORSE = {"get in": 600.0, "get out": 600.0, "ride along": 600.0}  # more than an animation: a body is made and a seat found
ACTION_MS = 200.0  # from the one who does it to the other one's picture, over a line of 25 ms


def action(p, name, do, seen, undo=None, hold=1.2, limit=None):
    """the guest does something; when their own game shows it, and when the host's does"""
    start = float(re.search(r" t=([\d.]+)", p.guest.send("net")).group(1))
    time.sleep(0.1)
    p.record("act_" + name.replace(" ", "_"))
    time.sleep(0.4)
    start = float(re.search(r" t=([\d.]+)", p.guest.send("net")).group(1))
    do()
    time.sleep(hold)
    host, guest = p.recorded()
    if undo:
        undo()
        time.sleep(0.6)
    when = []
    for rows in (guest, host):
        when.append(first_seen(rows, start, lambda r: "is1" in r, seen))
    own, theirs = when
    p.table.append((name, None if own is None else own - start, None if None in when else theirs - own))
    print("     %-24s %5s ms in the own game, %5s ms more in the other" % ((name,) + tuple("never" if v is None else "%.0f" % v for v in p.table[-1][1:])), flush=True)
    p.check(None not in when and theirs - own < (limit or WORSE.get(name, ACTION_MS)) + (110 if p.a.bursts else 0), "%s: the other one sees it soon" % name)


def delays(p):
    g, table = p.guest, []
    p.table = table
    for x in p.games:
        if p.how(x) != "foot":
            x.send("press F 200")
            waitFor(lambda x=x: p.how(x) == "foot", 8)
    x, y, z = SPOT[0] - 60, SPOT[1], SPOT[2]
    p.host.send("trainer tp %f %f %f" % (x - 6, y + 6, z))
    g.send("trainer tp %f %f %f" % (x, y, z))
    time.sleep(5)

    def key(k, how):
        return lambda: g.send("key %s %s" % (k, how))

    def flag(bit, on=True):
        return lambda a, b: (int(b["is1"][0]) & bit != 0) == on

    def turned(by):
        return lambda a, b: abs(wrap(b["is1"][2] - a["is1"][2])) > by

    def moved(metres):
        return lambda a, b: math.dist(a["is1"][4:6], b["is1"][4:6]) > metres

    def kind(word):
        return lambda a, b: (b.get("p1") or b.get("me") or [""])[0] == word if "p1" in b else b["me"][0] == word

    def shot(a, b):
        return b.get("shot1", [0])[0] != a.get("shot1", [0])[0]

    action(p, "walk", key("W", "down"), moved(0.3))
    action(p, "stop", key("W", "up"), lambda a, b: b["is1"][3] < 0.5)
    action(p, "turn round", key("S", "down"), turned(0.8), undo=key("S", "up"))
    action(p, "jump", key("Space", "down"), flag(2), undo=key("Space", "up"))
    time.sleep(1)
    action(p, "crouch", lambda: g.send("press C 100"), flag(1))
    action(p, "stand up", lambda: g.send("press C 100"), flag(1, False))
    action(p, "draw a gun", lambda: g.send("trainer weapon 28 9000"), lambda a, b: b["is1"][1] == 28, hold=2.5)
    action(p, "aim", key("MouseRight", "down"), flag(8))
    action(p, "first shot", key("MouseLeft", "down"), shot)
    action(p, "stop aiming", lambda: [key("MouseLeft", "up")(), key("MouseRight", "up")()], flag(8, False), hold=2.0)
    g.send("trainer veh 567 drive")
    waitFor(lambda: p.how(g) == "car", 10)
    time.sleep(3)
    action(p, "get out", lambda: g.send("press F 200"), kind("foot"), hold=4.0)
    action(p, "get in", lambda: g.send("press F 200"), kind("car"), hold=6.0)
    time.sleep(1)
    action(p, "accelerate", key("W", "down"), lambda a, b: b["is1"][3] > 2.0, hold=2.0)
    action(p, "steer", key("D", "down"), turned(0.1))
    key("D", "up")(), key("W", "up")()
    time.sleep(0.5)
    action(p, "brake", key("S", "down"), lambda a, b: b["is1"][3] < a["is1"][3] - 3.0, undo=key("S", "up"))
    time.sleep(2)
    if p.check(board(p, 567), "the guest sits in the host's car"):
        g.send("trainer weapon 28 9000")
        time.sleep(2)
        action(p, "lean out", key("MouseRight", "down"), flag(4))
        action(p, "shot as a passenger", key("MouseLeft", "down"), shot)
        key("MouseLeft", "up")()
        action(p, "back into the seat", key("MouseRight", "up"), flag(4, False), hold=2.0)
        action(p, "get out as a passenger", lambda: g.send("press F 200"), kind("foot"), hold=3.0, limit=600.0)
        action(p, "ride along", lambda: g.send("press F 200"), kind("ride"), hold=3.0)


class Bursts:
    """a home line: 4 ms, and for 5 of every 15 seconds everything is 100 ms later"""

    def __init__(self, games):
        self.games, self.stop = games, threading.Event()
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while True:
            for delay, seconds in ((4, 10), (104, 5)):
                for g in self.games:
                    try:
                        g.send("net link %d 4 0" % delay)
                    except OSError:
                        return
                if self.stop.wait(seconds):
                    return

    def close(self):
        self.stop.set()
        self.thread.join(20)


def tyre_wheels(g, name):
    """slid / led: wheels of cars in motion that the tyre repair has worked on / has left alone, because another player's game leads the car"""
    return int(re.search(r"\b%s=(\d+)" % name, g.send("timing phys")).group(1))


def rough(rows, key):
    """the hardest change of speed of a car from one picture to the next, m/s: (forward or back, frames looked at)"""
    speeds = [r[key][3] for r in rows if key in r]
    return max((abs(b - a) for a, b in zip(speeds, speeds[1:])), default=0.0), len(speeds)


def handover(p):
    """the car changes hands: the news stop for 0.4 s and come back, the driver gets out, the guest gets in and drives on"""
    afoot(p)
    p.both("trainer clear 300")
    p.host.send("trainer tp %f %f %f" % FREE)
    p.guest.send("trainer tp %f %f %f" % (FREE[0] - 12, FREE[1], FREE[2]))
    time.sleep(4)
    p.host.send("trainer veh 567 drive")
    waitFor(lambda: p.how(p.host) == "car", 10)
    time.sleep(2)
    before = tyre_wheels(p.guest, "slid"), tyre_wheels(p.guest, "led")
    p.record("gaps")
    p.host.run("key W down", "key D down")
    for _ in range(8):
        time.sleep(1.2)
        p.host.run("net link 0 0 100", "key W up")
        time.sleep(0.4)
        p.host.run("net link 0 0 0", "key W down")
    host, guest = p.recorded()
    p.host.run("key W up", "key D up", "key Space down")
    time.sleep(3)
    way = [(r["t"][0], r["is0"][4], r["is0"][5], r["is0"][3]) for r in host if "is0" in r]
    seen = [(r["t"][0], float(r["p0"][1]), float(r["p0"][2])) for r in guest if "p0" in r and r["p0"][0] == "car"]
    late, hops = how_late(way, seen)
    mine, led = tyre_wheels(p.guest, "slid") - before[0], tyre_wheels(p.guest, "led") - before[1]
    p.check(len(late) > 300, "handover: the guest sees the car drive on (%d pictures)" % len(late))
    print("     handover: news stopped 8 times for 0.4 s: a hop of %.2f m for 99 of 100, %.2f m at most; the guest's copy: %d wheels worked on, %d left alone" % (
        hops[int(len(hops) * 0.99)], hops[-1], mine, led), flush=True)
    if " grip=1" in p.host.send("timing phys"):
        p.check(led > 300 and mine < led / 50, "handover: the copy stays led while the news are late")
    p.host.run("key Space up", "press F 200")
    if not p.check(waitFor(lambda: p.how(p.host) == "foot", 8), "handover: the driver got out"):
        return
    time.sleep(1.5)
    at = re.search(r" p0=foot,([-\d.]+),([-\d.]+),([-\d.]+)", p.guest.send("net"))
    p.guest.send("trainer tp %f %f %f" % (float(at.group(1)) - 1, float(at.group(2)) + 1, float(at.group(3)) + 0.3))
    time.sleep(2)
    p.record("getin")
    p.guest.send("press F 200")
    if not p.check(waitFor(lambda: p.how(p.guest) == "car", 10), "handover: the guest got into it"):
        print("     guest: %s" % p.guest.send("net")[:300], flush=True)
        return
    time.sleep(1.5)
    still = rough(p.recorded()[1][-90:], "is1")
    before = tyre_wheels(p.guest, "slid"), tyre_wheels(p.guest, "led")
    p.record("drives")
    p.guest.run("key W down", "key D down")
    time.sleep(4)
    p.guest.run("key W up", "key D up")
    drives = rough(p.recorded()[1], "is1")
    mine, led = tyre_wheels(p.guest, "slid") - before[0], tyre_wheels(p.guest, "led") - before[1]
    print("     handover: hardest change of speed from picture to picture: %.2f m/s standing, %.2f driving (%d pictures); %d wheels worked on, %d left alone" % (
        still[0], drives[0], drives[1], mine, led), flush=True)
    p.check(still[0] < 0.6 and drives[0] < 1.5, "handover: no jolt when the guest takes the wheel")
    if " grip=1" in p.host.send("timing phys"):
        p.check(mine > 3.5 * drives[1], "handover: his own car now, the repair works on its four wheels in every picture")  # led: other cars


def motion(p):
    """the host drives in a circle: how late and how evenly the guest sees the car, over 40 seconds"""
    afoot(p)
    p.host.send("trainer tp %f %f %f" % FREE)
    p.guest.send("trainer tp %f %f %f" % (FREE[0] - 12, FREE[1], FREE[2]))
    time.sleep(4)
    p.host.send("trainer veh 567 drive")
    waitFor(lambda: p.how(p.host) == "car", 10)
    time.sleep(2)
    p.host.run("key W down", "key D down")
    time.sleep(1)
    before = tyre_wheels(p.host, "slid"), tyre_wheels(p.guest, "led")
    p.record("motion")
    for _ in range(35):  # on and off: flat out the bend gets so wide that the car leaves the runway
        p.host.send("key W up")
        time.sleep(0.45)
        p.host.send("key W down")
        time.sleep(0.75)
    host, guest = p.recorded()
    p.host.run("key W up", "key D up")
    way = [(r["t"][0], r["is0"][4], r["is0"][5], r["is0"][3]) for r in host if "is0" in r]
    seen = [(r["t"][0], float(r["p0"][1]), float(r["p0"][2])) for r in guest if "p0" in r and r["p0"][0] == "car"]
    late, hops = how_late(way, seen)
    if not p.check(len(late) > 500, "motion: the guest sees the car drive (%d pictures)" % len(late)):
        return
    print("     motion: %.0f ms late in the middle, %.0f for nine of ten, %.0f at most; a hop of %.2f m for 99 of 100, %.2f m at most" %
          (late[len(late) // 2], late[int(len(late) * 0.9)], late[-1], hops[int(len(hops) * 0.99)], hops[-1]), flush=True)
    by = [r["is1"][4:6] for r in guest if "is1" in r]
    paces = [sorted(b["t"][0] - a["t"][0] for a, b in zip(rows, rows[1:])) for rows in (host, guest)]
    print("     motion: the car %.0f to %.0f m/s, x %.0f to %.0f, y %.0f to %.0f, %.1f m from the guest at the nearest; a picture every %s ms" % (
        min(w[3] for w in way), max(w[3] for w in way), min(w[1] for w in way), max(w[1] for w in way), min(w[2] for w in way), max(w[2] for w in way),
        min(math.dist(w[1:3], by[len(by) // 2]) for w in way) if by else -1,
        " / ".join("%.0f, %.0f for 99 of 100, %.0f at most" % (q[len(q) // 2], q[int(len(q) * 0.99)], q[-1]) for q in paces)), flush=True)
    real = how_late(way, [w[:3] for w in way])[1]  # the car itself in its driver's game, measured the same way
    print("     motion: the car itself: a hop of %.2f m for 99 of 100, %.2f m at most" % (real[int(len(real) * 0.99)], real[-1]), flush=True)
    mine, led = tyre_wheels(p.host, "slid") - before[0], tyre_wheels(p.guest, "led") - before[1]
    if " grip=1" in p.host.send("timing phys"):
        p.check(mine > 1000 and led > 1000, "motion: the tyre repair works on the driver's own car (%d wheels), not on the guest's copy of it (%d left alone)" % (mine, led))
    for name, g in (("host", p.host), ("guest", p.guest)):  # a held call that was cut would leave its work half done
        print("     motion: %s: %s" % (name, " ".join(re.findall(r"longest_hold_ms=\S+|holds_cut=\S+", g.send("hookcalls")))), flush=True)
    p.check(late[len(late) // 2] < 120 and hops[int(len(hops) * 0.99)] < 0.35, "motion: close behind, and even")


def last_row(path):
    """the newest whole line of a trace that is still being written"""
    try:
        with open(path, "rb") as f:
            f.seek(0, 2)
            f.seek(max(0, f.tell() - 6000))
            lines = f.read().decode(errors="replace").split("\n")
    except OSError:
        return None
    for line in reversed(lines[1:-1]):
        row = {}
        for k, v in re.findall(r"(cam|car|man|shot\d)=(\S+)", line):
            row[k] = [float(x) for x in v.split(",")]
        return row
    return None


def finger(p):
    """the passenger aims with the touch controls (start with --touch): AIM and FIRE held, a third finger drags the view round (right half of the screen)"""
    if not p.check(p.a.touch and board(p, 567), "finger: the guest sits in the host's car, with the touch controls"):
        return
    g = p.guest
    g.run("touch on", "trainer weapon 28 9000")
    time.sleep(1.5)
    print("     " + g.send("touch")[:200], flush=True)
    go = threading.Event()

    def drag():
        while not go.is_set():
            g.send("touch down 3 0.54 0.35")
            for k in range(1, 16):
                g.send("touch move 3 %.3f 0.35" % (0.54 + 0.01 * k))
                time.sleep(0.04)
            g.send("touch up 3 0.69 0.35")

    worker = []

    def turn(on):
        if on:
            worker.append(threading.Thread(target=drag, daemon=True))
            worker[0].start()
        else:
            go.set()
            worker[0].join(10)

    def hold(on):
        g.send("touch down 1 @AIM_CAR")  # a tap holds it, the next one lets go
        time.sleep(0.1)
        g.send("touch up 1 @AIM_CAR")
        g.send("touch %s 2 @CIRCLE_CAR" % ("down" if on else "up"))
    circle(p, "finger", turn, 20, hold)


def own(p):
    """the host's own car with nobody else there and with the guest standing by: the same start, the same bend"""
    runs = []
    afoot(p)
    for name in ("alone", "together"):
        if name == "alone":
            p.guest.send("net leave")
            time.sleep(4)
        else:
            p.guest.send("net join " + ADDRESS)
            if not p.check(waitFor(lambda: all("players=3 " in g.send("net") for g in p.games), 40), "own: the guest is back"):
                return
            p.guest.send("trainer tp %f %f %f" % (FREE[0] - 12, FREE[1] + 10, FREE[2]))
        if p.how(p.host) != "foot":
            p.host.send("press F 200")
            waitFor(lambda: p.how(p.host) == "foot", 8)
        p.host.send("trainer tp %f %f %f" % (FREE[0] + (20 if name == "alone" else 50), FREE[1], FREE[2]))
        time.sleep(5)
        p.host.send("trainer veh 567 drive")
        waitFor(lambda: p.how(p.host) == "car", 10)
        time.sleep(2)
        p.record("own_" + name)
        time.sleep(0.3)
        p.host.send("key W down")
        time.sleep(2.5)
        p.host.send("key D down")
        time.sleep(2.0)
        p.host.run("key W up", "key D up")
        rows = [r for r in p.recorded()[0] if "is0" in r]
        go = next((r["t"][0] for r in rows if r["is0"][3] > 0.5), None)
        if not p.check(go is not None, "own: the car drives (%s)" % name):
            return
        at = lambda ms: min(rows, key=lambda r: abs(r["t"][0] - go - ms))["is0"]  # noqa: E731
        gaps = sorted(b["t"][0] - a["t"][0] for a, b in zip(rows, rows[1:]))
        runs.append((at(1000)[3], at(2000)[3], at(4000)[3], math.degrees(wrap(at(4000)[2] - at(0)[2])), gaps[len(gaps) // 2], gaps[int(len(gaps) * 0.99)]))
        print("     %-9s %.1f m/s after 1 s, %.1f after 2 s, %.1f after 4 s; turned %.0f degrees; a picture every %.1f ms, %.1f for 99 of 100" % ((name,) + runs[-1]), flush=True)
    a, b = runs
    p.check(abs(a[0] - b[0]) < 1.0 and abs(a[1] - b[1]) < 1.5 and abs(a[2] - b[2]) < 2.5 and abs(a[3] - b[3]) < 12, "own: the car drives the same alone and together")


PARTS = {"crash": crash, "person": person, "aim": aim, "seats": back_seats, "camera": camera, "delays": delays, "motion": motion, "handover": handover, "own": own, "finger": finger}


def main():
    ap = gamectl.hidden_parser(__doc__, 47960, keep=True, save="outside")
    ap.add_argument("--part", default=",".join(k for k in PARTS if k != "finger"))
    ap.add_argument("--link", type=int, nargs=3, metavar=("DELAY", "JITTER", "LOSS"))
    ap.add_argument("--bursts", action="store_true", help="the line of a real session at home: 4 ms, for 5 of every 15 seconds 104 ms")
    ap.add_argument("--touch", action="store_true")
    ap.add_argument("--shots", help="a folder for pictures")
    a = ap.parse_args()
    check = gamectl.Checks()
    p = Pair(a, check)
    bursts = None
    try:
        if p.start():
            bursts = Bursts(p.games) if a.bursts else None
            for name in a.part.split(","):
                print("-- " + name, flush=True)
                p.both("trainer clear 300")  # the cars of the part before: later ones ran into them
                PARTS[name](p)
            check(all(g.send("trainer status").startswith("ok ped=") for g in p.games), "both games still run")
    finally:
        if bursts:
            bursts.close()
        p.close()
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
