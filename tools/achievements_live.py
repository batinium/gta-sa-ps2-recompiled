#!/usr/bin/env python3
"""Hidden-run check of the achievements on the game (src/game/sa_achievements.*, docs/ACHIEVEMENTS.md "Frames", "What counts"):
one silent hidden game (tools/gamectl.py HiddenGame, game slot, PS2X_HIDDEN=1 PS2X_AUDIO_SIM=1), the local debug set (a canned
JSON, no network, no account), a copy of ONE PS2 save on the scratch memory card.

    python3 tools/achievements_live.py --exe build/sa --iso DISC.iso --save "<mc0>/BASLUS-20946GTA50000/1  Into the Country.b" \\
        --set tools/achievements_debug_set.json --shots DIR [--cap 60|30] [--off] [--steps frames,unlock,touch,lua,cheat]

Steps (default all, in this order; `lua` and `cheat` lock the session, so they come last and one per run is the clean test):
  frames  evaluations per VBlank in the front end, while the save loads, in play and in the pause menu: the `ach` counters
          (doframes, vblank_tick) sampled four times a second; every interval must hold one evaluation per VBlank.
  unlock  the pause menu opened (a debug achievement watches the menu byte) unlocks: the card is drawn (screenshot).
  touch   the touch overlay on, a demo unlock card: it must sit below the touch top row (`achcard state` rowused / rownow).
  lua     a Lua mod that reads does not lock; one call that changes the game (player.addMoney) does ("a Lua mod ...").
  cheat   the real PS2 code HESOYAM on the pad (padhold): the game's cheat function fires, the session locks, no more unlocks.
--off: achievements off (SA_ACHIEVEMENTS unset): `ach` says enabled=0, a typed cheat still records the lock, no card is made,
nothing runs per VBlank. Exits non-zero when a check fails. The screenshots are for the eye (never commit them).
"""
import argparse
import os
import re
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402

FAILS = []
BTN = {"R1": 0x0800, "R2": 0x0200, "L1": 0x0400, "X": 0x4000, "LEFT": 0x0080, "DOWN": 0x0040, "RIGHT": 0x0020, "UP": 0x0010}
HESOYAM = ["R1", "R2", "L1", "X", "LEFT", "DOWN", "RIGHT", "UP", "LEFT", "DOWN", "RIGHT", "UP"]  # the PS2 code, as typed on the pad


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    if not ok:
        FAILS.append(what)


def fields(reply):
    return {k: v for k, v in re.findall(r"(\w+)=(\"[^\"]*\"|\[[^\]]*\]|[^ ]*)", reply)}


def ach(g):
    return fields(g.send("ach", 60.0))


def sample(g, seconds, label):
    """`ach` four times a second for `seconds`: evaluations per VBlank in every interval, per wall second."""
    rows = []
    t_end = time.time() + seconds
    while time.time() < t_end:
        f = ach(g)
        # `vblank_tick` is the last tick evaluated: before the first evaluation it is 0 (rows without a frame yet are left out, the
        # first evaluating look is the baseline)
        if "doframes" in f and int(f["doframes"]) > 0:
            rows.append((time.time(), int(f["doframes"]), int(f["vblank_tick"]), int(f["idles"])))
        time.sleep(0.25)
    out = {"label": label, "n": len(rows)}
    if len(rows) < 2:
        return out
    ratios = [(b[1] - a[1]) / (b[2] - a[2]) for a, b in zip(rows, rows[1:]) if b[2] > a[2]]
    dt = rows[-1][0] - rows[0][0]
    out.update({"evals_per_s": (rows[-1][1] - rows[0][1]) / dt, "vblanks_per_s": (rows[-1][2] - rows[0][2]) / dt,
                "per_vblank_min": min(ratios) if ratios else 0.0, "per_vblank_max": max(ratios) if ratios else 0.0,
                "total_evals": rows[-1][1] - rows[0][1], "total_vblanks": rows[-1][2] - rows[0][2], "idles": rows[-1][3] - rows[0][3]})
    print("  %-18s %5.1f evals/s, %5.1f VBlanks/s, evals per VBlank %.2f..%.2f (%d evals for %d VBlanks, %d idles)" % (
        label, out["evals_per_s"], out["vblanks_per_s"], out["per_vblank_min"], out["per_vblank_max"], out["total_evals"],
        out["total_vblanks"], out["idles"]), flush=True)
    return out


def exact(s, what):
    # one evaluation per VBlank: every interval between two looks holds as many evaluations as VBlanks (the count of the
    # looks is racy by one VBlank, so the bounds are 0.8 .. 1.2 over an interval and exactly the totals' difference <= 2)
    check(s.get("n", 0) > 4 and abs(s["total_evals"] - s["total_vblanks"]) <= 2 and s["idles"] == 0, "%s: %d evaluations for %d VBlanks, no idle" % (
        what, s.get("total_evals", -1), s.get("total_vblanks", -1)))


def card_state(g):
    return fields(g.send("achcard state"))


def wait_card(g, tries=80):
    for _ in range(tries):
        s = card_state(g)
        if s.get("drawn") == "1" and float(s.get("slide", "0")) >= 0.999:
            s["r"] = [float(v) for v in s["rect"].split(",")]
            return s
        time.sleep(0.15)
    return None


def pad_press(g, name, hold=0.14, gap=0.14):
    g.send("padhold %04x" % BTN[name])
    time.sleep(hold)
    g.send("padhold 0")
    time.sleep(gap)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True, help="the game executable (a quick build)")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--port", type=int, default=47641)
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder (game.log)")
    ap.add_argument("--save", required=True, help="a PS2 save (.b) inside its memory-card folder (copied, never written)")
    ap.add_argument("--set", dest="debug_set", required=True, help="the debug set JSON")
    ap.add_argument("--shots", required=True)
    ap.add_argument("--cap", type=int, default=60)
    ap.add_argument("--off", action="store_true")
    ap.add_argument("--steps", default="frames,unlock,touch,lua,cheat")
    ap.add_argument("--boot-timeout", type=float, default=900.0)
    a = ap.parse_args()
    steps = a.steps.split(",")
    os.makedirs(a.shots, exist_ok=True)
    work = tempfile.mkdtemp(prefix="achlive_")
    data = os.path.join(work, "data")
    folder = os.path.dirname(os.path.abspath(a.save))
    dst = os.path.join(data, "mc0", os.path.basename(folder))
    os.makedirs(dst)
    for name in os.listdir(folder):  # the save, its icons and the folder's own file; no other slot
        p = os.path.join(folder, name)
        if os.path.isfile(p) and (not name.endswith(".b") or p == os.path.abspath(a.save)):
            shutil.copy2(p, dst)
    os.makedirs(os.path.join(data, "mc1"))
    os.makedirs(os.path.join(data, "cache"))
    # a tiny Lua mod: reads at load (no lock), calls on request (the control channel's `lua exec`)
    mod = os.path.join(data, "mods", "achtest")
    os.makedirs(os.path.join(mod, "scripts"))
    with open(os.path.join(mod, "mod.ini"), "w") as fh:
        fh.write("name=achtest\nauthor=test\nversion=1\ndescription=a read-only script for the achievements check\n")
    with open(os.path.join(mod, "scripts", "main.lua"), "w") as fh:
        fh.write("local x, y, z = player.position()\nlog('loaded, player at ' .. tostring(x))\n")
    # This check exercises the optional strict policy in its own scratch home.
    os.makedirs(os.path.join(data, "achievements"), exist_ok=True)
    with open(os.path.join(data, "achievements", "eligibility.ini"), "w") as fh:
        fh.write("strict=1\n")
    env = {"PS2X_HIDDEN_WINDOW": "1280x720", "SA_HOME": data, "SA_HOME_LEGACY": "0"}
    if not a.off:
        env.update({"SA_ACHIEVEMENTS": "1", "SA_ACHIEVEMENTS_DEBUG_SET": os.path.abspath(a.debug_set)})
    with gamectl.HiddenGame(a.exe, a.iso, data, a.port, env=env, keep=a.keep, timeout=a.boot_timeout, copy_data=False, work=work) as g:
        if not g.wait(a.boot_timeout):
            sys.exit("game did not answer")
        print("cap:", g.send("timing cap %d" % a.cap))
        r = ach(g)
        check(("enabled" in r) and r["enabled"] == ("0" if a.off else "1"), "ach: enabled=%s" % r.get("enabled"))
        if a.off:
            check("doframes" not in r, "off: no client, no evaluation counters")
        # ---- the front end, then the save loads ----
        res = {}
        if not a.off:
            t0 = time.time()
            while time.time() - t0 < 120 and int(ach(g).get("doframes", "0")) == 0:  # nothing is evaluated before the game's main loop runs
                time.sleep(0.25)
            f = ach(g)
            print("  first evaluation after %.1f s: doframes=%s vblank_tick=%s idles=%s (idle runs while the game boots: no frame yet)" % (
                time.time() - t0, f.get("doframes"), f.get("vblank_tick"), f.get("idles")))
            check(int(f.get("doframes", "0")) > 0, "the evaluation starts once the game's main loop runs")
        time.sleep(3.0)
        if "frames" in steps and not a.off:
            res["frontend"] = sample(g, 4.0, "front end")
            exact(res["frontend"], "front end (title / boot menu)")
        loads = []
        t_load = time.time()
        for _ in range(6):  # the boot menu opens on LOAD GAME with a save on mc0: 6 presses load slot 1
            g.send("press Shift 150", 30.0)
            if "frames" in steps and not a.off:
                loads.append(sample(g, 1.2, "loading (press)"))
            else:
                time.sleep(1.2)
        end = time.time() + 240
        while time.time() < end and " foot " not in " %s " % g.send("ctx", 30.0):
            g.send("press Shift 150", 30.0)
            if "frames" in steps and not a.off:
                loads.append(sample(g, 2.0, "loading"))
            else:
                time.sleep(2.0)
        else:
            if time.time() >= end:
                check(False, "CJ never on foot")
        if loads:
            tot_e = sum(s.get("total_evals", 0) for s in loads)
            tot_v = sum(s.get("total_vblanks", 0) for s in loads)
            worst = [s for s in loads if s.get("n", 0) > 1 and abs(s["total_evals"] - s["total_vblanks"]) > 2]
            check(tot_v > 100 and not worst and abs(tot_e - tot_v) <= 4 * len(loads), "while the save loads (%.0f s): %d evaluations for %d VBlanks" % (
                time.time() - t_load, tot_e, tot_v))
        time.sleep(6.0)
        if "frames" in steps and not a.off:
            res["play"] = sample(g, 10.0, "play (cap %d)" % a.cap)
            exact(res["play"], "play at cap %d" % a.cap)
            t1 = g.send("timing")
            time.sleep(5.0)
            t2 = g.send("timing")
            f1, f2 = gamectl.reply_fields(t1), gamectl.reply_fields(t2)
            try:
                print("  game fps over 5 s: %.1f (frames %s -> %s)" % ((float(f2["frames"]) - float(f1["frames"])) / 5.0, f1["frames"], f2["frames"]))
            except (KeyError, ValueError):
                pass
        # ---- the pause menu: evaluated like any frame; a debug achievement watches the menu byte ----
        if "unlock" in steps and not a.off:
            g.send("press Escape 150")
            time.sleep(1.5)
            print("  pause menu up:", g.send("ctx", 30.0)[:80])
            res["pause"] = sample(g, 5.0, "pause menu")
            exact(res["pause"], "pause menu")
            f = ach(g)
            check("9002" in f.get("unlocked", ""), "the pause menu unlocked the menu-byte achievement (%s)" % f.get("unlocked"))
            g.send("press Escape 150")
            time.sleep(1.0)
            s = wait_card(g)
            check(s is not None, "the unlock card is drawn")
            g.send("screenshot " + os.path.join(a.shots, "01_unlock_card.png"))
            if s:
                print("  card:", s.get("title"), s.get("rect"))
        if "touch" in steps:
            # the same demo card twice in a row, the touch overlay switched on in between: the second must be placed again, below the
            # touch top row (a placement kept from the first card, made without the overlay, put it over the row)
            g.send("touch viewport 1280 720")
            time.sleep(2.0)
            g.send("achcard clear")
            time.sleep(0.4)
            g.send("achcard demo unlock")
            s1 = wait_card(g)
            check(s1 is not None, "touch off: the demo card is drawn")
            g.send("achcard clear")
            time.sleep(0.4)
            g.send("touch on")
            time.sleep(2.5)
            g.send("achcard demo unlock")
            s = wait_card(g)
            check(s is not None, "touch on: the demo card is drawn")
            if s:
                row = float(s.get("rownow", "0"))
                print("  touch top row bottom (now) %.1f, used by the placement %s, card rect %s (first card %s)" % (
                    row, s.get("rowused"), s.get("rect"), s1.get("rect") if s1 else "-"))
                check(row > 0.0, "the touch overlay's top row is known (rownow %.1f)" % row)
                check(s["r"][1] >= row, "the card sits below the touch top row (card top %.1f, row bottom %.1f)" % (s["r"][1], row))
                check(float(s.get("rowused", "0")) > 0.0, "the placement used the top row (rowused %s)" % s.get("rowused"))
            g.send("screenshot " + os.path.join(a.shots, "02_touch_card.png"))
            g.send("touch off")
            g.send("achcard clear")
            time.sleep(1.0)
        # ---- sources that lock ----
        if "lua" in steps:
            print("mods allow:", g.send("mods allow achtest", 30.0)[:100])
            print("lua reload:", g.send("lua reload achtest", 30.0)[:100])
            time.sleep(3.0)
            print("lua list:", g.send("lua list", 30.0)[:160])
            f = ach(g)
            check(f.get("locked") == "0", "a Lua mod that is loaded and only reads has not locked (locked=%s)" % f.get("locked"))
            print("lua read:", g.send("lua exec achtest return player.position()", 30.0)[:100])
            check(ach(g).get("locked") == "0", "player.position() (a read) did not lock")
            print("lua call:", g.send("lua exec achtest return player.addMoney(1)", 30.0)[:100])
            time.sleep(1.0)
            f = ach(g)
            check(f.get("locked") == "1" and "Lua" in f.get("reason", ""), "player.addMoney locked the session (%s)" % f.get("reason"))
            if not a.off:
                time.sleep(1.5)
                s = wait_card(g)
                check(s is not None, "the Locked card is drawn")
                g.send("screenshot " + os.path.join(a.shots, "03_locked_card.png"))
        if "cheat" in steps:
            before = ach(g)
            cards0 = card_state(g).get("started")
            for name in HESOYAM:
                pad_press(g, name)
            time.sleep(1.5)
            f = ach(g)
            check(int(f.get("buttoncheats", "0")) > int(before.get("buttoncheats", "0")), "the typed code ran the game's cheat function (buttoncheats %s -> %s)" % (
                before.get("buttoncheats"), f.get("buttoncheats")))
            check(f.get("locked") == "1", "the typed cheat locked the session (reason %s)" % f.get("reason"))
            if a.off:
                s = card_state(g)
                check(s.get("started") == cards0 and s.get("active") == "0", "achievements off: no card was made (started %s -> %s)" % (cards0, s.get("started")))
                check("doframes" not in f, "achievements off: nothing evaluated, no client")
            else:
                n = f.get("unlocked", "")
                time.sleep(3.0)
                check(ach(g).get("unlocked", "") == n, "no unlock after the lock")
        print("ach (end):", g.send("ach", 60.0)[:600])
    print("FAILS: %s" % FAILS if FAILS else "all ok")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
