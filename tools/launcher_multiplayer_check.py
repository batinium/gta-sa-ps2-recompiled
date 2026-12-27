#!/usr/bin/env python3
"""The launcher's Multiplayer panel (docs/LAUNCHER.md "Multiplayer"), driven like a mouse without a window: what Start and host /
Start and join give the game, that Play never carries any of it, the invite that is copied and shared, pasted and typed invites,
"Start without mods", where the friends are (with and without a meeting point), the games in the home network (stand-ins on this computer, away from a real game's port), "Check connection",
and the button's place on Home in every language.

    python3 tools/launcher_multiplayer_check.py [path/to/GTASALauncher] [--keep DIR]

The game is a stand-in that writes down its environment. Everything runs on a scratch data home with made-up addresses; the real
clipboard and the system's share menu are never touched (SA_LAUNCHER_TEST_COPY / _CLIPBOARD / _SHARE). macOS and Linux.
"""
import http.server
import os
import threading
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402
from net_reach_check import StandIn  # noqa: E402

keep = lh.pop_option(sys.argv, "--keep")
EXE = lh.launcher_exe()
check = gamectl.Checks()
failures = check.fails
PHONE = ["--caps", "mobile", "--touch", "--safe-area", "47,0,34,0"]
LANGS = ["en"] + [l[:-5] for l in sorted(os.listdir(os.path.join(lh.ROOT, "launcher", "lang"))) if l.endswith(".lang") and l != "en.lang"]
INVITE = "Join my San Andreas game (version {})\nAddress: 192.168.1.20:7777 or 100.101.102.103:7778\nCode: ABCD2345"
VERSION = open(os.path.join(lh.ROOT, "VERSION"), encoding="utf-8").read().split()[0]


class Run:
    """One scratch data home with a stand-in game; run() is one launcher run."""

    def __init__(self, work, name):
        self.work, self.n = os.path.join(work, name), 0
        os.makedirs(self.work)
        self.env = lh.scratch_env(self.work, SA_LAUNCHER_SAVE_SETTINGS="1")
        self.home = self.env["SA_HOME"]
        for k in [k for k in self.env if (k.startswith("SA_NET_") and k != "SA_NET_MEET") or k == "SA_MODS"]:
            del self.env[k]
        self.told = os.path.join(self.work, "game_env.txt")
        self.asked = os.path.join(self.work, "asked.txt")
        with open(os.path.join(self.home, "launcher.ini"), "w") as f:
            f.write("played_without_fix = 99\n")  # the stand-in has no build number: Play would first offer a new build
        game = os.path.join(self.home, "sa")
        with open(game, "w") as f:
            f.write('#!/bin/sh\nif [ "$1" = --ask-firewall ]; then echo asked >> "%s"; sleep ${TEST_ANSWER:-0}; echo answered >> "%s"; exit 0; fi\n' % (self.asked, self.asked))
            f.write('echo started >> "%s"\n' % self.asked)
            f.write('env > "%s.part" && mv "%s.part" "%s"\n' % (self.told, self.told, self.told))
        os.chmod(game, 0o755)

    def run(self, screen, script="", wait=1.0, size="1100x1000", args=(), **env):
        self.n += 1
        out = os.path.join(self.work, "run%02d" % self.n)
        cmd = [EXE, "--screenshot", out + ".png", "--screen", screen, "--demo", "playable", "--size", size, "--wait", str(wait), "--hits", out + ".hits"] + list(args)
        if script:
            cmd += ["--touch-script", script]
        r = subprocess.run(cmd, env=dict(self.env, **env), capture_output=True, text=True, timeout=300, cwd=self.work)
        if r.returncode:
            failures.append(f"{screen}: the launcher failed ({r.returncode}): {r.stderr.strip()[:200]}")
            return []
        return lh.read_hits(out + ".hits")

    def click(self, screen, labels, type_text=None, **kw):
        """Clicks the widgets `labels` one after the other; type_text goes in after the first of them."""
        script, t = "", 1.0
        before = {n: self.read(n) for n in ("sa.ini", "launcher.ini")}
        for i, label in enumerate(labels):
            self.restore(before)
            hits = self.run(screen, script, t + 0.3, **kw)
            h = lh.find_hit(hits, "Paste" if label == "#mp-invite" else label)
            if h is None:
                check(False, f"{screen}: {label!r} is there and takes a click")
                return []
            x, y = lh.center(h)
            if label == "#mp-invite":  # a text field is not in the hits: it is left of the button
                x = round(h.x - 60)
            script = lh.join(script, lh.tap(x, y, t, hover=True))
            t += 0.5
            if i == 0 and type_text:
                script = lh.join(script, f"t:{type_text}@{t:g}")
                t += 0.5
        if os.path.exists(self.told):  # (the looks before the last click start nothing, but be sure)
            os.remove(self.told)
        self.restore(before)
        return self.run(screen, script, t + 1.0, **kw)

    def read(self, name):
        path = os.path.join(self.home, name)
        if not os.path.isfile(path):
            return None
        with open(path, "rb") as f:
            return f.read()

    def restore(self, files):
        """The settings as they were before a look clicked its way to the next widget."""
        for name, data in files.items():
            path = os.path.join(self.home, name)
            if data is not None:
                with open(path, "wb") as f:
                    f.write(data)
            elif os.path.exists(path):
                os.remove(path)

    def game_env(self, wait=20.0):
        """The multiplayer variables and SA_MODS the stand-in got; None when no game was started (not_started() asks that)."""
        end = time.time() + wait  # a busy computer takes seconds to start a shell; the answer ends the wait
        while time.time() < end:
            if os.path.isfile(self.told):
                with open(self.told, encoding="utf-8", errors="replace") as f:
                    pairs = [l.rstrip("\n").split("=", 1) for l in f if "=" in l]
                return {k: v for k, v in pairs if (k.startswith("SA_NET_") and k != "SA_NET_MEET") or k == "SA_MODS"}
            time.sleep(0.05)
        return None

    def not_started(self):
        return self.game_env(wait=2.0) is None

    def ini(self, name):
        lines = (self.read(name) or b"").decode("utf-8").splitlines()
        return dict(l.strip().split("=", 1) for l in lines if "=" in l and not l.startswith("#"))


def check_starts(work):
    r = Run(work, "host")
    r.click("home", ["Multiplayer", "Host a game", "#mp-more", "3", "Start and host"])
    got, code = r.game_env(), r.ini("sa.ini").get("net.code", "")
    check(bool(re.fullmatch("[2-9A-HJKMNP-Z]{8}", code)), "a join code is made once and kept in sa.ini (net.code)")
    check(got == {"SA_NET_HOST": "7777", "SA_NET_PLAYERS": "3", "SA_NET_CODE": code, "SA_NET_WAIT": "1", "SA_NET_FREEROAM": "1"}, f"Start and host gives the game {sorted(got or {})}")
    check(r.ini("sa.ini").get("net.players") == "3", "how many play is kept for the game's own page (net.players)")
    r.click("sheet:multiplayer-host", ["#mp-more", "8", "Start and host"])
    check((r.game_env() or {}).get("SA_NET_PLAYERS") == "8" and r.ini("sa.ini").get("net.players") == "8", "eight players, the most there can be")
    r.click("home", ["Play"])
    check(r.game_env() == {}, "a normal Play after it carries nothing of it")
    r.click("home", ["Play"], SA_NET_HOST="7777", SA_NET_CODE="ABCD2345", SA_NET_PLAYERS="3", SA_NET_WAIT="1", SA_NET_FREEROAM="1", SA_MODS="0")
    check(r.game_env() == {}, "nor does Play in a launcher the game brought back (its environment is inherited)")
    r.click("home", ["Play"], SA_MODS="0")
    check(r.game_env() == {"SA_MODS": "0"}, "SA_MODS=0 that the player set stays")

    r.click("sheet:multiplayer-host", ["#mp-more", "#mp-without-mods", "Start and host"])
    got = r.game_env() or {}
    check(got.get("SA_MODS") == "0" and got.get("SA_NET_CODE") == code, "Start without mods adds SA_MODS=0, the code stays the same")
    check(r.ini("launcher.ini").get("mp_without_mods") == "1", "the switch is remembered")
    r.click("home", ["Play"])
    check(r.game_env() == {}, "Play still has its mods then")
    r.click("sheet:multiplayer-host", ["#mp-more", "My story save", "Start and host"])
    got = r.game_env() or {}
    check("SA_NET_FREEROAM" not in got and got.get("SA_NET_HOST") == "7777", "My story save starts the game without free roam")
    check(r.ini("launcher.ini").get("mp_own_save") == "1", "and is remembered")
    r.click("sheet:multiplayer-host", ["#mp-more", "Free roam", "Start and host"])
    check((r.game_env() or {}).get("SA_NET_FREEROAM") == "1", "Free roam again")
    r.click("sheet:multiplayer-host", ["New code"])
    check(r.ini("sa.ini").get("net.code") not in ("", None, code), "New code makes another one")

    r = Run(work, "open")
    with open(os.path.join(r.home, "sa.ini"), "w") as f:
        f.write("# mine\ndefaults.version=99\nnet.code=off\nnet.players=2\naudio.volume=70\n")
    r.click("sheet:multiplayer", ["Host a game", "Start and host"])
    check(r.game_env() == {"SA_NET_HOST": "7777", "SA_NET_PLAYERS": "2", "SA_NET_WAIT": "1", "SA_NET_FREEROAM": "1"}, "a code switched off in the game stays off")
    check(r.ini("sa.ini").get("net.code") == "off" and r.ini("sa.ini").get("audio.volume") == "70", "and the player's other settings are untouched")

    # Windows' firewall question (a made-up answer of the rules here): the game's program opens the port alone first, then the game starts. Once
    def questions():
        return steps().count("asked")

    def steps():
        """what the stand-in was started for, in order"""
        return open(r.asked).read().split() if os.path.isfile(r.asked) else []

    r = Run(work, "firewall")
    for state, name in ((1, "open"), (3, "blocked"), (4, "blocked in one network")):
        r.click("sheet:multiplayer-host", ["Start and host"], SA_LAUNCHER_TEST_FIREWALL=str(state))
        check(questions() == 0 and (r.game_env() or {}).get("SA_NET_HOST") == "7777", f"the firewall is {name}: the game starts at once")
    ask = {"SA_LAUNCHER_TEST_FIREWALL": "2"}
    r.click("sheet:multiplayer-host", ["Start and host"], SA_ASK_FIREWALL="0", **ask)
    check(questions() == 0 and (r.game_env() or {}).get("SA_NET_HOST") == "7777", "SA_ASK_FIREWALL=0: no question, the game starts")
    r = Run(work, "firewall-wait")
    r.click("sheet:multiplayer-host", ["Start and host"], TEST_ANSWER="1", **ask)
    r.game_env()  # (waits for the game)
    check(steps() == ["asked", "answered", "started"], f"Windows has not asked yet: its question comes first, the game waits for the answer {steps()}")
    check(r.ini("launcher.ini").get("asked_firewall"), "and the flag is saved")
    r = Run(work, "firewall-answered")
    r.click("sheet:multiplayer-host", ["Start and host"], **ask)
    check(questions() == 1 and (r.game_env() or {}).get("SA_NET_HOST") == "7777", "answered: the game starts by itself")
    r.click("sheet:multiplayer-host", ["Start and host"], **ask)
    check(questions() == 1 and (r.game_env() or {}).get("SA_NET_HOST") == "7777", "the second time there is no question")


def check_joins(work):
    r = Run(work, "join")
    r.click("sheet:multiplayer-join", ["Paste", "Start and join"], SA_LAUNCHER_TEST_CLIPBOARD=INVITE.format(VERSION))
    want = {"SA_NET_JOIN": "192.168.1.20:7777,100.101.102.103:7778", "SA_NET_CODE": "ABCD2345", "SA_NET_WAIT": "1", "SA_NET_FREEROAM": "1"}
    check(r.game_env() == want, "Paste invite, Start and join: both addresses in the invite's order, and the code")
    ini = r.ini("sa.ini")
    check(ini.get("net.address") == "192.168.1.20:7777" and ini.get("net.joincode") == "ABCD2345", "the game's own page finds address and code (net.address, net.joincode)")
    r.click("sheet:multiplayer-join", ["Start and join"])
    check((r.game_env() or {}).get("SA_NET_JOIN") == "192.168.1.20:7777", "the friend of last time is still filled in")

    for what, text, address, code in (
            ("typed with a dash", "10.1.2.3 abcd-2345", "10.1.2.3:7777", "ABCD2345"), ("typed in two halves, with a port", "10.1.2.3:7780 ABCD 2345", "10.1.2.3:7780", "ABCD2345"),
            ("an address alone", "10.1.2.3", "10.1.2.3:7777", None)):
        r = Run(work, what.split(",")[0].replace(" ", "-"))
        r.click("sheet:multiplayer-join", ["#mp-invite", "Start and join"], type_text=text)
        got = r.game_env() or {}
        check(got.get("SA_NET_JOIN") == address and got.get("SA_NET_CODE") == code, what)

    r = Run(work, "chat")
    chat = '[21:04] pickle: "' + INVITE.format(VERSION).replace("\n", " ") + '" :) see you'
    r.click("sheet:multiplayer-join", ["Paste", "Start and join"], SA_LAUNCHER_TEST_CLIPBOARD=chat)
    check((r.game_env() or {}).get("SA_NET_CODE") == "ABCD2345", "an invite out of a chat, in one line with words around it")
    # a code alone, for a friend in another home: only with a meeting point (src/net/meet_address.h)
    meet = {"SA_NET_MEET": "https://meet.example.com"}
    r = Run(work, "code-alone")
    r.click("sheet:multiplayer-join", ["#mp-invite", "Start and join"], type_text="abcd-2345-efgh", **meet)
    check(r.not_started() and r.ini("sa.ini").get("net.online") is None, "a code of twelve alone: first, once, what the players see of each other")
    hits = r.click("sheet:multiplayer-join", ["#mp-invite", "Start and join", "#mp-back"], type_text="abcd-2345-efgh", **meet)
    check(r.not_started() and lh.find_hit(hits, "Start and join") is not None and lh.find_hit(hits, "Paste") is not None, "the way back from there is the join page, with the code still in it")
    r.click("sheet:multiplayer-join", ["#mp-invite", "Start and join", "Start and join"], type_text="abcd-2345-efgh", **meet)
    got = r.game_env() or {}
    check(got.get("SA_NET_JOIN") == "meet" and got.get("SA_NET_CODE") == "ABCD2345EFGH" and "net.address" not in r.ini("sa.ini"), "then the game looks the friend up")
    r.click("sheet:multiplayer", ["Join a game", "Start and join"], **meet)
    check((r.game_env() or {}).get("SA_NET_JOIN") == "meet", "the second time nothing is asked, and the code is still there")
    r = Run(work, "code-alone-off")
    start = lh.find_all(r.click("sheet:multiplayer-join", ["Paste"], SA_LAUNCHER_TEST_CLIPBOARD="ABCD-2345-EFGH", SA_NET_MEET="0"), "Start and join", enabled=False)
    check(bool(start) and not any(h.on for h in start), "without a meeting point a code alone is no invite")
    hits = r.click("sheet:multiplayer", ["Host a game"], SA_NET_MEET="0")
    check(lh.find_hit(hits, "Start and host") is not None and not lh.find_all(hits, "Somewhere else", enabled=False) and not lh.find_all(hits, "Change", enabled=False),
          "without one Host a game does not ask where the friends are")
    r = Run(work, "online-first")
    hits = r.click("sheet:multiplayer", ["Host a game", "Somewhere else"], **meet)
    check(lh.find_hit(hits, "Continue") is not None and r.ini("sa.ini").get("net.who") != "code", "Somewhere else explains itself first and changes nothing yet")
    r.click("sheet:multiplayer", ["Host a game", "Somewhere else", "Continue", "Start and host"], **meet)
    code = (r.game_env() or {}).get("SA_NET_CODE", "")
    check(len(code) == 12 and r.ini("sa.ini").get("net.who") == "code" and r.ini("sa.ini").get("net.online") == "1", "Continue: open for friends with the code, which has twelve letters now")
    copied = os.path.join(r.work, "copied.txt")
    r.click("sheet:multiplayer", ["Host a game", "Copy the code"], SA_LAUNCHER_TEST_COPY=copied, **meet)
    check(os.path.exists(copied) and open(copied).read().replace("-", "") == code, "the place is remembered; Copy the code copies the code alone")
    r.click("sheet:multiplayer", ["Host a game", "Change", "In the same place", "Start and host"], **meet)
    near = (r.game_env() or {}).get("SA_NET_CODE", "")
    check(r.ini("sa.ini").get("net.who") == "near" and len(near) == 8, "Change, In the same place: only this network, with a short code")
    r.click("sheet:multiplayer", ["Host a game", "Change", "Somewhere else", "Start and host"], **meet)
    check(r.ini("sa.ini").get("net.who") == "code" and len((r.game_env() or {}).get("SA_NET_CODE", "")) == 12, "back again: not explained a second time, twelve letters")
    r = Run(work, "online")
    with open(os.path.join(r.home, "sa.ini"), "w") as f:
        f.write("net.who = code\nnet.online = 1\nnet.code = ABCD2345\n")
    r.click("sheet:multiplayer", ["Host a game", "Start and host"], **meet)
    check(len((r.game_env() or {}).get("SA_NET_CODE", "")) == 12, "the internet, chosen in the game: the launcher's code has twelve letters too")
    # a code for the internet lasts an hour
    def aged(name, minutes):
        r = Run(work, name)
        with open(os.path.join(r.home, "sa.ini"), "w") as f:
            f.write("net.who=code\nnet.online=1\nnet.code=ABCD2345EFGH\nnet.codetime=%d\n" % (time.time() - minutes * 60))
        return r

    for name, minutes, stays in (("young", 50, True), ("old", 61, False)):
        r = aged(name, minutes)
        r.click("sheet:multiplayer", ["Host a game", "Start and host"], **meet)
        code = (r.game_env() or {}).get("SA_NET_CODE", "")
        check(len(code) == 12 and (code == "ABCD2345EFGH") == stays and r.ini("sa.ini").get("net.code") == code, "a code made %d minutes ago: %s" % (minutes, "it stays" if stays else "a new one"))
    r = aged("overnight", 1)
    copied = os.path.join(r.work, "copied.txt")
    r.click("sheet:multiplayer", ["Host a game", "Copy the code"], SA_LAUNCHER_TEST_COPY=copied, SA_LAUNCHER_TEST_LATER="1.2", **meet)
    new = r.ini("sa.ini").get("net.code")
    check(new != "ABCD2345EFGH" and open(copied).read().replace("-", "") == new, "the launcher stayed open for hours: the code on the page is the new one, the same as in sa.ini")
    r = aged("pressed", 1)
    r.click("sheet:multiplayer", ["Host a game", "Start and host"], SA_LAUNCHER_TEST_LATER="1.45", **meet)
    check(r.not_started() and r.ini("sa.ini").get("net.code") != "ABCD2345EFGH", "Start pressed at the moment it changes: the new code is shown first")
    r = Run(work, "nothing")
    hits = r.click("sheet:multiplayer-join", ["Paste"], SA_LAUNCHER_TEST_CLIPBOARD="see you at nine")
    start = lh.find_all(hits, "Start and join", enabled=False)
    check(bool(start) and not any(h.on for h in start), "text without an invite: Start and join stays off")


FIND = 27777  # SA_NET_FIND_PORT: the owner of this computer may be playing on 7777


def check_finds(work):
    """the list of games: two hosts, one that is full, one of another version, one that disappears; a chosen one asks only for its code"""
    find = {"SA_NET_FIND_PORT": str(FIND)}
    r = Run(work, "find")
    hosts = [StandIn(FIND, VERSION, name="pickle16"), StandIn(FIND + 1, VERSION, name="Big Smoke", code=False), StandIn(FIND + 2, VERSION, players=2, name="Sweet"),
             StandIn(FIND + 3, "0.0.9", name="Ryder")]
    try:
        hits = r.run("sheet:multiplayer-join", wait=2.0, **find)
        on = {n: bool(lh.find_hit(hits, n)) for n in ("pickle16", "Big Smoke", "Sweet", "Ryder")}
        there = {n: bool(lh.find_all(hits, n, enabled=False)) for n in on}
        check(all(there.values()), "the page finds four games by itself")
        check(on["pickle16"] and on["Big Smoke"] and not on["Sweet"] and not on["Ryder"], "a full game and one of another version cannot be chosen")
        r.click("sheet:multiplayer-join", ["Big Smoke", "Start and join"], **find)
        got = r.game_env() or {}
        check(got.get("SA_NET_JOIN") == "127.0.0.1:%d" % (FIND + 1) and "SA_NET_CODE" not in got, "a game without a code: choose it and start")
        hits = r.click("sheet:multiplayer-join", ["pickle16"], **find)
        start = lh.find_all(hits, "Start and join", enabled=False)
        check(bool(start) and not any(h.on for h in start), "a game with a code: it does not start without one")
        r.click("sheet:multiplayer-join", ["pickle16", "Start and join"], type_text="abcd-2345", **find)
        got = r.game_env() or {}
        check(got.get("SA_NET_JOIN") == "127.0.0.1:%d" % FIND and got.get("SA_NET_CODE") == "ABCD2345", "the code's field has the focus: typed, and it starts")
        hits = r.click("sheet:multiplayer-join", ["#mp-invite"], type_text="ABCD-2345", **find)
        start = lh.find_all(hits, "Start and join", enabled=False)
        check(bool(start) and any(h.on for h in start), "a short code typed below the list is for the only game there that asks for one")
        hits = r.run("sheet:multiplayer-join", size="390x844", args=PHONE, wait=2.0, **find)
        h = lh.find_hit(hits, "pickle16")
        check(h is not None and h.h >= 44, "on a phone a row is as high as a finger needs (%.0f)" % (h.h if h else 0))
        hosts[1].close()
        hits = r.run("sheet:multiplayer-join", wait=2.0, **find)
        check(not lh.find_all(hits, "Big Smoke", enabled=False) and bool(lh.find_hit(hits, "pickle16")), "a host that has gone is gone from the list")

        # ---- Check connection ----
        before = hosts[0].heard
        r.run("sheet:multiplayer-join", wait=1.0)
        check(hosts[0].heard == before, "a picture without SA_NET_FIND_PORT looks for nothing")
        hits = r.click("sheet:multiplayer-join", ["Paste", "#mp-trouble", "Check connection"], SA_LAUNCHER_TEST_CLIPBOARD="127.0.0.1:%d ABCD2345" % FIND)
        check(hosts[0].heard > before and bool(lh.find_hit(hits, "Check connection") or lh.find_hit(hits, "Asking...", enabled=False)), "Check connection asks the invite's address")
        check(r.not_started(), "and starts nothing")
    finally:
        for h in hosts:
            h.on = False


def check_copies(work):
    r = Run(work, "copy")
    out = os.path.join(r.work, "copied.txt")
    r.click("sheet:multiplayer-host", ["Copy invite"], SA_LAUNCHER_TEST_COPY=out)
    text = open(out, encoding="utf-8").read() if os.path.isfile(out) else ""
    code = r.ini("sa.ini").get("net.code")
    check(text == f"Join my San Andreas game (version {VERSION})\nAddress: 192.168.1.20:7777 or 100.101.102.103:7777\nCode: {code}", "Copy invite: version, both addresses, the code")
    r.click("sheet:multiplayer-join", ["Paste", "Start and join"], SA_LAUNCHER_TEST_CLIPBOARD=text)
    check((r.game_env() or {}).get("SA_NET_CODE") == code, "and Paste reads it back")
    out = os.path.join(r.work, "shared.txt")
    if sys.platform == "darwin":
        r.click("sheet:multiplayer-host", ["Share..."], SA_LAUNCHER_TEST_SHARE=out)
        shared = open(out, encoding="utf-8").read() if os.path.isfile(out) else ""
        check(shared.startswith(text + "\n--file San Andreas invite.txt\n" + text + "\n"), "Share...: the same text for chats, a small text file for AirDrop")
        left = [n for n in os.listdir(tempfile.gettempdir()) if n.startswith("sa-invite-")]
        check(not left, "the file is gone when the launcher ends")
        print("note  this Mac: " + shared.strip().split("\n")[-1])
    else:
        check(lh.find_hit(r.run("sheet:multiplayer-host"), "Share...") is None, "no Share button where the system has no share menu")
    check(lh.find_hit(r.run("sheet:multiplayer-host", size="390x844", args=PHONE), "Share...") is None, "nor on a phone: Copy invite there")


def check_places(work):
    r = Run(work, "places")
    sideways = PHONE[:3] + ["--safe-area", "0,47,21,47"]
    for size, args in (("1100x700", []), ("760x460", []), ("390x844", PHONE), ("360x640", PHONE), ("844x390", sideways), ("667x375", PHONE[:3]), ("1180x820", PHONE[:3])):
        w, h = (int(v) for v in size.split("x"))
        bad = []
        for lang in LANGS:
            hits = r.run("home", size=size, args=args, SA_LANG=lang, wait=0.8)
            b = lh.find_hit(hits, LABEL[lang])
            if b is None:
                bad.append(f"{lang}: not there")
                continue
            over = [lh.shown(o.label) for o in hits if o is not b and lh.hits_overlap(b, o)]
            off = [lh.shown(o.label) for o in hits if o.x < -0.5 or o.x + o.w > w + 0.5 or o.y + o.h > h + 0.5]
            bad += [f"{lang}: over {over}"] * bool(over) + [f"{lang}: cut off {off}"] * bool(off)
        check(not bad, f"Home {size}, {len(LANGS)} languages: Multiplayer is there, over nothing, nothing cut off" + (f" ({'; '.join(bad)})" if bad else ""))


class MeetStandIn:
    """a server on this computer in the place of the meeting point: what it answers, and how often it was asked"""

    def __init__(self, body=b"meeting point: ok\n", status=200):
        self.asked, told = [], self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                told.asked.append(self.path)
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.env = {"SA_NET_MEET": "http://127.0.0.1:%d" % self.httpd.server_address[1]}
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()


def check_server(work):
    """the dot: whether the meeting point answers, asked only where a game over the internet is made or joined"""
    r = Run(work, "server")
    says = lambda hits: sorted({x.label[11:] for x in hits if x.label.startswith("#mp-server-")})
    can_start = lambda hits, label: any(x.on and x.label.startswith(label) for x in hits)
    code = dict(SA_LAUNCHER_TEST_CLIPBOARD="ABCD-2345-EFGH")

    up = MeetStandIn()
    for screen in ("home", "sheet:multiplayer", "sheet:multiplayer-where", "sheet:multiplayer-agree", "sheet:multiplayer-host", "sheet:multiplayer-join"):
        check(not says(r.run(screen, wait=1.0, **up.env)) and not up.asked, f"{screen}: no dot, and the server is not asked")
    check(says(r.run("sheet:multiplayer-online", wait=2.5, **up.env)) == ["ready"] and up.asked == ["/"], f"a host for the internet: ready, with one question ({up.asked})")
    up.asked.clear()
    hits = r.click("sheet:multiplayer-join", ["Paste"], **code, **up.env)
    check(says(hits) == ["ready"] and set(up.asked) == {"/"}, "a guest with a code for the internet: ready")
    up.close()

    check(says(r.run("sheet:multiplayer-online", SA_NET_MEET="https://meet.example.com", SA_LAUNCHER_TEST_SERVER="0")) == ["asking"], "Checking... has its own dot")

    for name, args in (("an error", dict(status=500)), ("another page, such as a hotel's login", dict(body=b"<html>Welcome</html>"))):
        bad = MeetStandIn(**args)
        hits = r.run("sheet:multiplayer-online", wait=2.5, **bad.env)
        check(says(hits) == ["silent"] and can_start(hits, "Start and host"), f"{name}: no answer, and Start and host still works")
        bad.close()
    gone = bad.env  # (closed: nobody listens there)
    hits = r.run("sheet:multiplayer-online", wait=2.5, **gone)
    check(says(hits) == ["silent"] and can_start(hits, "Start and host"), "nobody there: the same")

    bad = MeetStandIn(status=500)
    hits = r.run("sheet:multiplayer-online", wait=2.5, **bad.env)
    again = lh.find_hit(hits, "Try again")
    bad.asked.clear()
    r.run("sheet:multiplayer-online", lh.tap(*lh.center(again), 2.5, hover=True) if again else "", wait=4.5, **bad.env)
    check(bool(again) and bad.asked == ["/", "/"], f"Try again asks once more, at once ({len(bad.asked)} questions)")
    bad.close()


def check_panel(work):
    """every page of the panel in every language: its buttons are inside the window and over nothing, and the main one is in sight"""
    r = Run(work, "panel")
    meet = {"SA_NET_MEET": "https://meet.example.com", "SA_LAUNCHER_TEST_SERVER": "2"}  # (the longest of the dot's lines)
    sideways = PHONE[:3] + ["--safe-area", "0,47,21,47"]
    pages = [("", None), ("-where", None), ("-agree", "#mp-main"), ("-host", "#mp-main"), ("-online", "#mp-main"), ("-found", "#mp-main"), ("-near", "#mp-main"), ("-code", "#mp-main")]
    with ThreadPoolExecutor(4) as pool:
        for size, args in (("1100x700", []), ("760x460", []), ("390x844", PHONE), ("360x640", PHONE), ("844x390", sideways), ("667x375", PHONE[:3])):
            w, h = (int(v) for v in size.split("x"))
            jobs = [(lang, page, main, pool.submit(r.run, "sheet:multiplayer" + page, size=size, args=args, SA_LANG=lang, wait=0.8, **meet)) for lang in LANGS for page, main in pages]
            bad = []
            for lang, page, main, job in jobs:
                hits = [x for x in job.result() if x.on and x.h > 1]
                mine = [x for x in hits if x.label != "#scrim" and not x.label.startswith("#sheet")]
                bad += [f"{lang} {page}: {lh.shown(x.label)} cut off" for x in mine if x.x < -0.5 or x.x + x.w > w + 0.5 or x.y + x.h > h + 0.5]
                if page in ("-agree", "-online", "-code"):  # what players see of each other: whole, without scrolling
                    if not any(x.label == "#mp-notice" for x in job.result()):
                        bad.append(f"{lang} {page}: the notice about addresses is not whole in sight")
                    if page != "-agree" and not any(x.label == "#mp-server-silent" and x.h > 12 for x in job.result()):
                        bad.append(f"{lang} {page}: the server's dot is not in sight")
                elif any(x.label.startswith("#mp-notice") for x in job.result()):
                    bad.append(f"{lang} {page}: a notice that is for the internet only")
                if main:
                    b = [x for x in job.result() if x.label.endswith(main)]  # (grey until a game is chosen: still there)
                    if not b or b[0].h < 34 or b[0].y + b[0].h > h + 0.5:
                        bad.append(f"{lang} {page}: the main button is not in sight")
                    else:
                        bad += [f"{lang} {page}: over {lh.shown(x.label)}" for x in mine if x is not b[0] and lh.hits_overlap(b[0], x)]
            check(not bad, f"The panel {size}, {len(pages)} pages, {len(LANGS)} languages: everything inside, the main button in sight" + (f" ({'; '.join(bad[:8])})" if bad else ""))


def button_labels():
    out = {}
    for lang in LANGS:
        with open(os.path.join(lh.ROOT, "launcher", "lang", lang + ".lang"), encoding="utf-8") as f:
            for line in f:
                if line.startswith("Multiplayer\t"):
                    out[lang] = line.rstrip("\n").split("\t")[1] or "Multiplayer"
    return out


LABEL = button_labels()


def main():
    if os.name == "nt":
        print("skip: the stand-in for the game is a shell script")
        return 0
    if not os.path.isfile(EXE):
        print("no launcher at", EXE, "(python3 tools/build.py --launcher)")
        return 2
    work = os.path.abspath(keep) if keep else tempfile.mkdtemp(prefix="mpcheck-")
    os.makedirs(work, exist_ok=True)
    try:
        check_starts(work)
        check_joins(work)
        check_finds(work)
        check_copies(work)
        check_places(work)
        check_server(work)
        check_panel(work)
    finally:
        if not keep:
            shutil.rmtree(work, ignore_errors=True)
    print("%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
