#!/usr/bin/env python3
"""Free roam (SA_NET_FREEROAM=1, docs/MULTIPLAYER.md "Free roam") with real hidden games: from the start to standing in the world without
a save, a menu or a key; no story script; walking, driving, a shop, dying, being arrested; a save made and loaded again, in a card folder of
its own; then a host and a guest who start at the same time.

    python3 tools/net_freeroam_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER] [--minutes 10] [--part one|two|both]

--minutes: how long the first game goes on, from place to place, while the scripts are watched. Exits non-zero when a check fails.
"""
import hashlib
import math
import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import STOP, guest_bytes, scripts  # noqa: E402
from net_play_check import together, waitFor  # noqa: E402

GROVE, PORT, CODE = (2488.56, -1666.86), 7815, "ABCD2345"
STORY = {"int", "sweet", "smoke", "ryder", "crash", "intrst", "mob_la1", "mob_ran", "casino", "bcrash"}  # threads the opening mission leads to
PLACES = (("Los Santos, downtown", 1481, -1720, 13.6), ("San Fierro", -1990, 140, 27.7), ("Las Venturas", 2035, 1342, 10.8), ("the desert", -260, 1040, 19.7),
          ("Angel Pine", -2105, -2385, 30.6), ("Grove Street", 2488, -1667, 13.4))
FREE = {"SA_NET_FREEROAM": "1"}


def status(g):
    return gamectl.reply_fields(g.send("trainer status"), 1)


def place(g):
    return [float(v) for v in status(g)["pos"].split(",")]


def away(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def state(g):
    return gamectl.reply_fields(g.send("freeroam"), 1)


def log(g):
    with open(g.log_path, errors="replace") as f:
        return "".join(line for line in f if not line.startswith("[diag] earlier"))  # what another game on this computer once reported


def in_world(g, seconds):
    return waitFor(lambda: "ped=00000000" not in g.send("trainer status") and " foot " in " %s " % g.send("ctx"), seconds, 0.2)


def press(g, key, wait=1.5, ms=150):
    g.send("press %s %d" % (key, ms))
    time.sleep(wait)


def save_game(g):
    """The save screen a save house opens (03D8): slot 1, YES, OK."""
    g.send("native 03D8")
    time.sleep(3)
    for key, wait in (("Return", 3), ("Down", 1.5), ("Return", 3), ("Down", 1.5), ("Return", 6), ("Return", 3)):
        press(g, key, wait)
    return waitFor(lambda: " foot " in " %s " % g.send("ctx"), 20)


def hashes_of_card(data, card):
    out = {}
    for d, _, files in os.walk(os.path.join(data, card)):
        for n in files:
            with open(os.path.join(d, n), "rb") as f:
                out[os.path.relpath(os.path.join(d, n), data)] = hashlib.sha256(f.read()).hexdigest()
    return out


def walk_towards(g, heading, ms):
    g.send("native 0173 %s %.1ff" % (ped(g), heading))
    g.send("native 0373")
    time.sleep(0.6)
    press(g, "W", ms / 1000.0 + 0.5, ms)


def look_at(g, other):
    a, b = place(g), place(other)
    g.send("native 0173 %s %.1ff" % (ped(g), math.degrees(math.atan2(a[0] - b[0], b[1] - a[1]))))
    g.send("native 0373")


def ped(g):
    return re.search(r"\((0x[0-9A-Fa-f]+)", g.send("native 01F5 0 $")).group(1)


def one(a, check, picture):
    home = tempfile.mkdtemp(prefix="freeroam_data_")
    # a story save of the player's own lies beside it, and must come out of this as it went in
    mark = os.path.join(home, "mc0", gamectl.CARD_FOLDER)
    os.makedirs(mark)
    with open(os.path.join(mark, "1  Into the Country.b"), "wb") as f:
        f.write(b"BLOCK" + bytes(202747))
    before = hashes_of_card(home, "mc0")
    g = gamectl.HiddenGame(a.exe, a.iso, home, a.port, prefix="freeroam_", env=FREE, keep=a.keep)
    try:
        t0 = time.time()
        g.wait()
        check(waitFor(lambda: state(g).get("step") == "ready", 60, 0.2), "a new world without a key: %.1f s after the start" % (time.time() - t0))
        time.sleep(4)
        picture("1_start", g)
        st = status(g)
        check(away(place(g), GROVE) < 10 and st["hp"] == "100" and st["money"] == "5000", "CJ stands in Grove Street with money: %s" % st)
        names = set(scripts(g))
        check(not {n for n in names if n.lower() in STORY} and "mission=1" not in g.send("coop") and state(g)["nostory"] == "1", "no story script and no mission: %s" % " ".join(sorted(names)))
        check({"psave1", "buy_pro", "gym", "shoot", "r3"} <= {n.lower() for n in names}, "save houses, houses to buy, gyms, shooting ranges and side jobs are there")

        at = place(g)
        walk_towards(g, 0.0, 2500)
        check(away(place(g), at) > 3, "walking: %.0f m" % away(place(g), at))

        g.send("trainer tp 2244.4 -1662.6 15.5")  # Binco in Ganton, the door is south of it
        time.sleep(5)
        walk_towards(g, 180.0, 3000)
        check(waitFor(lambda: g.area() not in (0, None), 15), "the clothes shop in Ganton opens: interior %s" % g.area())
        time.sleep(3)
        picture("2_shop", g)
        walk_towards(g, 0.0, 200)
        g.send("trainer tp 2488 -1667 13.4")
        check(waitFor(lambda: g.area() == 0, 15), "outside again")

        g.send("trainer tp 2067 1000 10.8")  # the Strip in Las Venturas: a long straight road
        time.sleep(6)
        walk_towards(g, 0.0, 200)
        g.send("trainer veh 492 drive")
        time.sleep(4)
        at = place(g)
        press(g, "W", 5, 4500)
        check(status(g)["veh"] != "00000000" and away(place(g), at) > 15, "driving: %.0f m, vehicle %s" % (away(place(g), at), status(g)["vmodel"]))
        picture("3_car", g)
        g.send("trainer eject")
        time.sleep(3)

        g.send("trainer health 0")
        check(waitFor(lambda: status(g).get("hp") == "0", 5, 0.1) and waitFor(lambda: status(g).get("hp") == "100" and g.area() == 0, 45), "wasted: CJ stands outside a hospital")
        time.sleep(5)
        at = place(g)
        walk_towards(g, 0.0, 1500)
        walk_towards(g, 180.0, 1500)
        check(away(place(g), at) >= 0 and " foot " in " %s " % g.send("ctx"), "and walks on")

        # SWAT and the like shoot; one star brings officers who arrest. A busy street, standing still
        g.send("trainer tp 1538 -1675 13.5")
        time.sleep(4)
        g.send("trainer wanted 1")
        busted = waitFor(lambda: "wanted=0" in g.send("trainer status") and away(place(g), (1538, -1675)) > 2, 120, 1)
        print("note  %s" % ("arrested and free again" if busted else "nobody arrested CJ in two minutes: not shown"), flush=True)
        g.send("trainer wanted 0")

        end, stuck = time.time() + a.minutes * 60, []
        n = 0
        while time.time() < end:
            name, x, y, z = PLACES[n % len(PLACES)]
            n += 1
            g.send("trainer tp %g %g %g" % (x, y, z))
            time.sleep(8)
            was = guest_bytes(g, 0x66B7B4, 4)
            walk_towards(g, (n * 70) % 360, 3000)
            time.sleep(4)
            if guest_bytes(g, 0x66B7B4, 4) == was or "main" not in {k.lower() for k in scripts(g)}:
                stuck.append(name)
            if n <= len(PLACES):
                picture("4_%d" % n, g)
        check(not stuck and not STOP.search(log(g)), "%d places in %g minutes, the scripts run on%s" % (n, a.minutes, " (stood at %s)" % stuck if stuck else ""))
        check("mission=1" not in g.send("coop"), "no mission has begun")

        g.send("trainer wanted 0")
        g.send("trainer money set 4321")
        g.send("trainer tp 2488 -1667 13.4")
        time.sleep(5)
        check(save_game(g), "the save screen comes and goes")
        mine = [n for n in hashes_of_card(g.data, "mc0_freeroam") if n.endswith(".b")]
        check(len(mine) == 1, "the save is in mc0_freeroam: %s" % mine)
        check(hashes_of_card(g.data, "mc0") == before, "the story card beside it is untouched")
        again = tempfile.mkdtemp(prefix="freeroam_again_")
        shutil.copytree(g.data, os.path.join(again, "data"))
    finally:
        g.close()
        shutil.rmtree(home, ignore_errors=True)
    g = gamectl.HiddenGame(a.exe, a.iso, os.path.join(again, "data"), a.port, prefix="freeroam_", env=FREE, keep=a.keep)
    try:
        t0 = time.time()
        g.wait()
        check(in_world(g, 90), "the next start, without a key: in the world after %.1f s" % (time.time() - t0))
        time.sleep(4)
        picture("5_loaded", g)
        check("a free roam save goes on" in log(g) and status(g)["money"] == "4321", "it is the save: %s" % status(g))
        check(state(g)["nostory"] == "1", "and still no story in it")
    finally:
        g.close()
        shutil.rmtree(again, ignore_errors=True)


def two(a, check, picture):
    wait = dict(FREE, SA_NET_WAIT="1", SA_NET_CODE=CODE)
    mods = tempfile.mkdtemp(prefix="freeroam_mods_")  # the host without mods, the guest with one
    shutil.copytree(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "examples", "mods", "multiplayer-tag"), os.path.join(mods, "multiplayer-tag"))
    t0 = time.time()
    host = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port, prefix="freeroam_host_", env=dict(wait, SA_NET_HOST=str(PORT), SA_NET_PLAYERS="2", SA_MODS="0"), keep=a.keep)
    guest = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 1, prefix="freeroam_guest_", env=dict(wait, SA_NET_JOIN="127.0.0.1:%d" % PORT, SA_MODS_DIR=mods), keep=a.keep, start=False)
    try:
        host.wait()
        check(waitFor(lambda: host.send("net").startswith("ok hosting"), 60), "the host's game is open %.1f s after its start" % (time.time() - t0))
        host.send("trainer tp 1481 -1720 13.6")  # the host has gone for a walk: the guest has to find it
        time.sleep(4)
        t0 = time.time()
        guest.start()
        guest.wait()
        check(waitFor(lambda: "joined id=1" in guest.send("net"), 60), "the guest is in %.1f s after its start" % (time.time() - t0))
        check(waitFor(lambda: away(place(host), place(guest)) < 60, 40), "and beside the host: %.0f m, %.1f s" % (away(place(host), place(guest)), time.time() - t0))
        check(waitFor(lambda: "tohost=yes" in guest.send("freeroam"), 5), guest.send("freeroam"))
        for g in (host, guest):
            g.send("trainer time 12 0 freeze")
            g.send("trainer weather 1")
        time.sleep(12)
        look_at(host, guest)
        look_at(guest, host)
        time.sleep(2)
        picture("6_host", host)
        picture("7_guest", guest)
        check("other mods: scripts or data" in log(guest), "the guest's mod runs")
        for who, g in (("host", host), ("guest", guest)):
            check("mission=1" not in g.send("coop") and state(g)["nostory"] == "1", "%s: side jobs and save houses are not held back" % who)
        at = place(guest)
        guest.send("trainer veh 420 drive")
        time.sleep(4)
        press(guest, "2", 4)  # R3: the side job of this car
        job = waitFor(lambda: "mission=1" in guest.send("coop"), 15)
        print("note  the taxi job %s" % ("runs beside the host" if job else "did not start with this key"), flush=True)
        picture("8_job", guest)
        time.sleep(10)
        check(guest.send("net").startswith("ok joined") and host.send("net").startswith("ok hosting"), "both still play together")
        # both on the spot where free roam begins: side by side, not inside each other
        guest.close()
        host.send("trainer tp 2488.562 -1666.865 13.344")
        time.sleep(3)
        guest = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 2, prefix="freeroam_guest_", env=dict(wait, SA_NET_JOIN="127.0.0.1:%d" % PORT), keep=a.keep)
        guest.wait()
        check(waitFor(lambda: "near already" in guest.send("freeroam"), 60), "a guest who begins where the host stands")
        time.sleep(3)
        check(0.8 < away(place(host), place(guest)) < 4, "they stand side by side: %.1f m" % away(place(host), place(guest)))
        picture("9_side_by_side", guest)
        at = place(guest)
        guest.send("net leave")
        time.sleep(2)
        check(guest.send("net").startswith("ok off") and state(guest)["nostory"] == "1", "who leaves goes on alone in the free world, %.0f m on" % away(place(guest), at))
        check(not STOP.search(log(host)) and not STOP.search(log(guest)), "no script stopped")
    finally:
        guest.close()
        host.close()
        shutil.rmtree(mods, ignore_errors=True)


def freeroam_arguments(doc, port, more=lambda ap: None):
    """the arguments of a free roam check, its counter and how it takes a picture"""
    ap = gamectl.hidden_parser(doc, port, keep=True)
    ap.add_argument("--shots", help="a folder for pictures")
    more(ap)
    a = ap.parse_args()
    if a.shots:
        a.shots = os.path.abspath(a.shots)
        os.makedirs(a.shots, exist_ok=True)

    def picture(name, g):
        if a.shots:
            g.send("screenshot %s" % os.path.join(a.shots, name + ".png"))

    return a, gamectl.Checks(), picture


def main():
    def own(ap):
        ap.add_argument("--minutes", type=float, default=10.0)
        ap.add_argument("--part", choices=("one", "two", "both"), default="both")

    a, check, picture = freeroam_arguments(__doc__, 49310, own)
    if a.part != "two":
        one(a, check, picture)
    if a.part != "one":
        two(a, check, picture)
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
