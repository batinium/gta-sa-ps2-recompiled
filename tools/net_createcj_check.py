#!/usr/bin/env python3
"""Free roam's "Create your CJ" (docs/MULTIPLAYER.md "Free roam") with real hidden games: the first start, skip, pick, save, load, change it later from
the menu, undo, beside a guest who plays on; a story save beside it stays byte for byte.

    python3 tools/net_createcj_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER] [--part one|two|same|looks|all] [--langs en de]

same: both make their CJ at the same spot, each sees only his own. looks: pictures of the screen on a computer and on a phone, sideways and upright, in each language. Exits non-zero when a check fails.
"""
import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from mission_start_check import STOP  # noqa: E402
from net_freeroam_check import CODE, FREE, away, freeroam_arguments, hashes_of_card, in_world, log, look_at, place, press, save_game, status, walk_towards  # noqa: E402
from net_harm_check import Shooter  # noqa: E402
from net_play_check import waitFor  # noqa: E402

PORT = 7845
PED_POOL, PED_STRIDE = 0x66B918, 0x810  # sa_addr.h kPedPoolPtr, kPedPoolStride
ON = dict(FREE, SA_NET_CREATECJ="1")
TORSO, HAIR, LEGS, SHOES, CHEST, HAT = 0, 1, 2, 3, 9, 16


def info(g):
    r = gamectl.reply_fields(g.send("createcj info"), 1)
    r["look"], r["worn"] = ([int(v) for v in r[k].split(",")] for k in ("look", "worn"))
    return r


def createcj_rows(g):
    """the page's rows: label -> number"""
    out = {}
    for part in g.send("createcj state").split(" | ")[1:]:
        n, _, text = part.partition(" ")
        out[text.split(":")[0].strip()] = int(n)
    return out


def select(g, label):
    g.send("createcj sel %d" % createcj_rows(g)[label])
    time.sleep(0.3)


def do(g, label, verb, times=1):
    select(g, label)
    for _ in range(times):
        g.send("createcj " + verb)
        time.sleep(0.3)


def built(g):
    """CJ wears what the page says, and is built"""
    time.sleep(0.7)
    return waitFor(lambda: info(g)["building"] == "0", 15)


def is_open(g):
    return info(g)["up"] == "1" and "open=1" in g.send("createcj state")


def dress_cj(g):
    do(g, "Haircut", "right", 3)
    do(g, "Torso", "right", 4)
    do(g, "Shoes", "left", 2)
    do(g, "Hat", "right", 5)
    do(g, "Left chest", "right", 2)
    do(g, "Muscle", "right", 8)
    do(g, "Fat", "left", 2)
    return built(g)


def one(a, check, picture):
    home = tempfile.mkdtemp(prefix="createcj_data_")
    story = os.path.join(home, "mc0", gamectl.CARD_FOLDER)
    os.makedirs(story)
    with open(os.path.join(story, "1  Into the Country.b"), "wb") as f:
        f.write(b"BLOCK" + bytes(202747))
    before = hashes_of_card(home, "mc0")

    def game(n, **env):
        g = gamectl.HiddenGame(a.exe, a.iso, home, a.port + n, prefix="createcj_", env=dict(ON, **env), keep=a.keep, copy_data=False, work=tempfile.mkdtemp(prefix="createcj_"))
        g.wait()
        return g

    g = game(0)
    try:
        check(waitFor(lambda: is_open(g), 90, 0.3), "a new free roam opens it by itself")
        check(waitFor(lambda: abs(float(info(g)["left"])) < 0.05, 6), "CJ looks at the player")
        time.sleep(1)
        picture("first", g)
        plain = info(g)
        check(plain["look"] == plain["worn"] and plain["first"] == "1", "with CJ as the game has him: %s" % plain["look"])
        at = place(g)
        g.send("key W down")
        time.sleep(1.5)
        g.send("key W up")
        check(away(place(g), at) < 0.3, "CJ stands still")
        check(dress_cj(g), "pieces picked: %s" % info(g)["look"])
        select(g, "Turn CJ")
        time.sleep(1)
        check(built(g) and info(g)["worn"] == info(g)["look"], "and worn: %s" % info(g)["worn"])
        picture("dressed", g)
        select(g, "Left chest")
        check(waitFor(lambda: info(g)["worn"][HAT] != -1 and info(g)["worn"][TORSO] != info(g)["look"][TORSO], 6) and built(g), "a tattoo is seen without the shirt: %s" % info(g)["worn"])
        select(g, "Upper back")
        check(waitFor(lambda: abs(float(info(g)["left"])) < 0.05, 5), "and he shows his back: %s" % info(g)["left"])
        select(g, "Left chest")
        time.sleep(1.5)
        picture("tattoo", g)
        do(g, "Skip", "go")
        check(waitFor(lambda: info(g)["up"] == "0", 15) and built(g), "skipped")
        s = info(g)
        check(s["worn"] == plain["worn"] and s["fat"] == plain["fat"] and s["muscle"] == plain["muscle"], "today's CJ: %s" % s["worn"])
        walk_towards(g, 0.0, 1200)
        check(away(place(g), at) > 1, "he walks: %.1f m" % away(place(g), at))
        picture("skipped", g)

        # later, from the menu
        g.send("menu open")
        time.sleep(1.5)
        check("Create your CJ" in g.send("menu rows"), "F2 has it on its first page")
        picture("f2", g)
        g.send("menu close")
        time.sleep(1)
        g.send("createcj open")
        check(waitFor(lambda: is_open(g), 10) and info(g)["first"] == "0", "opened again")
        check(dress_cj(g), "dressed")
        do(g, "Done", "go")
        check(waitFor(lambda: info(g)["up"] == "0", 10) and built(g), "done")
        mine = info(g)
        check(mine["worn"] == mine["look"] and mine["worn"] != plain["worn"] and float(mine["muscle"]) == 450, "CJ wears it: %s fat %s muscle %s" % (mine["worn"], mine["fat"], mine["muscle"]))
        picture("later", g)
        g.send("createcj open")
        waitFor(lambda: is_open(g), 10)
        do(g, "Hat", "right", 1)
        do(g, "Muscle", "right", 4)
        time.sleep(0.6)
        g.send("overlay press esc")
        check(waitFor(lambda: info(g)["up"] == "0", 10) and built(g) and info(g)["worn"][HAT] != mine["worn"][HAT], "Esc keeps what was picked")
        g.send("createcj open")
        waitFor(lambda: is_open(g), 10)
        kept = info(g)
        do(g, "Legs", "right", 2)
        do(g, "Undo everything", "go")
        check(waitFor(lambda: info(g)["up"] == "0", 15) and built(g) and info(g)["worn"] == kept["worn"], "undo: as he was before it was opened")
        g.send("trainer wanted 2")
        time.sleep(1)
        g.send("createcj open")
        time.sleep(1.5)
        check(info(g)["up"] == "0" and "police" in g.send("createcj info"), "not while the police are after him")
        g.send("trainer wanted 0")
        time.sleep(1)
        check(save_game(g), "the game is saved")
        last = info(g)
        check(hashes_of_card(home, "mc0") == before, "the story card is byte for byte as before")
        check(not STOP.search(log(g)), "no script stopped")
    finally:
        g.close()
    g = game(1)
    try:
        check(in_world(g, 90), "the next start goes on from the save")
        time.sleep(6)
        now = info(g)
        check(now["up"] == "0" and now["waits"] == "0" and "a free roam save goes on" in log(g), "without the screen")
        check(now["worn"] == last["worn"] and abs(float(now["muscle"]) - float(last["muscle"])) < 5, "with the same CJ: %s muscle %s" % (now["worn"], now["muscle"]))
        picture("loaded", g)
        check(hashes_of_card(home, "mc0") == before, "the story card is byte for byte as before")
    finally:
        g.close()
        shutil.rmtree(home, ignore_errors=True)


def shoot_at_guest(host, guest, done, seconds=20, each=1):
    """the host's aimed bullets (rifle, his number is 0) until `done`, asked every `each` seconds; whether they went onto the guest"""
    g = place(guest)
    host.send("trainer weapon 31 300")
    host.send("trainer tp %.1f %.1f %.1f" % (g[0] + 5, g[1], g[2] + 0.5))
    time.sleep(1.5)
    look_at(host, guest)
    time.sleep(0.6)
    gun = Shooter(host, 0)
    gun.start("shoot_%d" % int(time.time()))
    end, aimed = time.time() + seconds, False
    while time.time() < end and not done():
        aimed = gun.onto((g[0], g[1], g[2] + 0.2), each) or aimed
    gun.stop()
    return aimed


def two(a, check, picture):
    wait = dict(ON, SA_NET_WAIT="1", SA_NET_CODE=CODE)
    host = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 2, prefix="createcj_host_", env=dict(wait, SA_NET_HOST=str(a.net_port), SA_NET_PLAYERS="2"), keep=a.keep)
    guest = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 3, prefix="createcj_guest_", env=dict(wait, SA_NET_JOIN="127.0.0.1:%d" % a.net_port), keep=a.keep, start=False)
    try:
        host.wait()
        check(waitFor(lambda: host.send("net").startswith("ok hosting"), 90), "the host's game is open")
        check(waitFor(lambda: is_open(host), 60), "the host makes his CJ too")
        do(host, "Skip", "go")
        waitFor(lambda: info(host)["up"] == "0", 15)
        host.send("net rules 6")  # players can hurt each other
        host.send("trainer neverwanted 1")
        host.send("trainer tp 1481 -1720 13.6")
        guest.start()
        guest.wait()
        check(waitFor(lambda: is_open(guest), 90, 0.3), "a guest who is new makes his CJ first")
        check(waitFor(lambda: "joined id=1" in guest.send("net"), 60), "and is in the game meanwhile")
        time.sleep(4)
        check("tohost=no" in guest.send("freeroam"), "nobody takes him away from the screen")
        dress_cj(guest)
        do(guest, "Start", "go")
        check(waitFor(lambda: info(guest)["up"] == "0", 10) and waitFor(lambda: away(place(host), place(guest)) < 60, 40), "then he goes to the host")
        time.sleep(4)
        look = info(guest)["worn"]
        guest.send("trainer health 77")
        time.sleep(0.5)
        hp = float(status(guest)["hp"])
        guest.send("createcj open")
        check(waitFor(lambda: is_open(guest), 15), "opened beside the host: %s" % guest.send("createcj info")[-60:])
        time.sleep(2)
        at, g = place(host), place(guest)
        picture("host_sees", host)
        began = time.time()
        aimed = shoot_at_guest(host, guest, lambda: time.time() > began + 8, each=20)
        check(aimed, "the host's bullets go onto him")
        guest.send("native 020C %.1ff %.1ff %.1ff 0" % (g[0] + 1, g[1], g[2]))  # an explosion beside him, in his own game
        time.sleep(1)
        check(is_open(guest) and away(place(guest), g) < 0.3, "shots and an explosion: he stands there, %.2f m away" % away(place(guest), g))
        picture("host_shoots", host)
        walk_towards(host, 180.0, 2000)
        check(away(place(host), at) > 1 and host.send("net").startswith("ok hosting"), "the host plays on, %.1f m away" % away(place(host), at))
        do(guest, "Undo everything", "go")
        check(waitFor(lambda: info(guest)["up"] == "0", 15) and built(guest) and info(guest)["worn"] == look, "and he goes on")
        check(abs(float(status(guest)["hp"]) - hp) < 2, "with the health he had before: %s, %.0f" % (status(guest)["hp"], hp))

        # a whole look by one command, without the screen, for checks and helpers
        want = "2,3,1,4,-1,1,-1,-1,-1,-1,-1,-1,-1,1,1,-1,2,-1"
        had = info(guest)
        for wrong in ("1,2", "99999" + want[1:], want + " 5", want + " 5 2000"):
            check(guest.send("createcj wear " + wrong).startswith("err"), "not taken: " + wrong[:12])
        check(guest.send("createcj wear %s 300 800" % want).startswith("ok"), "a whole CJ by one command")
        check(waitFor(lambda: info(guest)["worn"] == [int(v) for v in want.split(",")], 10) and built(guest) and float(info(guest)["muscle"]) == 800 and info(guest)["up"] == "0", "he wears it, without the screen: %s" % info(guest)["worn"])
        picture("worn_by_command", host)
        guest.send("createcj wear %s %s %s" % (",".join(map(str, had["worn"])), had["fat"], had["muscle"]))
        check(waitFor(lambda: info(guest)["worn"] == had["worn"], 10) and built(guest), "and is as before again")

        # no way out of a fight in the street: neither for who is hit nor for who hits; not when the host lets nobody be hurt
        time.sleep(10)
        hurt = lambda had: lambda: float(status(guest)["hp"]) < had - 1  # noqa: E731
        had = float(status(guest)["hp"])
        shoot_at_guest(host, guest, hurt(had))
        check(0 < float(status(guest)["hp"]) < had - 1, "the host's bullets hurt him: %.0f to %s" % (had, status(guest)["hp"]))
        for g, who in ((guest, "who was hit"), (host, "who hit")):
            g.send("createcj open")
            time.sleep(1.5)
            check(info(g)["up"] == "0" and "hurt each other" in g.send("createcj info"), "%s cannot go to the screen: %s" % (who, g.send("createcj info")[-80:]))
        time.sleep(10)
        guest.send("createcj open")
        check(waitFor(lambda: is_open(guest), 10), "ten seconds later he can")
        do(guest, "Undo everything", "go")
        waitFor(lambda: info(guest)["up"] == "0", 15)
        time.sleep(1)
        guest.send("trainer health 100")
        time.sleep(0.5)
        had = float(status(guest)["hp"])
        shoot_at_guest(host, guest, hurt(had))
        check(0 < float(status(guest)["hp"]) < had - 1, "hurt again: %.0f to %s" % (had, status(guest)["hp"]))
        host.send("net rules 4")
        time.sleep(1)
        guest.send("createcj open")
        check(waitFor(lambda: is_open(guest), 5), "and at once when nobody can be hurt")
        check(not STOP.search(log(host)) and not STOP.search(log(guest)), "no script stopped")
    finally:
        guest.close()
        host.close()


def copy_drawn(g):
    """is the other player's copy drawn here (CEntity's visible bit, sa_addr.h kEntVisible); None: there is no copy"""
    def u32(addr):
        return int.from_bytes(bytes.fromhex(g.send("peek 0x%x 4" % addr).split()[1]), "little")

    m = re.search(r" g\d=(\d+),", g.send("net"))
    if not m or m[1] == "0":
        return None
    return bool(u32(u32(u32(PED_POOL)) + (int(m[1]) >> 8) * PED_STRIDE + 0x1C) & 0x80)


def same_spot(a, check, picture):
    """two new players begin together: one spot for both"""
    wait = dict(ON, SA_NET_WAIT="1", SA_NET_CODE=CODE)
    host = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 2, prefix="createcj_host_", env=dict(wait, SA_NET_HOST="127.0.0.1:%d" % a.net_port, SA_NET_PLAYERS="2"), keep=a.keep)
    guest = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 3, prefix="createcj_guest_", env=dict(wait, SA_NET_JOIN="127.0.0.1:%d" % a.net_port), keep=a.keep)
    try:
        host.wait()
        guest.wait()
        check(waitFor(lambda: is_open(host) and is_open(guest), 120), "both make their CJ")
        check(waitFor(lambda: copy_drawn(host) is not None and copy_drawn(guest) is not None, 60), "each has the other's copy")
        time.sleep(5)
        for g, who in ((host, "host"), (guest, "guest")):
            seen = []
            for _ in range(30):
                seen.append(copy_drawn(g))
                time.sleep(0.1)
            check(not any(seen) and None not in seen, "the %s sees his own CJ alone (the other drawn in %d of 30 looks)" % (who, sum(map(bool, seen))))
            picture("same_%s" % who, g)
        do(host, "Start", "go")
        check(waitFor(lambda: info(host)["up"] == "0" and copy_drawn(host), 15), "the host's page closes: the other is there again")
        host.send("trainer tp 2491 -1660 13.4")
        check(waitFor(lambda: copy_drawn(guest), 15), "the host walks off: the guest sees him, his page still open")
        check(is_open(guest), "(it is)")
    finally:
        guest.close()
        host.close()


SHAPES = {"pc": ("1600x900", {}), "sideways": ("2400x1080", {"SA_UI_TOUCH": "1", "SA_UI_DPI": "400"}), "upright": ("1080x2400", {"SA_UI_TOUCH": "1", "SA_UI_DPI": "400"})}


def by_finger(g, check, shape):
    """the arrows of a row, and its name"""
    n = createcj_rows(g)["Muscle"]
    select(g, "Muscle")
    time.sleep(0.5)
    place_of = dict(p.strip().split(" ", 1) for p in g.send("createcj places").split(" | ")[1:])
    if not check(str(n) in place_of, "%s: the row is on the screen" % shape):
        return
    x, y = (float(v) for v in place_of[str(n)].split(","))
    wide = 0.24 if shape == "sideways" else 0.45  # half of the page
    had = float(info(g)["muscle"])
    for at, more in ((x + wide * 0.86, 50), (x + wide * 0.35, -50)):
        g.send("touch down 0 %.4f %.4f" % (at, y))
        time.sleep(0.15)
        g.send("touch up 0 %.4f %.4f" % (at, y))
        time.sleep(0.8)
        now = float(info(g)["muscle"])
        check(now == had + more, "%s: a tap on an arrow: muscle %.0f to %.0f" % (shape, had, now))
        had = now


def pictures_of(a, check, picture):
    for n, (shape, (size, env)) in enumerate(SHAPES.items()):
        g = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 4 + n, prefix="createcj_looks_", env=dict(ON, PS2X_HIDDEN_WINDOW=size, PS2X_CAPTURE_SIZE=size, **env), keep=a.keep)
        try:
            g.wait()
            check(waitFor(lambda: is_open(g), 90, 0.3), "%s: it opens" % shape)
            g.send("trainer time 12 0 freeze")
            g.send("trainer weather 1")
            dress_cj(g)
            at = [createcj_rows(g)[k] for k in ("Start", "Haircut", "Shoes", "Muscle", "Upper back")]
            if env:
                by_finger(g, check, shape)
            for lang in a.langs:
                g.send("i18n lang %s" % lang)
                for name, row in zip(("top", "hair", "shoes", "body", "tattoo"), at):
                    g.send("createcj sel %d" % row)
                    waitFor(lambda: abs(float(info(g)["left"])) < 0.05, 5)
                    time.sleep(1.2)
                    picture("%s_%s_%s" % (shape, lang, name), g)
                g.send("createcj sel %d" % (at[1] + 1))
                time.sleep(0.4)
                g.send("createcj go")
                time.sleep(1.5)
                picture("%s_%s_list" % (shape, lang), g)
                g.send("createcj back")
                time.sleep(0.5)
        finally:
            g.close()


def main():
    def own(ap):
        ap.add_argument("--part", choices=("one", "two", "same", "looks", "all"), default="all")
        ap.add_argument("--net-port", type=int, default=PORT)
        ap.add_argument("--langs", nargs="*", default=["en", "de"])

    a, check, picture = freeroam_arguments(__doc__, 49510, own)
    for name, part in (("one", one), ("two", two), ("same", same_spot), ("looks", pictures_of)):
        if a.part in (name, "all"):
            part(a, check, picture)
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
