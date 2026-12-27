#!/usr/bin/env python3
"""Multiplayer as a player uses it, with two real games (docs/MULTIPLAYER.md): hidden games on this computer that host, find and join
through the Multiplayer page, then share the time, the streets and a car.

    python3 tools/net_play_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER]

tools/net_live_check.py measures how exact the movement is; this one asks whether each thing happens at all. Exits non-zero when a
check fails.
"""
import math
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from net_live_check import parse_net  # noqa: E402

STREET = (1500.0, -1733.0, 13.4)  # Pershing Square: traffic and people at any time of day


def field(g, name):
    m = re.search(r" %s=(\S+)" % name, g.send("net"))
    return m.group(1) if m else ""


def waitFor(what, seconds=15.0, every=0.3):
    end = time.time() + seconds
    while time.time() < end:
        if what():
            return True
        time.sleep(every)
    return bool(what())


DOORS = ("Host a game", "More", "Invite a friend", "Host settings", "Race, fight and more", "Rules")  # the rows with a page behind them


def shownView(g):
    """which page of the Multiplayer page it shows: 0 the first one, -1 a looked-up code, None closed"""
    m = re.search(r" view=(-?\d+)", g.send("mppage state"))
    return int(m.group(1)) if m else None


def firstPage(g):
    """back to the first page, as far as Back leads there (not out of a question)"""
    while (shownView(g) or 0) > 0:
        g.send("mppage back")
        time.sleep(0.3)


def pressRow(g, label):
    for r in g.send("mppage state").split(" | ")[1:]:
        n, text = r.split(" ", 1)
        if text.startswith(label):
            g.send("mppage sel %s" % n)
            time.sleep(0.3)
            g.send("mppage go")
            time.sleep(0.5)
            return True
    return False


def behind(g, what):
    """`what()` on this page, else on the first one, else on each page behind it: the first answer that is something. The page stays there."""
    found = what()
    if found or shownView(g) is None:
        return found
    firstPage(g)
    found = what()
    for d in () if found else DOORS:
        if pressRow(g, d):
            found = what()
            if found:
                break
            firstPage(g)
    return found


def page(g, label):
    """Presses the Multiplayer page's row that starts with `label`, wherever it is; False when there is none. A row that opens nothing leads
    back to the first page."""
    at = []

    def go():
        at[:] = [shownView(g)]
        return pressRow(g, label)

    if not behind(g, go):
        return False
    if label not in DOORS and shownView(g) == at[0]:
        firstPage(g)
    return True


def row(g, label):
    """a row's value, wherever it is; then the first page again"""
    def look():
        m = re.search(r" \| \d+ %s: ([^|]*)" % re.escape(label), g.send("mppage state"))
        return m.group(1).strip() if m else ""

    before = shownView(g)
    found = behind(g, look)
    if shownView(g) != before:
        firstPage(g)
    return found


def shotsArguments(doc, port):
    """a check's arguments with --shots FOLDER (made here), and its list of results"""
    ap = gamectl.hidden_parser(doc, port, keep=True, save="outside")
    ap.add_argument("--shots", help="a folder for pictures")
    ap.add_argument("--phone", action="store_true", help="the size and the layout of a phone")
    ap.add_argument("--real", action="store_true", help="net_meet_live_check.py: the real meeting point")
    a = ap.parse_args()
    a.shots = a.shots and os.path.abspath(a.shots)
    if a.shots:
        os.makedirs(a.shots, exist_ok=True)
    return a, gamectl.Checks()


def together(*calls):
    """all of them at once; the first one's error or exit (a game that never got its slot) is the caller's too"""
    failed = []

    def one(call):
        try:
            call()
        except BaseException as e:  # noqa: BLE001 - sys.exit in a thread is silent
            failed.append(e)
    ts = [threading.Thread(target=one, args=(c,)) for c in calls]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    if failed:
        raise failed[0]


def main():
    ap = gamectl.hidden_parser(__doc__, 47760, keep=True, save="outside")
    ap.add_argument("--shots", help="a folder for pictures")
    a = ap.parse_args()
    check = gamectl.Checks()
    games = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="net_play_%d_" % i, save=a.save, start=i < 2) for i in range(3)]
    third = games.pop()  # joins at the end
    host, guest = games

    def picture(name, *of):
        if a.shots:
            os.makedirs(a.shots, exist_ok=True)
            together(*[lambda g=g: g.send("screenshot %s" % os.path.join(os.path.abspath(a.shots), "%s_%s.png" % (name, "host" if g is host else "guest" if g is guest else "third"))) for g in of or games])

    def put(g, dx, dy):
        g.send("trainer tp %.1f %.1f %.1f" % (STREET[0] + dx, STREET[1] + dy, STREET[2]))

    def place(g):
        return parse_net(g.send("net"))["me"]

    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer god on")
        host.run("trainer time 14 0", "trainer weather 0")
        guest.run("trainer time 2 0", "trainer weather 8")

        # ---- the page ----
        together(lambda: host.send("mppage open"), lambda: guest.send("mppage open"))
        time.sleep(1)
        picture("1_page_start")
        code = row(host, "Join code").split(" [")[0]  # behind it: that it works once the game is started
        check(re.fullmatch(r"[2-9A-Z]{4}-[2-9A-Z]{4}", code), "the page offers a join code (%s)" % code)
        page(host, "Start the game")
        if not check(waitFor(lambda: "Your game is open" in host.send("mppage state")), "the page starts a game"):
            print(host.send("mppage state"))
            return 1
        check(waitFor(lambda: "with a code" in guest.send("mppage state")), "the other game finds it in the network")
        picture("2_page_found")
        address = row(host, "Your address")
        page(guest, "Join by address")
        picture("3_page_join", guest)
        guest.send("overlay close textform")
        time.sleep(0.5)
        guest.send("net join 127.0.0.1:7777")
        check(waitFor(lambda: "The join code is wrong" in guest.send("mppage state")), "no code: refused, and the page says why")
        guest.send("net join 127.0.0.1:7777 %s" % code)
        check(waitFor(lambda: "You are in" in guest.send("mppage state")), "with the code: in (the host is at %s)" % address) or print(guest.send("mppage state"))
        picture("4_page_together")
        for g in games:
            g.send("mppage close")

        # ---- time and weather ----
        check(waitFor(lambda: field(guest, "time")[:2] == field(host, "time")[:2] == "14"), "the guest has the host's time (%s, %s)" % (field(host, "time"), field(guest, "time")))
        check(field(guest, "weather").split(",")[0] == field(host, "weather").split(",")[0], "and weather (%s, %s)" % (field(host, "weather"), field(guest, "weather")))
        check(field(host, "locked") == field(guest, "locked") == "1", "missions are locked")

        # ---- the streets ----
        put(host, 0, 0)
        put(guest, 6, 4)
        time.sleep(12)
        check(field(host, "streets") == "own" and field(guest, "streets") == "shared", "the host's game fills the streets for both")
        check(waitFor(lambda: int(field(guest, "copycars") or 0) >= 2, 40), "the guest sees the host's cars: %s" % guest.send("net").split(" streets=")[-1])
        check(waitFor(lambda: int(field(guest, "copypeople") or 0) >= 2, 40), "and people: %s" % guest.send("net").split(" streets=")[-1])
        picture("5_street")

        # ---- riding along ----
        host.send("trainer neverwanted 1")  # the new car may touch a policeman: the ride would end in an arrest
        host.send("trainer veh 567 drive")
        check(waitFor(lambda: place(host)[0] == "car"), "the host drives")
        x, y, z = place(host)[1:4]
        guest.send("trainer tp %.1f %.1f %.1f" % (x + 2.5, y + 1.0, z))
        time.sleep(2)
        picture("6_before_the_ride")
        guest.send("press F 200")  # the game's own button for getting into a car
        check(waitFor(lambda: place(guest)[0] == "ride"), "and sits in the host's car")
        check(waitFor(lambda: parse_net(host.send("net"))["others"][1][0] == "ride"), "the host has the guest in the car")
        time.sleep(1)
        picture("7_riding")
        host.send("key W down")
        time.sleep(4)
        picture("8_driving_together")
        host.send("key W up")
        time.sleep(1)
        h, g = place(host), place(guest)
        check(math.dist(h[1:4], g[1:4]) < 6.0 and math.dist(h[1:4], (x, y, z)) > 15.0, "the ride goes along: %.1f m apart after %.0f m" % (math.dist(h[1:4], g[1:4]), math.dist(h[1:4], (x, y, z))))
        host.send("trainer neverwanted 0")
        guest.send("trainer weapon 28 500")
        time.sleep(1)
        guest.send("key Ctrl down")
        shooting = waitFor(lambda: int(field(host, "g1").split(",")[3]) & 1, 5)
        time.sleep(1)
        picture("9_drive_by")
        guest.send("key Ctrl up")
        check(shooting, "the guest shoots out of the car, and the host sees it")
        check(waitFor(lambda: int(field(host, "g1").split(",")[3]) == 0, 6), "and stops")
        check(all(" wanted=0 " in g.send("trainer status") for g in games), "nobody is wanted for the other's shots")
        time.sleep(4)
        guest.send("press F 200")
        check(waitFor(lambda: place(guest)[0] == "foot"), "the guest gets out")

        # ---- far apart, and back ----
        guest.send("trainer tp 2495 -1668 13.4")
        check(waitFor(lambda: field(guest, "streets") == "own" == field(host, "streets"), 30), "far apart everybody has streets of their own")
        check(waitFor(lambda: field(host, "copypeople") == "0", 30), "and no copies: %s" % field(host, "copypeople"))
        check(parse_net(host.send("net"))["others"].get(1) is not None, "they still know where the other is")
        h = place(host)
        guest.send("trainer tp %.1f %.1f %.1f" % (h[1] + 4, h[2] + 4, h[3] + 0.5))
        check(waitFor(lambda: field(guest, "streets") == "shared", 30), "back together, the streets are shared again")

        # ---- three ----
        third.start()
        third.boot()
        third.send("trainer god on")
        third.send("net join 127.0.0.1:7777 %s" % code)
        check(waitFor(lambda: "p2=" in host.send("net") and "p2=" in guest.send("net") and "p1=" in third.send("net")), "a third player joins, everybody sees everybody")
        third.send("trainer tp %.1f %.1f %.1f" % (h[1] - 4, h[2] + 5, h[3] + 0.5))
        check(waitFor(lambda: field(third, "streets") == "shared" and int(field(third, "copypeople") or 0) >= 2, 40), "and shares the streets: %s" % third.send("net").split(" streets=")[-1])
        check(waitFor(lambda: int(field(guest, "g2").split(",")[0]) > 0 and int(field(third, "g1").split(",")[0]) > 0), "the two guests stand in each other's game")
        picture("10_three", host, guest, third)
        third.send("net leave")
        check(waitFor(lambda: "p2=" not in guest.send("net")), "the third leaves")

        guest.send("net leave")
        check(waitFor(lambda: "p1=" not in host.send("net")), "the guest leaves")
        time.sleep(1)
        check(guest.send("net").startswith("ok off"), "and has the streets to itself")
        for g in games:
            check(g.send("trainer status").startswith("ok ped="), "the game still runs")
    finally:
        for g in games + [third]:
            g.close()
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
