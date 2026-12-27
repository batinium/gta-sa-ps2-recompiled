#!/usr/bin/env python3
"""The fights of multiplayer in the real game, hidden (docs/MULTIPLAYER.md "Fights"; without a game, with up to eight players and lies:
tools/race_mod_check.py). The bullets are real ones: the mouse aims, the button fires.

    python3 tools/net_fight_check.py two    --exe build/sa --iso GAME.iso --data EMPTY_FOLDER [--shots FOLDER]
    python3 tools/net_fight_check.py four   --exe ... (four games: by time, one comes late, one leaves, the host ends it)
    python3 tools/net_fight_check.py phone  --exe ... (pictures in a phone's shape, the guest in German)
    python3 tools/net_fight_check.py muscle --exe ... (what a blow of the fist costs, with much and with no muscle: own stats, then in a fight)
    python3 tools/net_fight_check.py fists  --exe ... (fists, a ready place, leaving by the menu)
    python3 tools/net_fight_check.py list   --exe ... (pictures: the messages beside a list of eight names, desktop and phone)
    python3 tools/net_fight_check.py looks  --exe ... (the red of a hit covers the picture in every window; the health bar and the lock-on marker over the other player are theirs)
    python3 tools/net_fight_check.py skins  --exe ... (a bullet costs the same whatever skin who is hit wears, both ways, and from people of the game)
    python3 tools/net_fight_check.py places --exe ... (every ready place: ground under every spot to stand up at)

Exits non-zero when a check fails.
"""
import os
import shutil
import struct
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
from aimbar_check import acquire, parse  # noqa: E402
from game_rotate_check import expected_rect, load_png  # noqa: E402
from net_feel_check import SPOT  # noqa: E402
from net_harm_check import Shooter, lua as luaOf, target_mod  # noqa: E402
from net_play_check import together, waitFor  # noqa: E402
from race_live_check import Player  # noqa: E402

check = gamectl.Checks()
HEX = "127.0.0.1:%d"
HAD = ("local l = {} for s = 1, 13 do local k, a = game.native('GET_CHAR_WEAPON_IN_SLOT', player.ped(), s) if k and k > 0 then l[#l + 1] = k .. 'x' .. a end end "
       "return player.money(), player.health(), player.armour(), table.concat(l, ',')")


class Fighter(Player):
    def phase(self):
        return self.lua("return require('fight').phase")

    def score(self):
        return self.lua("local l = {} for _, e in ipairs(require('fight').standing()) do l[#l + 1] = e.id .. ':' .. e.p.kills .. '/' .. e.p.deaths end return table.concat(l, ' ')")

    def pressFor(self, key, done):
        """a key, again when it got lost (a large picture, a busy computer); whether `done` came of it"""
        for _ in range(5):
            self.press(key)
            if waitFor(done, 2.5, 0.2):
                return True
        return False

    def open(self):
        return self.lua("return ui.isOpen()") == "true"

    def answer(self, key="Y"):
        check(self.until("asked", 8), "%s is asked" % self.name)
        check(self.pressFor(key, lambda: self.phase() != "asked"), "%s: the answer counts" % self.name)

    def place(self):
        return [float(v) for v in self.lua("return player.position()").split()[:3]]

    def free(self):
        return self.lua("local f = require('fights') return f.held(), multiplayer.fighting()") == "false false"

    def prepare(self, money):
        """something of their own, to be found again afterwards"""
        self.lua("player.giveWeapon(5, 1) player.giveWeapon(29, 77) player.giveWeapon(22, 41) player.addMoney(%d) player.addArmour(35) player.setHealth(88)" % money)
        time.sleep(0.5)
        self.had, self.stood = self.lua(HAD), self.place()
        print("    %s has %s at %s" % (self.name, self.had, self.stood))

    def back(self, what, seconds=25):
        ok = waitFor(self.free, seconds)
        time.sleep(1.5)
        now, here = self.lua(HAD), self.place()
        check(ok and now == self.had, "%s: %s has everything as before: %s" % (what, self.name, now)) or print("    before:", self.had)
        check("equal=0" in self.g.send("net stats"), "%s: %s has their own stats" % (what, self.name))
        check(sum(abs(a - b) for a, b in zip(here, self.stood)) < 2.5, "%s: %s stands where they stood: %s" % (what, self.name, here))
        a = self.place()
        self.g.send("key W down")
        time.sleep(1.5)
        self.g.send("key W up")
        check(sum(abs(u - v) for u, v in zip(a, self.place())) > 1, "%s: %s moves by key" % (what, self.name))
        self.lua("player.teleport(%f, %f, %f)" % tuple(self.stood))


def connectAll(people, port):
    print("   ", people[0].g.send("net host " + HEX % port))
    for o in people[1:]:
        o.g.send("net join " + HEX % port)
    n = str(len(people) - 1)
    for o in people:
        check(waitFor(lambda: o.lua("local n = 0 for _ in pairs(require('fight').has) do n = n + 1 end return n") == n, 40), "%s: all the others have the fights" % o.name)


def ask(o):
    o.pressFor("R", o.open)
    time.sleep(0.5)
    o.press("Up", "Enter")
    time.sleep(1)
    o.picture("menu")
    time.sleep(1)
    o.pressFor("Enter", lambda: o.phase() == "asking")


def begin(people):
    ask(people[0])
    waitFor(lambda: all(o.phase() == "asked" for o in people[1:]), 8)
    together(*[lambda o=o: o.picture("asked") for o in people])
    for o in people[1:]:
        o.answer()
    ok = check(waitFor(lambda: all(o.phase() == "fighting" for o in people), 60), "all fight: " + " ".join(o.phase() for o in people))
    check(all("equal=1" in o.g.send("net stats") for o in people), "with the same stats: " + " | ".join(o.g.send("net stats")[3:60] for o in people))
    return ok


def shootDown(a, b, seconds=30, picture=None):
    """a's real bullets until b has fallen; how long b then lay there"""
    deaths = int(b.lua("return require('fight').people[require('fight').me].deaths"))
    waitFor(lambda: b.lua("return multiplayer.fallen() == nil") == "true", 10)
    x, y, z = b.place()
    a.lua("local x, y, z = %f, %f, %f player.teleport(x, y - 6, z) player.setHeading(0) game.native('SET_CAMERA_BEHIND_PLAYER')" % (x, y, z))
    time.sleep(0.8)
    gun = Shooter(a.g, int(a.lua("return multiplayer.id()")) - 1)
    gun.start("fight_%s_%d" % (a.name, int(time.time() * 10)))
    b.lua("LAY = nil thread(function() while not multiplayer.fallen() do wait(50) end local t = game.ms() while multiplayer.fallen() do wait(50) end LAY = (game.ms() - t) / 1000 end)")
    end, aimed = time.time() + seconds, False
    down = lambda: int(b.lua("return require('fight').people[require('fight').me].deaths")) > deaths  # noqa: E731
    while time.time() < end and not down():
        x, y, z = b.place()
        aimed = gun.onto((x, y, z + 0.2), 2) or aimed
        if picture:
            a.picture(picture)
            picture = None
    fell = down()
    b.picture("down")
    a.g.run("key MouseLeft up", "key MouseRight up", "net trace")
    if not fell:
        print("    not down: aimed %s, health %s" % (aimed, b.lua("return player.health()")))
        return None
    waitFor(lambda: b.lua("return LAY ~= nil") == "true", 12)
    return float(b.lua("return LAY or 99"))


def two(p, q, port):
    for o in (p, q):
        o.g.send("touch screen 1280 720")
    connectAll([p, q], port)
    p.g.send("net rules 4")
    p.prepare(1234)
    q.prepare(77)
    p.lua("require('fights') settings.set('goal', 1)")
    if not begin([p, q]):
        return
    time.sleep(1.2)
    together(lambda: p.picture("fighting"), lambda: q.picture("fighting"))
    a, b = p.lua(HAD).split(None, 3), q.lua(HAD).split(None, 3)
    check(a[1:] == b[1:] and a[1] == "100" and a[2] == "0", "the same weapons and health for both: %s | %s" % (a, b))
    far = sum((u - v) ** 2 for u, v in zip(p.place(), q.place())) ** 0.5
    check(35 < far < 65, "apart, not too far: %.0f m" % far)
    for o in (p, q):
        print("    trainer:", o.g.send("trainer god 1")[:80], "| quick save:", (o.g.send("quicksave save"), time.sleep(1), o.g.send("quicksave"))[2][:160])
        o.lua("player.setWanted(3)")
    check(waitFor(lambda: p.lua("return player.wanted()") == q.lua("return player.wanted()") == "0", 5), "no police")
    lay = shootDown(p, q, picture="shooting")
    check(lay and 2.9 < lay < 5.1, "the host gets the guest, who is up again after %s s" % lay)
    time.sleep(0.5)
    check(p.score() == q.score() == "1:1/0 2:0/1", "one point: %s | %s" % (p.score(), q.score()))
    far = sum((u - v) ** 2 for u, v in zip(p.place(), q.place())) ** 0.5
    check(24 < far < 70, "stands up near the other, not beside them: %.0f m" % far)
    b = q.lua(HAD).split(None, 3)
    x, y, z = q.place()  # the shield: the host looks at them from 7 m, their bullets do nothing; the guest's first shot ends it
    q.lua("multiplayer.revive(30000) require('fight').protected(true)")
    p.lua("thread(function() while KEEP ~= false do require('fight').people[2].safe = game.ms() + 500 wait(200) end end)")
    p.lua("player.teleport(%f, %f, %f) player.setHeading(0) game.native('SET_CAMERA_BEHIND_PLAYER')" % (x, y - 7, z))
    time.sleep(0.8)
    gun = Shooter(p.g, 0)
    gun.start("guarded")
    gun.onto((x, y, z + 0.2), 6)
    together(lambda: p.picture("guarded"), lambda: q.picture("protected"))
    time.sleep(2)
    p.g.run("key MouseLeft up", "key MouseRight up", "net trace")
    check(p.score() == "1:1/0 2:0/1" and q.lua("return player.health()") == "100", "bullets do nothing to who is protected: %s" % p.score())
    check(float(q.lua("return multiplayer.protected()")) > 1000, "still protected")
    q.g.send("press MouseLeft 300")
    check(waitFor(lambda: float(q.lua("return multiplayer.protected()")) == 0, 3), "the first own shot ends it")
    p.lua("KEEP = false")
    check(b[3] == a[3] and b[0] == q.had.split()[0], "with all weapons, no hospital bill: %s" % b)
    q.picture("up_again")
    time.sleep(2)
    lay = shootDown(q, p)
    check(lay and 2.9 < lay < 5.1, "the guest gets the host, god mode or not: %s s" % lay)
    time.sleep(0.5)
    check(p.score() == q.score() == "1:1/1 2:1/1", "one all: %s | %s" % (p.score(), q.score()))
    q.lua("local x, y, z = player.position() player.teleport(x, y, z + 40)")  # a fall costs nothing
    time.sleep(5)
    check(q.lua("return player.health()") == "100", "a fall from 40 m costs nothing")
    for o in (p, q):
        o.g.send("trainer god 0")  # (it would count again afterwards)
    for _ in range(6):
        if p.phase() != "fighting":
            break
        shootDown(p, q)
        time.sleep(2.2)
    check(p.until("over", 5) and q.until("over", 5), "the fifth kill ends it: %s | %s" % (p.score(), q.score()))
    check(p.score() == q.score() and p.score().startswith("1:5/"), "the same table")
    time.sleep(0.5)
    together(lambda: p.picture("results"), lambda: q.picture("results"))
    together(lambda: p.back("won"), lambda: q.back("lost"))
    together(lambda: p.picture("afterwards"), lambda: q.picture("afterwards"))
    check(" rules=4 " in q.g.send("net") + " ", "the host's rules are as before")
    waitFor(lambda: q.phase() == "over" and p.phase() == "over", 3)
    check(q.pressFor("Y", lambda: q.phase() == "asking"), "again, now from the guest")
    p.answer()
    check(waitFor(lambda: p.phase() == q.phase() == "fighting", 60), "a second fight")
    time.sleep(1)
    q.g.send("net leave")
    check(p.until("over", 25), "the guest leaves in the middle: it is over")
    q.until("over", 5)
    together(lambda: q.back("left the game"), lambda: p.back("left alone"))
    q.g.send("net join " + HEX % port)
    check(waitFor(lambda: q.lua("return require('fight').has[1]") == "true" and p.lua("return require('fight').has[2]") == "true", 40), "the guest is back")
    for o in (p, q):
        o.lua("require('fight').leave()")
    p.lua("settings.set('arms', 3)")
    check(begin([p, q]), "a third fight, heavy weapons")
    time.sleep(1)
    together(lambda: p.picture("heavy"), lambda: q.picture("heavy"))
    p.g.send("net leave")
    check(q.until("over", 30), "the host ends the game: over for the guest")
    together(lambda: q.back("the host is gone"), lambda: p.back("ended the game"))
    everyPlace(p, port)


def four(a, b, c, d, port):
    connectAll([a, b, c, d], port)
    for k, o in enumerate((a, b, c, d)):
        o.lua("player.teleport(%f, %f, %f)" % (2485 + 5 * k, -1668, 14))
        o.prepare(100 + k)
    a.lua("settings.set('goal', 4) settings.set('arms', 1)")
    ask(a)
    a.picture("asking")
    b.answer()
    c.answer()
    d.answer("N")
    check(waitFor(lambda: a.phase() == b.phase() == c.phase() == "fighting", 60) and d.phase() == "free", "three fight, one does not")
    check(d.lua(HAD) == d.had, "who said no has their own weapons")
    time.sleep(1)
    a.picture("three")
    lay = shootDown(a, b)
    check(bool(lay), "the first gets the second")
    d.pressFor("R", d.open)
    time.sleep(0.5)
    d.press("Up", "Enter")
    time.sleep(0.5)
    d.press("Up", "Enter")
    check(d.until("asked", 6), "the fourth asks whether a fight goes on")
    d.picture("late")
    d.answer()
    check(d.until("fighting", 30), "and comes in")
    time.sleep(1)
    check(a.score() == b.score() == c.score() == d.score() and "4:0/0" in a.score(), "with no points: " + " | ".join(o.score() for o in (a, b, c, d)))
    lay = shootDown(d, c)
    check(bool(lay), "the fourth gets the third")
    time.sleep(0.5)
    together(*[lambda o=o: o.picture("all_four") for o in (a, b, c, d)])
    check(a.score() == b.score() == c.score() == d.score() and "4:1/0" in a.score(), "the same list for all: " + a.score())
    c.g.send("net leave")
    check(c.until("over", 5), "the third leaves the game")
    c.back("left the game")
    check(a.phase() == b.phase() == d.phase() == "fighting", "the others fight on")
    for o in (a, b, d):  # five minutes are long
        o.lua("local f = require('fight') f.goAt = f.goAt - 285000")
    time.sleep(3)
    a.picture("time")
    check(waitFor(lambda: a.phase() == b.phase() == d.phase() == "over", 30), "the time is up for all")
    time.sleep(1)
    check(a.score() == b.score() == d.score(), "the same table: " + a.score())
    a.picture("results")
    together(*[lambda o=o: o.back("by time") for o in (a, b, d)])


def boxing(p, q, port):
    connectAll([p, q], port)
    p.lua("settings.set('arms', 4) settings.set('goal', 1) settings.set('place', 3)")
    p.lua("CAR = world.spawnVehicle(420, 2027, -1428, 17, 0) vehicle.enter(CAR) vehicle.setColours(CAR, 3, 3)")
    time.sleep(2)
    for o in (p, q):
        o.prepare(50)
    if not begin([p, q]):
        return
    check(p.lua("return player.vehicle()") in ("", "nil") and float(p.lua("local x, y, z = vehicle.position(CAR) return z")) > 500, "the host's taxi is out of the way")
    time.sleep(1)
    check(p.lua(HAD).split(None, 3)[3:] in ([], [""]) or "," not in p.lua(HAD), "no weapons: " + p.lua(HAD))
    check(abs(p.place()[0] - 700) < 200 and abs(q.place()[1] + 520) < 200, "both are in Dillimore: %s %s" % (p.place(), q.place()))
    end = time.time() + 60
    while time.time() < end and p.score() == "1:0/0 2:0/0":
        p.lua("local o = multiplayer.player(2) player.teleport(o.x, o.y - 0.9, o.z) player.setHeading(0)")
        for _ in range(6):
            p.g.send("key MouseLeft down")
            time.sleep(0.15)
            p.g.send("key MouseLeft up")
            time.sleep(0.25)
    p.picture("boxing")
    check(p.score() == q.score() == "1:1/0 2:0/1", "fists do it too: %s, health %s" % (q.score(), q.lua("return player.health()")))
    q.pressFor("R", q.open)
    time.sleep(0.5)
    q.press("Down", "Enter")  # Leave the fight
    check(q.until("free", 8), "the guest leaves by the menu")
    q.back("left by the menu")
    check(waitFor(p.free, 25) and waitFor(lambda: p.lua("return player.vehicle() == CAR and vehicle.model(CAR)") == "420", 10), "the host sits in the same taxi again")
    time.sleep(1)
    check(p.lua(HAD) == p.had and sum(abs(a - b) for a, b in zip(p.place(), p.stood)) < 4, "with everything as before, at the old place: %s %s" % (p.lua(HAD), p.place()))
    p.picture("own_car")


EIGHT = ("local f = require('fight') if not REAL then REAL = f.standing end f.standing = function() local l = REAL() "
         "for i = #l + 1, 8 do l[i] = {id = i, p = {kills = 8 - i, deaths = i}} end return l end if not NAME then NAME = f.name end "
         "f.name = function(n) return n > 2 and 'player number ' .. n or NAME(n) end")  # only drawn: the messages have to stand clear of a long list


def longList(p, q, port):
    for o in (p, q):
        o.g.send("touch screen 1280 720")
    connectAll([p, q], port)
    if not begin([p, q]):
        return
    time.sleep(5)  # the messages of before are gone
    q.lua(EIGHT)
    p.lua(EIGHT)
    for n in range(3):
        q.lua("hud.toast('player number %d got player number %d')" % (n + 3, n + 4))
    time.sleep(0.5)
    q.picture("eight")
    q.g.send("touch screen 2400 1080 400")
    q.g.send("touch on")
    time.sleep(2)
    for n in range(3):
        q.lua("hud.toast('player number %d got player number %d')" % (n + 3, n + 4))
    time.sleep(0.5)
    q.picture("eight_phone")
    q.pressFor("R", q.open)
    time.sleep(0.5)
    q.press("Down", "Enter")  # Leave the fight
    check(waitFor(q.free, 25) and waitFor(p.free, 25), "both are free again")
    strong = boxed(p, q, 1000, False, 15)
    check(len(strong) > 5 and middle(strong) > middle(weak) * 1.2, "afterwards the muscle is his own again: %.0f" % middle(strong))


def onPhone(p, q, port):
    for o in (p, q):
        o.g.send("touch screen 2400 1080 400")
        o.g.send("touch on")
    print("   ", q.g.send("i18n lang de"))
    time.sleep(2)
    connectAll([p, q], port)
    time.sleep(1)
    p.g.send("mppage open")
    time.sleep(1)
    p.picture("phone_page")
    p.g.send("mppage close")
    time.sleep(1)
    p.lua("thread(function() require('fights').menu() end)")
    time.sleep(0.5)
    p.picture("phone_menu")
    p.lua("require('menu').close() thread(function() require('fights').propose(2, 2, 0) end)")
    check(q.until("asked", 8), "asked")
    together(lambda: p.picture("phone_asking"), lambda: q.picture("phone_asked"))
    q.lua("require('screen').tap.yes()")
    check(waitFor(lambda: p.phase() == q.phase() == "fighting", 60), "both fight")
    time.sleep(2)
    together(lambda: p.picture("phone_fighting"), lambda: q.picture("phone_fighting"))
    shootDown(p, q)
    q.picture("phone_down")
    time.sleep(4)
    p.lua("require('fight').cancel()")
    time.sleep(0.7)
    together(lambda: p.picture("phone_results"), lambda: q.picture("phone_results"))
    time.sleep(7)


PHONE = {"SA_UI_TOUCH": "1", "SA_UI_DPI": "400", "SA_UI_INSETS": "60,20,40,30"}
# the colour over everything, once as the fights draw it and once as they did before (a rectangle of the HUD, wider than any screen)
COVER = ("COVER = 0 events.on('frame', function() if COVER == 1 then hud.tint({255, 0, 255}) elseif COVER == 2 then hud.rect(-400, 0, 1440, 448, {255, 0, 255}) end end)")


def covered(o, how, name):
    """left, top, right, bottom of the colour in a picture of the window, and the picture's size"""
    o.lua("COVER = %d" % how)
    time.sleep(0.7)
    path = os.path.join(o.g.work, name + ".png")
    o.g.send("screenshot " + path)
    waitFor(lambda: os.path.exists(path) and os.path.getsize(path) > 0, 5)
    time.sleep(0.3)
    img = load_png(path)
    hit = (img[:, :, 0] > 240) & (img[:, :, 1] < 15) & (img[:, :, 2] > 240)
    rows, cols = hit.mean(axis=1).nonzero()[0], hit.mean(axis=0).nonzero()[0]
    box = (int(cols[0]), int(rows[0]), int(cols[-1]) + 1, int(rows[-1]) + 1) if len(rows) else (0, 0, 0, 0)
    return box, (img.shape[1], img.shape[0])


MUSCLE = 0x8021BC  # addr::looks::kStatMuscle, a float


def boxed(p, q, muscle, fights, count=30):
    """what `count` blows of p's fists cost q, sorted, while p has this much muscle of his own"""
    p.g.send("pokef 0x%x %g" % (MUSCLE, muscle))
    time.sleep(0.3)
    q.lua("BLOWS, REC = {}, true thread(function() local h = player.health() while REC do wait(0) local n = player.health() "
          "if n < h - 0.5 and n > 0 then BLOWS[#BLOWS + 1] = string.format('%.0f', h - n) end h = n end end)")
    got, end = [], time.time() + 90
    while len(got) < count and time.time() < end:
        if not fights:
            q.lua("if player.health() < 60 then player.setHealth(100) end")
        p.lua("local o = multiplayer.player(2) if o and o.x then player.teleport(o.x, o.y - 0.9, o.z) player.setHeading(0) end")
        for _ in range(5):
            p.g.send("key MouseLeft down")
            time.sleep(0.15)
            p.g.send("key MouseLeft up")
            time.sleep(0.25)
        got = [float(v) for v in q.lua("return '0 ' .. table.concat(BLOWS, ' ')").split()[1:]]
    q.lua("REC = false")
    time.sleep(0.5)
    print("    %s, muscle %d: %d blows: %s" % ("in a fight" if fights else "own stats", muscle, len(got), " ".join("%.0f" % v for v in sorted(got))))
    return sorted(got)


def blows(p, q, port):
    connectAll([p, q], port)
    p.g.send("net rules 6")  # players can hurt each other
    for o in (p, q):
        o.lua("game.native('REMOVE_ALL_CHAR_WEAPONS', player.ped())")
        o.g.send("trainer neverwanted 1")
    q.lua("player.teleport(2027, -1428, 17)")
    time.sleep(2)
    middle = lambda l: l[len(l) // 2] if l else 0  # noqa: E731
    weak, strong = boxed(p, q, 0, False), boxed(p, q, 1000, False)
    check(len(weak) > 9 and len(strong) > 9 and middle(strong) > middle(weak) * 1.2, "own stats: muscle makes a blow harder: %.0f against %.0f" % (middle(strong), middle(weak)))
    p.lua("settings.set('arms', 4) settings.set('goal', 5) settings.set('place', 3)")
    if not begin([p, q]):
        return
    time.sleep(1)
    strong, weak = boxed(p, q, 1000, True), boxed(p, q, 0, True)
    check(len(weak) > 9 and len(strong) > 9 and abs(middle(strong) - middle(weak)) <= 1 and abs(strong[-1] - weak[-1]) <= 1, "in a fight it does not: %.0f against %.0f, the hardest %.0f and %.0f" %
          (middle(strong), middle(weak), strong[-1] if strong else 0, weak[-1] if weak else 0))
    q.pressFor("R", q.open)
    time.sleep(0.5)
    q.press("Down", "Enter")  # Leave the fight
    check(waitFor(q.free, 25) and waitFor(p.free, 25), "both are free again")
    strong = boxed(p, q, 1000, False, 15)
    check(len(strong) > 5 and middle(strong) > middle(weak) * 1.2, "afterwards the muscle is his own again: %.0f" % middle(strong))


def tints(o, sizes, top):
    o.lua(COVER)
    for (w, h), aspect in sizes:
        o.g.send("touch screen %d %d" % (w, h))
        o.g.send("setting display.aspect %d" % (43 if aspect else 0))
        for hud in (0, 1, 2):
            o.g.send("setting display.hud %d" % hud)
            time.sleep(1.5)
            box, (pw, ph) = covered(o, 1, "tint")
            before = covered(o, 2, "before")[0]
            x, y, rw, rh = expected_rect(pw, ph, aspect or max(0.75, min(32 / 9, pw / ph)), top)
            want = (x, y, x + rw, y + rh)
            check(max(abs(a - b) for a, b in zip(box, want)) <= 2, "%s %dx%d%s, HUD %d: the colour covers the picture %s (as a rectangle of the HUD: %s)" %
                  (o.name, pw, ph, " 4:3" if aspect else "", hud, box, before))
    o.lua("COVER = 0")
    o.g.send("setting display.aspect 0")
    o.g.send("setting display.hud 2")


def barOver(p, q, name, seconds=20):
    """the host aims at the guest; what the bar says then, or None"""
    x, y, z = q.place()
    p.lua("local x, y, z = %f, %f, %f player.teleport(x, y - 5, z) player.setHeading(0) game.native('SET_CAMERA_BEHIND_PLAYER')" % (x, y, z))
    time.sleep(1.2)
    p.g.send("key MouseRight down")
    time.sleep(1.5)
    state = lambda: parse(p.g.send("aimbar"))  # noqa: E731
    end = time.time() + seconds
    while time.time() < end:
        if acquire(p.g.send, state).get("visible") == "1":
            time.sleep(0.6)  # the bar drains slowly
            s = state()
            if s.get("visible") == "1":
                p.picture(name)
                return s
    return None


def barIs(p, q, name, what):
    s = barOver(p, q, name)
    health, armour = float(q.lua("return player.health()")), float(q.lua("return player.armour()"))
    ok = s and abs(float(s["health"]) - health) <= 1 and abs(float(s["armour"]) - armour) <= 1 and abs(float(s["frac"]) - min(1, health / float(s["max"]))) < 0.03
    check(ok, "%s: the bar is the guest's: %s of %s, armour %s, filled %s; the guest has %g and %g" %
          ((what,) + tuple((s or {}).get(k) for k in ("health", "max", "armour", "frac")) + (health, armour)))
    return s


MARK = 0x688264  # the colour of the lock-on marker, red, green, blue (sa_addr.h kMarkColour)


def lockMarker(p, q):
    """the game's own lock-on, as on a phone: the marker over the guest is as green as they are healthy"""
    p.g.send("setting controls.auto_lock 1")
    x, y, z = q.place()
    p.lua("local x, y, z = %f, %f, %f player.teleport(x, y - 6, z) player.setHeading(0) game.native('SET_CAMERA_BEHIND_PLAYER')" % (x, y, z))
    time.sleep(1.5)
    p.g.send("key MouseRight down")
    time.sleep(1.5)
    for full in (100, 50, 12):
        q.lua("player.setHealth(%d)" % full)
        time.sleep(1)
        health = float(q.lua("return player.health()"))
        red, green, blue = bytes.fromhex(p.g.send("peek 0x%x 3" % MARK).split()[1])
        p.picture("lock_%d" % full)
        time.sleep(1.5)
        check(abs(green - 2.55 * health) <= 3 and abs(red - 255 + 2.55 * health) <= 3 and blue == 0, "locked on, the guest has %g: the marker is %d, %d, %d" % (health, red, green, blue))
    p.g.send("key MouseRight up")
    p.g.send("setting controls.auto_lock 0")


def looks(p, q, port):
    connectAll([p, q], port)  # (the fights are there from then on)
    tints(p, (((1280, 720), 0), ((1680, 720), 0), ((960, 768), 0), ((1280, 720), 4 / 3)), False)
    tints(q, (((1200, 540), 0), ((540, 1200), 0), ((768, 1024), 0)), True)
    p.g.send("touch screen 1280 720")
    for o in (p, q):
        o.g.run("density 0 0", "setting controls.auto_lock 0", "setting controls.aim_health_bar 1")
    p.g.send("net rules 6")
    p.lua("settings.set('arms', 1)")
    if not begin([p, q]):
        return
    time.sleep(4)
    paint = "local f = require('fight_screen') REALF = REALF or f.fighting f.fighting = function(a, b) return REALF(a, b, 1) end"
    q.lua(paint)
    q.g.send("touch on")
    for w, h, name in ((1080, 2400, "hit_upright"), (2400, 1080, "hit_phone")):
        q.g.send("touch screen %d %d" % (w, h))
        time.sleep(2)
        q.picture(name)
        time.sleep(1)
    q.lua("require('fight_screen').fighting = REALF")
    barIs(p, q, "bar_full", "nobody hit yet")
    hurt = lambda: float(q.lua("return player.health()"))  # noqa: E731
    for _ in range(25):  # the bar looks for somebody near the crosshair, a bullet needs more: a little to the left each time
        if hurt() < 100:
            break
        p.g.send("press MouseLeft 80")
        time.sleep(0.8)
        if hurt() == 100:
            p.g.send("mouse -1 0 4")
            time.sleep(0.3)
    check(0 < hurt() < 100, "a bullet has hurt the guest: %g" % hurt())
    time.sleep(0.8)
    s = parse(p.g.send("aimbar"))  # without moving: the next bullets go the same way
    p.picture("bar_hurt")
    check(s.get("visible") == "1" and float(s["health"]) == hurt() and abs(float(s["frac"]) - hurt() / 100) < 0.03, "hit: the bar shows %s, filled %s; the guest has %g" % (s.get("health"), s.get("frac"), hurt()))
    time.sleep(1)
    for _ in range(40):
        if q.lua("return multiplayer.fallen() ~= nil") == "true":
            break
        p.g.send("press MouseLeft 80")
        time.sleep(0.5)
    down = q.lua("return multiplayer.fallen() ~= nil") == "true"
    time.sleep(0.6)
    s = parse(p.g.send("aimbar"))
    check(down and s.get("visible") == "0", "down: no bar (visible %s)" % s.get("visible"))
    p.g.send("key MouseRight up")
    waitFor(lambda: q.lua("return multiplayer.fallen() == nil") == "true", 10)
    time.sleep(1)
    barIs(p, q, "bar_again", "up again")
    p.g.send("key MouseRight up")
    p.lua("require('fight').cancel()")
    check(waitFor(lambda: p.free() and q.free(), 25), "the fight is over")
    waitFor(lambda: p.phase() == "free", 15)
    q.lua("player.teleport(%f, %f, %f)" % SPOT)
    time.sleep(6)
    q.lua("player.setHealth(40) player.addArmour(50)")
    p.lua("player.giveWeapon(22, 100)")
    time.sleep(1)
    barIs(p, q, "bar_outside", "without a fight, players may hurt each other")
    p.g.send("key MouseRight up")
    lockMarker(p, q)
    q.lua("player.setHealth(40)")
    p.g.send("net rules 4")
    time.sleep(2)
    barIs(p, q, "bar_safe", "without a fight, players cannot hurt each other")
    p.g.send("key MouseRight up")


SKINS = (("cj", "CJ"), ("104", "a gang member"), ("39", "an old woman"), ("280", "a cop"), ("cj", "CJ again"))
PLAYER, STATS, M4 = 0x7095D0, 0x66B3EC, 356  # sa_addr.h: kPlayersPed, kStatsPtr; the weapon's model


def peekWords(o, at, count=1):
    return struct.unpack("<%dI" % count, bytes.fromhex(o.g.send("peek 0x%x %d" % (at, 4 * count)).split()[1]))


def wear(o, skin):
    print("   ", o.name, o.g.send("trainer skin " + skin))
    time.sleep(2.5)  # the others make a new copy


def ownStats(o, what):
    ped = peekWords(o, PLAYER)[0]
    line, first = peekWords(o, ped + 0x5DC)[0], peekWords(o, STATS)[0]
    check(line == first, "%s, %s: CJ's line of pedstats.dat (%d)" % (o.name, what, (line - first) // 0x34))


def losses(o, during):
    """what each hit costs `o` while `during` runs, without the last one"""
    seen, stop = [], []

    def look():
        while not stop:
            h = float(o.lua("return player.health()"))
            if not seen or seen[-1] != h:
                seen.append(h)
            time.sleep(0.02)
    t = threading.Thread(target=look, daemon=True)
    t.start()
    r = during()
    stop.append(1)
    t.join()
    return r, [a - b for a, b in zip(seen, seen[1:]) if a > b > 1]


def loadedWithSkin(o):
    wear(o, "104")
    o.g.send("quicksave save")
    time.sleep(3)
    o.g.send("quicksave load")
    waitFor(lambda: "last=[loading]" in o.g.send("quicksave"), 5, 0.05)
    check(waitFor(lambda: "last=[loaded]" in o.g.send("quicksave") and "fade=0 " in o.g.send("quicksave"), 90), "a save made with a skin loads")
    time.sleep(4)
    ownStats(o, "after loading (%s)" % o.g.send("trainer skin"))


def shotByPeople(o):
    """no player: somebody of this game with an M4 shoots, as in the story"""
    def harm(code):
        return luaOf(o.g, code)
    cost = {}
    for skin, what in SKINS[:2] + SKINS[-2:]:
        wear(o, skin)
        ownStats(o, what)
        o.lua("player.teleport(%f, %f, %f) player.addArmour(-100) player.setHealth(100)" % SPOT)
        time.sleep(1)

        def shot():
            harm("streaming.load(%d) local x, y, z = player.position() T = world.spawnPed(104, 4, x, y + 5, z) game.native(0x01B2, T, 31, 500) game.native(0x01B9, T, 31) "
                 "ped.setHealth(T, 1000) game.native(0x02E2, T, 100) game.native(0x05E2, T, player.ped())" % M4)
            waitFor(lambda: float(o.lua("return player.health()")) < 50, 15, 0.05)
            harm("world.deletePed(T)")
        cost[what] = losses(o, shot)[1]
        print("    by a person of the game, %s: an M4 bullet costs %s" % (what, cost[what]))
        o.lua("player.setHealth(100)")
    least = {what: min(c) if c else None for what, c in cost.items()}
    check(None not in least.values() and max(least.values()) - min(least.values()) <= 1, "from people of the game a bullet costs the same with every skin: %s" % least)


def skins(p, q, port):
    for o in (p, q):
        o.g.send("density 0 0")
    loadedWithSkin(q)
    connectAll([p, q], port)
    p.lua("player.teleport(%f, %f, %f)" % (SPOT[0] + 60, SPOT[1], SPOT[2]))
    shotByPeople(q)
    p.lua("require('fights') settings.set('goal', 3) settings.set('arms', 2)")
    if not begin([p, q]):
        return
    for a, b in ((p, q), (q, p)):
        for skin, what in SKINS:
            wear(b, skin)
            ownStats(b, what)
            lay, cost = losses(b, lambda: shootDown(a, b))
            check(lay and cost and min(cost) == 12 and not any(c % 12 for c in cost), "%s gets %s, %s: an M4 bullet costs 12: %s" % (a.name, b.name, what, cost))
        wear(b, "cj")
    p.lua("require('fight').cancel()")
    waitFor(lambda: p.free() and q.free(), 25)


def everyPlace(p, port):
    p.g.send("net host " + HEX % port)
    waitFor(lambda: p.phase() == "free", 20)
    waitFor(lambda: p.lua("return multiplayer.active()") == "true", 30)
    for n in range(1, int(p.lua("return #require('arena').PLACES")) + 1):
        p.lua("F = {id = %d, place = %d, x = 0, y = 0, z = 0, others = function() return {} end} L = require('arena').spots(F)" % (n, n))
        count = int(p.lua("return #L"))
        check(count >= 8, "place %d: %d spots" % (n, count))
        for arms, low, high in ((2, 35, 65), (4, 12, 28)):
            p.lua("F.arms = %d A = require('arena') a, b = A.first(F, 1, 2), A.first(F, 2, 2)" % arms)
            far = float(p.lua("return require('track').flat(a, b)"))
            check(low < far < high, "place %d: two begin %.0f m apart" % (n, far))
        off = []
        for k in range(1, count + 1):
            p.lua("DONE = nil thread(function() require('arena').go(F, L[%d]) DONE = true end)" % k)
            waitFor(lambda: p.lua("return DONE") == "true", 12)
            time.sleep(0.4)
            v = p.lua("local x, y, z = player.position() return z - L[%d].z, world.groundZ(x, y, z + 1) - L[%d].z, x - L[%d].x, y - L[%d].y, x, y, z" % (k, k, k, k)).split()
            if not (0.5 < float(v[0]) - float(v[1]) < 1.5 and abs(float(v[1])) < 3 and abs(float(v[2])) + abs(float(v[3])) < 1.5):
                off.append((k, v))
            if k in (1, 1 + count // 3, 1 + 2 * count // 3):
                p.picture("place%d_%d" % (n, k))
        check(not off, "place %d: the ground is there at every spot %s" % (n, off or ""))
    p.lua("player.setControl(true)")


def main():
    what = sys.argv.pop(1) if len(sys.argv) > 1 and sys.argv[1] in ("two", "four", "phone", "fists", "list", "looks", "skins", "places", "muscle") else "two"
    ap = gamectl.hidden_parser(__doc__, 49900, keep=True, save="outside")
    ap.add_argument("--shots", help="a folder for pictures")
    a = ap.parse_args()
    count = {"two": 2, "four": 4, "phone": 2, "fists": 2, "list": 2, "looks": 2, "skins": 2, "places": 1, "muscle": 2}[what]
    mods = [target_mod(tempfile.mkdtemp(prefix="fight_mod_"))] if what == "skins" else None
    games = [gamectl.HiddenGame(a.exe, a.iso, a.data, a.port + i, keep=a.keep, prefix="fight_%d_" % i, save=a.save, mods=mods, env=dict({"SA_MODS": "1" if mods else "0"}, **(PHONE if what == "looks" and i else {}))) for i in range(count)]
    try:
        together(*[g.boot for g in games])
        for g in games:
            g.run("trainer weather 1", "trainer time 12 0")
        people = [Fighter(g, n, a.shots) for g, n in zip(games, ("host", "guest", "third", "fourth"))]
        {"two": two, "four": four, "phone": onPhone, "fists": boxing, "list": longList, "looks": looks, "skins": skins, "places": everyPlace, "muscle": blows}[what](*people, a.port + 50)
        for p in people:
            p.clean()
    finally:
        for g in games:
            g.close()
        if mods:
            shutil.rmtree(os.path.dirname(mods[0]))
    print("%d failed" % len(check.fails))
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
