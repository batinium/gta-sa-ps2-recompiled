#!/usr/bin/env python3
"""Players can hurt each other: do bullets cost the other player health, in every session anew? (docs/MULTIPLAYER.md "Rules")

    python3 tools/net_bullets_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--sessions 10] [--life] [--net-port 7853]

Each session is two fresh hidden games in free roam, both on foot. The host shoots the guest, then the guest the host, with the rule on; every third
session also with the rule off, which must cost nothing. For every direction one line says how far the bullets came: fired, onto the person (the
game's own word), the copy lost health, the game was asked who did it, it was the shooter, sent; heard in the other game, refused there (and why),
the health. The other player's copy must stand as its player does, also after a long burst, and react to nothing by itself.

--life: instead of that, what happens to a player in between, in both directions: he crouches, stands up and crouches again, jumps, rolls, aims and
fires in every order, changes his clothes standing and crouched, dies and comes back, loads a save (the guest in every second session, else the host). His copy
must do the same within a second and be dressed, and bullets must hurt him each time; in the end the rule is off. Exits non-zero when a check fails.
"""
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from net_createcj_check import ON, do, info, is_open  # noqa: E402
from net_feel_check import new_shots, trace_rows  # noqa: E402
from net_freeroam_check import CODE, away, freeroam_arguments, in_world, look_at, place, save_game, status  # noqa: E402
from net_hard_check import loadFirst  # noqa: E402
from net_harm_check import Shooter  # noqa: E402
from net_look_check import askLook, say, shows  # noqa: E402
from net_play_check import waitFor  # noqa: E402

M4, PERSON, CALM = 31, 3, 6  # CALM: the decision maker that answers no shot (sa_net_world.h kReactsToNothing)
OFF, ONLY_HURT = 4, 6  # sa_net::Rules: the whole map; and players can hurt each other
STREET = "trainer tp 1481 -1720 13.6"
DOWN, AIR, GUN = 1, 2, 8  # `isN=` of `net trace`: crouches, off the ground, holds a gun up
SOON = 1000  # ms: so long after its player the copy may do the same


def last_blow(rows, player):
    return next((r["blow%d" % player] for r in reversed(rows) if "blow%d" % player in r), None)


def does(row, player, what):
    """does this player's person do that (DOWN, AIR, GUN), in the game that wrote this row?"""
    r = row.get("is%d" % player)
    return bool(r and int(r[0]) & what)


class Filled:
    """the target's health is filled up as long as this lasts"""

    def __init__(self, target):
        self.target, self.over = target, threading.Event()
        self.thread = threading.Thread(target=self.fill)

    def fill(self):
        while not self.over.wait(0.1):
            self.target.send("trainer health 100")

    def __enter__(self):
        self.thread.start()

    def __exit__(self, *_):
        self.over.set()
        self.thread.join()


def faceHim(shooter, target):
    """with a rifle, 5 m away from `target`; his place in his own game"""
    target.send("trainer health 100")
    at = place(target)
    shooter.send("trainer weapon %d 600" % M4)
    shooter.send("trainer tp %.1f %.1f %.1f" % (at[0] + 5, at[1], at[2] + 0.5))
    time.sleep(1.5)
    look_at(shooter, target)
    time.sleep(0.6)
    return at


def shootRound(check, name, shooter, target, number, hurts, seconds=0, down=False):
    """`shooter` (player `number`) aims a rifle at the chest of `target` (the middle of him when he is `down`), 5 m away, where it is in the target's own
    game, and then shoots for five seconds or until it hurts; with `seconds`: for so long, the health filled up"""
    other = 1 - number
    at = faceHim(shooter, target)
    heard = os.path.join(target.work, "target_%d.trace" % time.time())
    target.send("net trace " + heard)
    gun = Shooter(shooter, number)
    gun.start("shooter_%d" % time.time())
    end = time.time() + seconds
    with Filled(target):
        aimed = gun.onto((at[0], at[1], at[2] + (-0.4 if down else 0.2)), 6)
        while time.time() < end:
            time.sleep(0.1)
    target.send("trainer health 100")
    time.sleep(0.2)  # that has arrived: a health from before it would end the round at once
    had = now = float(status(target)["hp"])
    before = time.time()
    while not seconds and time.time() < before + 5 and not (hurts and now < had - 1):
        time.sleep(0.05)
        now = float(status(target)["hp"])
    rows = gun.stop()
    time.sleep(0.5)
    target.send("net trace")
    shots = [s for _, s in new_shots(rows, number)]
    onto = sum(s[8] == PERSON for s in shots)
    first, mine = next((r["blow%d" % other] for r in rows if "blow%d" % other in r), None), last_blow(rows, other)
    theirs = trace_rows(heard)
    start, end = next((r["blow%d" % number] for r in theirs if "blow%d" % number in r), None), last_blow(theirs, number)
    if not check(bool(first and mine and start and end), "%s: both games show the other player" % name):
        return
    came = [int(b - a) for a, b in zip(first[5:9], mine[5:9])] + [int(b - a) for a, b in zip(start[9:11], end[9:11])]
    check(int(mine[12]) == CALM, "%s: his copy reacts to nothing by itself (decision maker %d)" % (name, mine[12]))
    low = [sum(does(r, other, DOWN) for r in some) for some in (rows, theirs)]
    print("     %s: aimed %s, %d fired, %d onto the person; low %d asked %d mine %d sent %d; heard %d refused %d (%d); copy open=%d thin=%d proofs=%d flags=%d; %.1f m" %
          ((name, aimed, len(shots), onto) + tuple(came) + (end[11],) + tuple(mine[:4]) + (away(place(shooter), place(target)),)), flush=True)
    print("     %s: crouched in %d of %d frames here, %d of %d in his own game; at the end %s and %s" %
          (name, low[0], len(rows), low[1], len(theirs), does(rows[-1], other, DOWN), does(theirs[-1], other, DOWN)), flush=True)
    if down:
        check(min(low[0] / len(rows), low[1] / len(theirs)) > 0.95, "%s: he crouches in both games" % name)
    if seconds:
        check(onto > 20 and low[1] == 0 and low[0] <= 5, "%s: he stands in his own game, and here as well" % name)
    elif hurts:
        check(0 < now < had - 1, "%s: hurt, %.0f to %.0f" % (name, had, now))
    else:
        check(now > had - 1 and onto > 0, "%s: onto him, and not hurt, %.0f to %.0f" % (name, had, now))


def watched(name, watcher, target, act, seconds=2.0):
    """what both games wrote down while `target` does `act`: his own game, the other one"""
    files = [os.path.join(g.work, "%s_%d.trace" % (name.replace(" ", "_"), time.time())) for g in (target, watcher)]
    for g, f in zip((target, watcher), files):
        g.send("net trace " + f)
    time.sleep(0.4)
    act()
    time.sleep(seconds)
    for g in (target, watcher):
        g.send("net trace")
    return [trace_rows(f) for f in files]


def copyFollows(check, name, watcher, target, player, act, what, on=True, stays=True):
    """`act` makes `target` (number `player`) begin (or end) `what`: his copy does so too, soon, and (`stays`) both still do at the end"""
    both = watched(name.split(", ", 1)[1], watcher, target, act)
    began = [next((r["t"][0] for r in rows if "is%d" % player in r and does(r, player, what) == on), None) for rows in both]
    late = began[1] - began[0] if None not in began else None
    same = not stays or all(does(rows[-1], player, what) == on for rows in both)
    check(late is not None and late < SOON and same, "%s: his copy does it %s" % (name, "never (%s)" % began if late is None else "%.0f ms after him%s" % (late, "" if same else ", but not to the end")))
    return both


def staysDown(check, name, watcher, target, player):
    """he aims or fires and then crouches; he crouches, aims and lets the gun down: his copy is down as long as he is, and does not go to and fro"""
    key = lambda k, how: target.send("key %s %s" % (k, how))  # noqa: E731
    crouch = lambda: target.send("press C 100")  # noqa: E731

    def aimsFirst():
        key("MouseRight", "down")
        time.sleep(1.2)
        crouch()
        time.sleep(2.5)

    def letsGo():
        crouch()
        time.sleep(1)
        key("MouseRight", "down")
        time.sleep(1.5)
        key("MouseRight", "up")
        time.sleep(1)

    def firesFirst():
        key("MouseLeft", "down")
        aimsFirst()
        key("MouseLeft", "up")
    for what, act, times in (("aims, then crouches", aimsFirst, 5), ("crouches, aims, lets the gun down", letsGo, 5), ("fires, then crouches", firesFirst, 2)):
        for n in range(times):
            both = watched("down", watcher, target, act, 0.8)
            since = next((r["t"][0] for r in both[0] if does(r, player, DOWN)), None)
            seen = [does(r, player, DOWN) for r in both[1] if since is not None and r["t"][0] > since + SOON]
            ups = [a and not b for a, b in zip([does(r, player, DOWN) for r in both[1]], [does(r, player, DOWN) for r in both[1]][1:])]
            aims = [sum(does(r, player, GUN) for r in rows) / len(rows) for rows in both]
            print("     %s, %s, %d: down in %d of %d frames from the second second on, up again %d times; the gun up %.0f%% here, %.0f%% in his own game" %
                  (name, what, n, sum(seen), len(seen), sum(ups), 100 * aims[1], 100 * aims[0]), flush=True)
            # lowering the gun ends the crouch for a picture (17 ms) before it is asked for again: the body nods, the crouching animation stays above 70 %
            check(seen and len(seen) - sum(seen) <= 3 and sum(ups) <= 1 and does(both[0][-1], player, DOWN), "%s, %s, %d: his copy stays down" % (name, what, n))
            shots = [len(new_shots(rows, player)) for rows in both]
            check(abs(shots[0] - shots[1]) <= 2 and (shots[0] > 10) == (act == firesFirst), "%s, %s, %d: the same bullets, %d and %d" % (name, what, n, shots[0], shots[1]))
            key("MouseRight", "up")
            time.sleep(0.5)
            copyFollows(check, "%s, %s, %d, then stands up" % (name, what, n), watcher, target, player, crouch, DOWN, False)


def moves(check, name, shooter, target, number):
    """crouching and what else a player on foot does; bullets hurt him down and standing"""
    him = 1 - number
    target.send("trainer weapon %d 600" % M4)
    target.send(STREET)
    time.sleep(3)
    crouch = lambda: target.send("press C 100")  # noqa: E731
    for once in ("", " again"):
        copyFollows(check, "%s, crouches%s" % (name, once), shooter, target, him, crouch, DOWN)
        shootRound(check, "%s, crouched%s" % (name, once), shooter, target, number, True, down=True)
        copyFollows(check, "%s, stands up%s" % (name, once), shooter, target, him, crouch, DOWN, False)
        shootRound(check, "%s, standing%s" % (name, once), shooter, target, number, True)
    copyFollows(check, "%s, jumps" % name, shooter, target, him, lambda: target.send("press Space 200"), AIR, stays=False)
    time.sleep(1)

    def fires():
        target.send("key MouseRight down")
        time.sleep(1)
        target.send("key MouseLeft down")
        time.sleep(0.8)
        target.send("key MouseLeft up")

    def rolls():
        target.run("key D down", "press Space 200")
        time.sleep(0.5)
        target.send("key D up")

    def shotsOf(name, both):
        shots = [len(new_shots(rows, him)) for rows in both]
        check(shots[0] > 2 and abs(shots[0] - shots[1]) <= 2, "%s: the same bullets, %d and %d" % (name, shots[0], shots[1]))
    shotsOf(name + ", standing", copyFollows(check, "%s, aims and fires" % name, shooter, target, him, fires, GUN))
    target.send("key MouseRight up")
    time.sleep(1)
    shotsOf(name + ", crouched", copyFollows(check, "%s, crouches, aims and fires" % name, shooter, target, him, lambda: (crouch(), time.sleep(1), fires()), DOWN))
    own, seen = watched("rolls", shooter, target, rolls)
    target.send("key MouseRight up")
    ways = [sorted({int(one) for r in rows for one in re.findall(r"(?<![\d:.])(\d+):", str(r.get("anims%d" % him)))}) for rows in (own, seen)]
    at = "is%d" % him
    print("     %s, rolls: %.1f m; animations here %s, in his own game %s" % (name, max(away(own[0][at][4:6], r[at][4:6]) for r in own), ways[1], ways[0]), flush=True)
    check(does(own[-1], him, DOWN) == does(seen[-1], him, DOWN) and away(own[-1][at][4:6], seen[-1][at][4:6]) < 0.5, "%s: after a roll his copy is where he is, crouched as he is" % name)
    time.sleep(1)
    if does(own[-1], him, DOWN):
        copyFollows(check, "%s, stands up after it" % name, shooter, target, him, crouch, DOWN, False)
    staysDown(check, name, shooter, target, him)
    shootRound(check, "%s, after all that" % name, shooter, target, number, True)


def clothes(check, name, shooter, target, number):
    """other clothes, standing and crouched"""
    for piece, down in (("suit1red", False), ("hawaiired", True)):
        if down:
            copyFollows(check, "%s, crouches in his suit" % name, shooter, target, 1 - number, lambda: target.send("press C 100"), DOWN)
        old = shows(shooter, 1 - number)
        say(target, "trainer wardrobe wear 0 " + piece)
        dressed(check, "%s, puts on %s" % (name, piece), shooter, target, 1 - number, old)
        shootRound(check, "%s, in %s" % (name, piece), shooter, target, number, True, down=down)
    copyFollows(check, "%s, stands up in it" % name, shooter, target, 1 - number, lambda: target.send("press C 100"), DOWN, False)


def dressed(check, name, watcher, target, player, old=0):
    """the copy wears what its player wears, and not what it wore before"""
    check(waitFor(lambda: shows(watcher, player) not in (0, old) and askLook(watcher).get("p%d" % player) == askLook(target)["own"], 30), "%s: his copy wears it" % name)
    time.sleep(1)


def shotDead(check, name, shooter, target, number):
    """shot dead, and back from the hospital"""
    at = faceHim(shooter, target)
    gun = Shooter(shooter, number)
    gun.start("kill_%d" % time.time())
    gun.onto((at[0], at[1], at[2] + 0.2), 6)
    gun.hold(12, lambda: float(status(target)["hp"]) <= 0)
    gun.stop()
    if not check(waitFor(lambda: float(status(target)["hp"]) <= 0, 2), "%s: shot dead" % name):
        return
    check(waitFor(lambda: float(status(target)["hp"]) > 0 and target.area() == 0 and in_world(target, 1), 60), "%s: he is alive again" % name)
    time.sleep(6)
    target.send(STREET)
    time.sleep(4)
    dressed(check, "%s, after his death" % name, shooter, target, 1 - number)
    shootRound(check, "%s, after his death" % name, shooter, target, number, True)


def loadsSave(check, name, one, other):
    """`one` saves, and loads that again in the middle of the session"""
    one.send("trainer money set 4321")
    if not check(save_game(one), "%s: saved" % name):
        return
    one.send("trainer money set 7")
    loadFirst(one)
    check(waitFor(lambda: in_world(one, 1) and status(one)["money"] == "4321", 90), "%s: the save is loaded, money %s" % (name, status(one)["money"]))
    time.sleep(8)
    one.send("trainer neverwanted 1")
    one.send(STREET)
    time.sleep(4)
    check(all("players=3 " in g.send("net") for g in (one, other)), "%s: still together" % name)


def life(check, n, host, guest):
    ways = (("host at guest", host, guest, 0), ("guest at host", guest, host, 1))
    for who, one, other, number in ways:
        for part in (moves, clothes, shotDead):
            part(check, "session %d, %s" % (n, who), one, other, number)
    name, one, other = ("the guest", guest, host) if n % 2 == 0 else ("the host", host, guest)
    loadsSave(check, "session %d, %s loads" % (n, name), one, other)
    for who, one, other, number in ways:
        dressed(check, "session %d, %s, after the loading" % (n, who), one, other, 1 - number)
        shootRound(check, "session %d, %s, after the loading" % (n, who), one, other, number, True)
        shootRound(check, "session %d, %s, after the loading, one long burst" % (n, who), one, other, number, True, 14)
    host.send("net rules %d" % OFF)
    time.sleep(1)
    for who, one, other, number in ways:
        shootRound(check, "session %d, rule off, %s" % (n, who), one, other, number, False)


def session(a, check, n):
    ways = {"SA_NET_HOST": "127.0.0.1:%d" % a.net_port, "SA_NET_PLAYERS": "2"}, {"SA_NET_JOIN": "127.0.0.1:%d" % a.net_port}
    host, guest = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, prefix="bullets_%d_" % i, env=dict(ON, SA_NET_WAIT="1", SA_NET_CODE=CODE, **way), keep=a.keep, start=i == 0)
                   for i, way in enumerate(ways)]
    try:
        host.wait()
        waitFor(lambda: is_open(host), 90)
        do(host, "Skip", "go")
        waitFor(lambda: info(host)["up"] == "0", 15)
        early = n % 2 == 0  # the rule before the guest comes, or after
        host.send("net rules %d" % (ONLY_HURT if early else OFF))
        host.send("trainer neverwanted 1")
        host.send(STREET)
        guest.start()
        guest.wait()
        waitFor(lambda: is_open(guest), 90, 0.3)
        do(guest, "Start", "go")
        guest.send("trainer neverwanted 1")
        if not check(waitFor(lambda: info(guest)["up"] == "0", 15) and waitFor(lambda: away(place(host), place(guest)) < 60, 40), "session %d: the guest is with the host" % n):
            return
        time.sleep(4)
        ways = (("host at guest", host, guest, 0), ("guest at host", guest, host, 1))
        if n % 3 == 0 and not a.life:
            host.send("net rules %d" % OFF)
            time.sleep(1)
            for who, one, other, number in ways:
                shootRound(check, "session %d, rule off, %s" % (n, who), one, other, number, False)
        host.send("net rules %d" % ONLY_HURT)
        time.sleep(1)
        if a.life:
            return life(check, n, host, guest)
        for who, one, other, number in ways:
            shootRound(check, "session %d, %s" % (n, who), one, other, number, True)
            shootRound(check, "session %d, %s, one long burst" % (n, who), one, other, number, True, 14)
            shootRound(check, "session %d, %s, again" % (n, who), one, other, number, True)
    finally:
        guest.close()
        host.close()


def main():
    def own(ap):
        ap.add_argument("--sessions", type=int, default=3)
        ap.add_argument("--life", action="store_true", help="crouching, clothes, a death, a save loaded")
        ap.add_argument("--net-port", type=int, default=7853)

    a, check, _ = freeroam_arguments(__doc__, 47980, own)
    for n in range(a.sessions):
        t0 = time.time()
        session(a, check, n)
        print("     session %d: %.0f s" % (n, time.time() - t0), flush=True)
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
