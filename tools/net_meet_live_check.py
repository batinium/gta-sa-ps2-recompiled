#!/usr/bin/env python3
"""Friends in different homes, with real hidden games (docs/MULTIPLAYER.md "Join with the code alone"): a host, a guest and the real server
code (server/meeting/node.mjs) on this computer. Through the Multiplayer page: the choice "Who can find this game?" and what it explains once,
the code, whose game it is, the yes, playing; the host's message and its yes, kick, block and unblock, the lock, a new code; a
vote to kick, with a third player who has no game (tests/net/net_test.cpp); a server that is gone; and a game without a meeting point, which shows nothing of all this and asks nobody.

    python3 tools/net_meet_live_check.py --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER] [--phone] [--real]

--real asks the players' own server and STUN instead, about thirty requests: only by hand, after a change there. Needs Node. Two real networks are not shown here: docs/MULTIPLAYER.md has that test. The rules without a game: tools/net_meet_check.py.
Exits non-zero when a check fails.
"""
import re
import socket
import subprocess
import sys
import os
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import headless  # noqa: E402
import net_check  # noqa: E402
from net_meet_check import MeetingPoint  # noqa: E402
from net_play_check import field, firstPage, page, row, shotsArguments, together, waitFor  # noqa: E402


class Stun:
    """tells who asks its own address (RFC 8489), as stun.cloudflare.com does"""

    def __init__(self):
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(("127.0.0.1", 0))
        self.port, self.asked = self.s.getsockname()[1], 0
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            d, (ip, port) = self.s.recvfrom(600)
            if len(d) == 20 and d[:2] == b"\0\1":
                self.asked += 1
                cookie = d[4:8]
                at = bytes(a ^ b for a, b in zip(port.to_bytes(2, "big") + socket.inet_aton(ip), cookie[:2] + cookie))
                self.s.sendto(b"\1\1\0\x0c" + d[4:20] + b"\0\x20\0\x08\0\1" + at, (ip, port))


def main():
    a, check = shotsArguments(__doc__, 49500)
    stun, point = Stun(), None if a.real else MeetingPoint(49520)
    url = re.search(r'kMeetAddress = "([^"]*)"', open(os.path.join(os.path.dirname(__file__), "..", "src", "net", "meet_address.h"), encoding="utf-8").read()).group(1) if a.real else point.url
    env = {"SA_NET_MEET": url, "SA_NET_STUN": "127.0.0.1:%d" % stun.port, "SA_NET_FIND_PORT": "49530", "SA_NET_OPEN": "0"}  # (as players have it: the host is asked)
    if a.phone:
        env.update(SA_UI_TOUCH="1", SA_UI_DPI="400", PS2X_HIDDEN_WINDOW="2400x1080", PS2X_CAPTURE_SIZE="2400x1080")

    def game(i, name, **more):
        return gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="net_meet_%s_" % name, save=a.save, env=dict(env, **more))

    host, guest = games = [game(0, "host"), game(1, "guest")]

    def state(g):
        return g.send("mppage state")

    def picture(name, g):
        if a.shots:
            g.send("screenshot %s" % os.path.join(a.shots, name + ".png"))
            time.sleep(0.5)

    def says(g, text, seconds=20.0):
        return waitFor(lambda: text in state(g), seconds) or bool(print("       " + state(g)))

    def codeNow():
        return row(host, "Join code").split(" [")[0]  # behind it: how long it is good

    def look(code):
        guest.send("mppage open")
        guest.send("net look " + code)

    def joins(code):
        """the guest looks the code up and says yes, on the page"""
        look(code)
        return says(guest, "Do you want to join this game?") and page(guest, "Join")

    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer god on", "mppage open")
        time.sleep(1)

        # ---- the host chooses ----
        picture("1_page", guest)
        check(row(host, "Who can find this game?") == "Only this network", "a game is for the own network only until the player chooses otherwise")
        check(row(host, "Trainer and cheats") == "Off for everybody" and row(host, "Ask me before somebody joins") == "On", "the trainer is off, and the host is asked before somebody joins")
        first = codeNow()
        page(host, "Start the game")
        check(says(host, "Your game is open") and "meet=off requests=0" in host.send("net") and stun.asked == 0, "hosting like that asks nobody on the internet")
        page(host, "Who can find this game?")
        check(says(host, "Please read this once"), "the first time it explains what friends on the internet means")
        picture("2_explain", host)
        check("requests=0" in host.send("net"), "and does nothing before the answer")
        page(host, "Continue")
        check(waitFor(lambda: "meet=open" in host.send("net")), "after Continue the game is at the meeting point: %s" % host.send("net").split(" meet=")[-1][:40])
        code = codeNow()
        check(re.fullmatch(r"[2-9A-Z]{4}-[2-9A-Z]{4}-[2-9A-Z]{4}", code) and not code.startswith(first), "with a code of twelve letters (%s, before %s)" % (code, first))
        page(host, "Invite a friend")
        check("Share this only with friends you trust | " in re.sub(r" \| \d+ ", " | ", state(host)), "and the warning beside it")
        picture("3_host", host)
        time.sleep(0.5)
        page(host, "Who can find this game?")
        time.sleep(1)
        check("meet=off" in host.send("net") and "Please read" not in state(host), "back to the own network: the room is gone")
        check(re.fullmatch(r"[2-9A-Z]{4}-[2-9A-Z]{4}", codeNow()), "and the code is a short new one at once (%s)" % codeNow())
        look(code)
        check(says(guest, "No game with this code is open now"), "a guest with the code reads that no such game is open")
        page(guest, "Cancel")
        page(host, "Who can find this game?")
        check(waitFor(lambda: "meet=open" in host.send("net")), "and on again, without explaining it twice")
        old, code = code, codeNow()
        check(re.fullmatch(r"[2-9A-Z]{4}-[2-9A-Z]{4}-[2-9A-Z]{4}", code) and code != old, "with a new code of twelve letters (%s)" % code)

        # ---- the guest ----
        page(guest, "Join with a code")
        time.sleep(0.5)
        picture("4_code", guest)
        guest.send("overlay close textform")
        look("ABCD2345")
        check("too short" in guest.send("net look ABCD2345"), "a code of eight is told to be too short")
        look(code)
        check(says(guest, "Do you want to join this game?") and "Players: 1 of 4" in state(guest) and "Only join people you trust" in state(guest) and "can see your internet address" in state(guest), "the guest reads whose game it is, how many play, and that the addresses are seen")
        picture("5_confirm", guest)
        received = int(field(host, "received") or 0)
        time.sleep(3)
        check("phase=0" in state(guest) and int(field(host, "received") or 0) - received <= 2, "nothing has gone to the host's game before the yes")
        host.send("mppage close")
        page(guest, "Join")
        card = lambda: host.send("askcard")
        check(waitFor(lambda: "up=1 leads=1" in card(), 25) and waitFor(lambda: " to let you in" in state(guest)), "after Join the host gets a message over the game, the guest reads: %s" % state(guest).split(" | ")[0][-60:])
        time.sleep(1)
        picture("15_wants_in", host)
        picture("16_waits", guest)
        guest.send("mppage close")
        check(waitFor(lambda: "up=1 leads=1" in guest.send("askcard")), "with its page closed the guest reads over the game that it waits")
        time.sleep(9)
        check("up=1" in guest.send("askcard"), "and it stays there")
        picture("16b_waits_in_game", guest)
        guest.send("mppage open")
        check(waitFor(lambda: "up=0" in guest.send("askcard")) and waitFor(lambda: " to let you in" in state(guest)), "its page says it instead when it is open")
        guest.run("key BACKSPACE down", "key BACKSPACE up")
        check(waitFor(lambda: "closed" in state(guest)), "Backspace leaves the page")
        guest.send("mppage open")
        for button in ("20", "80"):  # D-pad right and left, which answer the other cards
            host.run("padchord hold " + button)
            time.sleep(0.4)
            host.run("padchord hold 0")
        check("up=1" in card() and field(host, "players") == "1" and "closed" in state(host), "no button of the pad answers it by accident")
        if a.phone:
            x, y = re.search(r"yes=([\d.]+),([\d.]+)", card()).groups()
            host.send("touch down 1 %s %s" % (x, y))
            time.sleep(0.1)
            host.send("touch up 1 %s %s" % (x, y))
            check(waitFor(lambda: "wants to join" in state(host)), "a tap on it opens the page at the question")
        else:
            host.send("mppage open")
        check(says(host, "wants to join") and waitFor(lambda: "up=0" in card()), "with the page open the message goes")
        picture("17_question", host)
        host.send("mppage close")
        check(waitFor(lambda: "up=1 leads=1" in card()), "the page closed without an answer: the message is back")
        host.send("mppage open")
        time.sleep(1)
        page(host, "Let ")
        check(says(guest, "You are in") and field(host, "players") == "3", "after the host's yes it is in")
        check(waitFor(lambda: "up=0" in guest.send("askcard")), "and the guest's message is gone")
        check("multiplayer" in guest.send("quicksave") and "multiplayer" in host.send("quicksave"), "nobody can quick save while they play together")
        page(host, "Invite a friend")
        check(re.search(r"good for (59|60) min", state(host)), "the host reads how long the code is good")
        firstPage(host)
        check(waitFor(lambda: field(guest, "time")[:2] == field(host, "time")[:2]), "and plays along: it has the host's time")
        requests = re.search(r"requests=(\d+)", guest.send("net")).group(1)
        check(int(requests) <= 8, "the guest has asked the meeting point %s times" % requests)
        picture("6_host_players", host)

        # ---- the host's door ----
        guest_name = re.search(r" \| \d+ (\w+ #[0-9A-F]{4})", state(host))
        check(guest_name, "the host sees the guest's name with a sign: %s" % (guest_name and guest_name.group(1)))
        page(host, guest_name.group(1))
        picture("7_player", host)
        page(host, "Kick")
        check(says(guest, "The host has removed you from the game"), "kicked: the guest reads it")
        time.sleep(61)  # a kick holds for a minute
        joins(code)
        check(waitFor(lambda: "asks=" in host.send("net"), 25) and says(guest, " to let you in") and says(host, "wants to join"), "who was kicked is asked for again")
        time.sleep(1)
        picture("8_ask", host)
        page(host, "Let ")
        check(says(guest, "You are in"), "after the host's yes it is in")

        # ---- a new code: the old one leads nowhere ----
        guest.send("net leave")
        waitFor(lambda: "1 of 4" in state(host))  # (its row goes, the others move up)
        page(host, "Lock the game")
        check(row(host, "Lock the game") == "On", "the game can be locked")
        page(host, "New code")
        new = codeNow()
        check(new != code and waitFor(lambda: "meet=open" in host.send("net")), "a new code (%s)" % new)
        look(code)
        check(says(guest, "No game with this code is open now"), "the old one opens nothing")
        page(guest, "Cancel")
        joins(new)
        check(says(guest, "You are in", 30), "with the new one the guest is in, the lock keeps out only who was never here")
        page(host, "Lock the game")

        # ---- a vote to kick: a third player ----
        at = "127.0.0.1:%s" % row(host, "Your address").split(":")[-1]
        tester = headless.build_test("net_check", net_check.SOURCES, **net_check.BUILD)
        version = field(host, "version")

        def third(name, *more):
            return subprocess.Popen([tester, "guest", at, new.replace("-", ""), name, version, *more], stdout=subprocess.PIPE, text=True)

        def letIn(name):
            check(waitFor(lambda: "Let %s" % name in state(host), 25), "%s has to be let in too" % name)
            time.sleep(1)
            page(host, "Let %s" % name)

        # ---- an hour later: the code runs out, but not while somebody waits for the yes ----
        ryder = third("Ryder")
        waitFor(lambda: "Let Ryder" in state(host), 25)
        host.send("net codeage 3700")
        time.sleep(4)
        check(codeNow().startswith(new), "somebody is waiting for the yes: the code does not change now")
        letIn("Ryder")
        check(waitFor(lambda: "Ryder" in state(guest), 10) and codeNow().startswith(new), "and not before it is in")
        check(waitFor(lambda: not codeNow().startswith(new), 25), "then it does: %s" % codeNow())
        picture("18_new_code", host)
        old, new = new, codeNow()
        check(field(host, "players") == field(guest, "players") and "You are in" in state(guest) and waitFor(lambda: "meet=open" in host.send("net")), "who is in plays on, and friends can come with the new one")
        late = subprocess.run([tester, "guest", at, old.replace("-", ""), "Late", version], stdout=subprocess.PIPE, text=True, timeout=40).stdout
        check("This code has run out" in late, "the old one: %s" % late.strip()[-80:])
        check(waitFor(lambda: "Ryder" in state(guest), 25), "three players: the guest sees the third one")
        host.send("mppage close")
        page(guest, "Ryder")
        time.sleep(0.5)
        page(guest, "Vote to kick")
        check(waitFor(lambda: "You have voted" in state(guest)), "the guest asks for a vote, and has said yes with it")
        picture("12_vote_message", host)
        host.send("mppage open")
        check(says(host, "wants to kick Ryder"), "the host reads who wants to kick whom")
        picture("13_vote", host)
        page(host, "Yes, kick Ryder")
        ended = ryder.communicate(timeout=20)[0]
        check("The players voted to kick you" in ended and waitFor(lambda: "Ryder" not in state(guest)), "two of two: kicked, and it reads why")
        ended = third("Ryder").communicate(timeout=40)[0]
        check("The players voted to kick you" in ended, "not back at once")
        smoke = third("Smoke", field(guest, "id"))
        letIn("Smoke")
        check(says(guest, "The others vote whether to kick you", 30) and "Yes, kick" not in state(guest), "a vote about the guest: it is told, and has no vote")
        picture("14_vote_target", guest)
        page(host, "No, ")
        check(waitFor(lambda: "whether to kick" not in state(guest)) and "You are in" in state(guest), "a no: it stays")
        smoke.kill()
        check(waitFor(lambda: field(host, "players") == "3", 30), "the third one is gone")

        # ---- the server goes away; the rest by address ----
        if point:
            point.stop()
            time.sleep(20)
            check(field(guest, "players") == "3" and "Your game is open" in state(host), "without the meeting point the two play on")
        picture("9_server_gone", host)
        at = "127.0.0.1:%s" % row(host, "Your address").split(":")[-1]

        def again():
            guest.send("net leave")
            guest.send("net join %s %s" % (at, new.replace("-", "")))

        again()
        check(says(guest, "You are in"), "and joining by address works as always")
        tag = re.search(r" \| \d+ (\w+ #[0-9A-F]{4})", state(host)).group(1)
        check(tag == guest_name.group(1), "the host sees the same sign as the first time (%s)" % tag)
        page(host, tag)
        page(host, "Block")
        check(says(guest, "The host has blocked you"), "blocked: the guest reads it")
        again()
        check(says(guest, "The host has blocked you"), "and stays out")
        page(host, "Blocked players")
        picture("10_blocked", host)
        check(tag in state(host), "the block list shows the same name and sign")
        page(host, tag)
        check("Blocked players" not in state(host), "unblocked: the list is empty")
        again()
        check(waitFor(lambda: "asks=" in host.send("net"), 25), "it may ask again")
        page(host, "Not ")
        check(says(guest, "The host said no"), "no: the guest reads it")
    finally:
        for g in games:
            g.close()
        if point:
            point.stop()

    # ---- no meeting point: as if it did not exist ----
    asked = stun.asked
    plain = gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + 2, keep=a.keep, prefix="net_meet_plain_", save=a.save, env={"SA_NET_FIND_PORT": "49530"})
    try:
        plain.boot()
        plain.send("mppage open")
        time.sleep(1)
        picture("11_plain", plain)
        text = state(plain)
        page(plain, "Host a game")
        text += state(plain)
        check("Who can find" not in text and "Join with a code" not in text and re.fullmatch(r"[2-9A-Z]{4}-[2-9A-Z]{4}", row(plain, "Join code").split(" [")[0]), "no address for a meeting point: no choice, no button, a code of eight")
        page(plain, "Start the game")
        time.sleep(5)
        check(says(plain, "Your game is open") and "meet=off requests=0" in plain.send("net") and stun.asked == asked, "and nobody is asked anything")
    finally:
        plain.close()
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
