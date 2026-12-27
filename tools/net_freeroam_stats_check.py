#!/usr/bin/env python3
"""Free roam's "Stats: own / same for everyone" (docs/MULTIPLAYER.md "Free roam") with two real hidden games: the guest is a trained CJ, the host a
new one. The host chooses the same stats, changes back, a guest who does not know the message (SA_NET_STATS=0) comes in; the guest stands two minutes in
the pause menu while the choice changes, saves in between, leaves, loses the host, and his game is killed (only the processes this tool started). His
own stats must be there every time and in the save.

    python3 tools/net_freeroam_stats_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER]

Exits non-zero when a check fails. Without a game: tools/net_stats_check.py.
"""
import os
import shutil
import struct
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import STOP, guest_bytes  # noqa: E402
from net_freeroam_check import CODE, FREE, freeroam_arguments, hashes_of_card, in_world, log, save_game, state, walk_towards  # noqa: E402
from net_hard_check import closeMenu, inMenu  # noqa: E402
from net_play_check import waitFor  # noqa: E402

PORT = 7835
PAUSE = 120  # seconds in the pause menu
FLOATS, WHOLES, INFO = 0x802160, 0x8020D0, 0x7095D0  # src/game/sa_addr.h, addr::stats
TRAINED = {21: 50.0, 22: 900.0, 23: 1000.0, 24: 1000.0, 77: 1000.0}  # thin, stamina, muscle, health, the rifle
DRIVING = {160: 1000, 225: 1000, 229: 900, 230: 800}
PERKS = bytes((1, 1, 1))  # never tired, fast reload, fireproof; 379 is the most health, 380 the most armour


def stats(g):
    return gamectl.reply_fields(g.send("net stats"), 1)


def own_stats(g):
    return ({k: struct.unpack("<f", guest_bytes(g, FLOATS + 4 * k, 4))[0] for k in TRAINED}, {k: struct.unpack("<I", guest_bytes(g, WHOLES + 4 * k, 4))[0] for k in DRIVING})


def intact(g):
    """the trained CJ's numbers, but for what a few minutes of play change"""
    f, w = own_stats(g)
    return all(abs(f[k] - v) < 30 for k, v in TRAINED.items()) and all(abs(w[k] - v) < 30 for k, v in DRIVING.items())


def train_cj(g):
    for k, v in TRAINED.items():
        g.send("pokef 0x%x %g" % (FLOATS + 4 * k, v))
    for k, v in DRIVING.items():
        g.send("poke 0x%x %s" % (WHOLES + 4 * k, struct.pack("<I", v).hex()))
    g.send("poke 0x%x %s" % (INFO + 376, PERKS.hex()))
    g.send("poke 0x%x 96" % (INFO + 380))  # 150
    time.sleep(1)
    g.send("trainer health 88")  # half of 176
    g.send("trainer armour 75")
    time.sleep(1)


def near(text, want, room=3):
    return abs(float(text) - want) <= room


def is_own(g):
    s = stats(g)
    return s["equal"] == "0" and near(s["full"], 176) and s["perks"] == "1,1,1,150" and intact(g)


def is_same(g):
    s = stats(g)
    return s["equal"] == "1" and near(s["full"], 100, 1) and s["perks"] == "0,0,0,100" and intact(g)


def main():
    a, check, picture = freeroam_arguments(__doc__, 49410)
    wait = dict(FREE, SA_NET_CODE=CODE)
    home = tempfile.mkdtemp(prefix="frstats_home_")
    story = os.path.join(home, "mc0", gamectl.CARD_FOLDER)  # a story save lies beside the free roam's
    os.makedirs(story)
    with open(os.path.join(story, "1  Into the Country.b"), "wb") as f:
        f.write(b"BLOCK" + bytes(202747))
    before = hashes_of_card(home, "mc0")

    def host_game(port):
        g = gamectl.HiddenGame(a.exe, a.iso, a.data, port, prefix="frstats_host_", env=dict(wait, SA_NET_WAIT="1", SA_NET_HOST=str(PORT), SA_NET_PLAYERS="2"), keep=a.keep)
        g.wait()
        check(waitFor(lambda: g.send("net").startswith("ok hosting"), 90), "the host's game is open")
        return g

    def guest_game(port, **env):
        g = gamectl.HiddenGame(a.exe, a.iso, home, port, prefix="frstats_guest_", env=dict(wait, **env), keep=a.keep, copy_data=False, work=tempfile.mkdtemp(prefix="frstats_guest_"))
        g.wait()
        check(in_world(g, 90), "the guest's game runs")
        return g

    def joined(g):
        g.send("net join 127.0.0.1:%d" % PORT)
        return waitFor(lambda: "joined id=1" in g.send("net"), 60)

    games = []
    try:
        guest = guest_game(a.port)
        games.append(guest)
        waitFor(lambda: state(guest)["step"] == "ready", 60)
        time.sleep(4)
        train_cj(guest)
        check(is_own(guest), "a trained CJ: %s" % stats(guest))
        host = host_game(a.port + 1)
        games.append(host)
        check(joined(guest), "the guest is in")
        time.sleep(3)
        check(is_own(guest), "own stats is the start: %s" % stats(guest))

        host.send("net stats same")
        check(waitFor(lambda: is_same(guest), 10), "the same for everyone: %s" % stats(guest))
        s = stats(guest)
        check(near(s["health"], 50) and near(s["armour"], 50), "half of his health and armour is half of the common ones: %(health)s, %(armour)s" % s)
        h = stats(host)
        check(h["equal"] == "1" and near(h["full"], 100, 1), "the host has the same: %s" % h)
        for g in (host, guest):  # a rifle in the hand, a sprint, a car
            g.send("trainer weapon 30 200")
            walk_towards(g, 0.0, 800)
        time.sleep(1)
        s, h = stats(guest), stats(host)
        check(s["gun"] == h["gun"] == "1" and s["sprint"] == h["sprint"], "gun and sprint: the guest %(gun)s %(sprint)s" % s + ", the host %(gun)s %(sprint)s" % h)
        guest.send("mppage open")
        host.send("mppage open")
        time.sleep(1.5)
        check("Same for everyone" in guest.send("mppage") and "Same for everyone" in host.send("mppage"), "the page says it to both")
        picture("stats_guest", guest)
        picture("stats_host", host)
        guest.send("mppage close")
        host.send("mppage close")
        time.sleep(1)

        check(save_game(guest), "the guest saves while everybody is the same")
        time.sleep(1)
        check(is_same(guest), "and goes on with the common ones: %s" % stats(guest))

        host.send("net stats own")
        check(waitFor(lambda: is_own(guest), 10), "the host changes back: %s" % stats(guest))
        host.send("net stats same")
        check(waitFor(lambda: is_same(guest), 10), "and again")

        guest.send("press Escape 100")
        check(waitFor(lambda: inMenu(guest), 6), "the guest stands in the pause menu")
        for choice in ("own", "same", "own"):
            host.send("net stats " + choice)
            time.sleep(2)
        time.sleep(PAUSE - 6)
        check(inMenu(guest) and "joined id=1" in guest.send("net"), "%d s later he still stands there, in the game: %s" % (PAUSE, guest.send("net")[:80]))
        check(stats(host)["equal"] == "0", "the host has changed the choice meanwhile")
        closeMenu(guest)
        check(waitFor(lambda: is_own(guest), 10), "out of the menu he has the host's last choice: %s" % stats(guest))
        host.send("net stats same")
        check(waitFor(lambda: is_same(guest), 10), "and the next one")

        guest.send("net leave")
        check(waitFor(lambda: is_own(guest), 10), "he leaves: %s" % stats(guest))
        s = stats(guest)
        check(float(s["health"]) > 80, "with his own health: %(health)s of %(full)s" % s)

        check(joined(guest) and waitFor(lambda: is_same(guest), 10), "who comes in is told at once: %s" % stats(guest))
        guest.proc.kill()  # this tool's own
        time.sleep(4)  # (Windows keeps a killed game's process for minutes: do not wait for it)
        games.remove(guest)
        guest = guest_game(a.port + 2)
        games.append(guest)
        time.sleep(3)
        check("a free roam save goes on" in log(guest) and is_own(guest), "his game was killed; the save has his own stats: %s" % stats(guest))
        s = stats(guest)
        check(near(s["health"], 88, 12) or near(s["health"], 176, 1), "and his own health (saving may heal): %(health)s of %(full)s" % s)

        check(joined(guest) and waitFor(lambda: is_same(guest), 10), "back again")
        host.proc.kill()  # the line is cut
        games.remove(host)
        time.sleep(8)
        check(is_same(guest), "the line is gone and the game looks for the host: nothing changes yet: %s" % guest.send("net")[:80])
        guest.send("net leave")
        check(waitFor(lambda: is_own(guest), 10), "and it ends: %s" % stats(guest))
        guest.close()
        games.remove(guest)

        guest = guest_game(a.port + 3, SA_NET_STATS="0")
        games.append(guest)
        host = host_game(a.port + 4)
        games.append(host)
        host.send("net stats same")
        check(joined(guest), "a guest who does not know the message comes in")
        time.sleep(4)
        check(guest.send("net").startswith("ok joined") and host.send("net").startswith("ok hosting") and near(stats(guest)["full"], 176), "and plays on with his own stats")
        check(hashes_of_card(home, "mc0") == before, "the story card is byte for byte as before")
        check(not any(STOP.search(log(g)) for g in games), "no script stopped")
    finally:
        for g in games:
            g.close()
        shutil.rmtree(home, ignore_errors=True)
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
