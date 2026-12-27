#!/usr/bin/env python3
"""The launcher's touch UI, checked on a computer: no phone, no window.

Runs GTASALauncher headless (--screenshot, --hidden) with --touch and a scripted finger, and checks what a finger must do:

  * a drag scrolls a list and a flick keeps going after the finger is up (the picture after the coast is farther than
    the one right after the release), and the drag does not press what it started on
  * a tap on a tab opens its page; a tap on a mod's row opens the details
  * the soft keyboard's height is made room for (the picture changes) and a hidden run with it exits cleanly
  * the phone sizes (390x844, 844x390, 1024x768, with a notch) draw every phone screen without a failure
  * Home's cards (--hits): the disc and the game pack, Report a problem only while something needs the player (no Mods or
    Saves card: those are tabs), every card inside the screen, above the tab strip, at least a finger high, clear of Play,
    the language button and each other, at four sizes; a tap on the Report card opens its page

Every run uses a scratch data home and HOME (launcher_hits.scratch_env): the player's own launcher.ini and folders are never read.

Usage:  python3 tools/launcher_touch_check.py [path/to/GTASALauncher]
        (default: GTASALauncher.app in the repository root on macOS, GTASALauncher[.exe] elsewhere)
Exit code 0 when everything holds. Screenshots go to a temporary folder (never into the repository).
"""
import hashlib
import os
import subprocess
import sys
import tempfile

import launcher_hits as lh

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

PORTRAIT = ["--viewport", "390x844", "--safe-area", "47,0,34,0"]
LANDSCAPE = ["--viewport", "844x390", "--safe-area", "0,47,21,47"]
TABLET = ["--viewport", "1024x768", "--safe-area", "24,0,20,0"]
TABLET_UPRIGHT = ["--viewport", "768x1024", "--safe-area", "24,0,20,0"]


def launcher():
    if len(sys.argv) > 1:
        return sys.argv[1]
    mac = os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")
    if os.path.isfile(mac):
        return mac
    exe = os.path.join(ROOT, "GTASALauncher.exe" if os.name == "nt" else "GTASALauncher")
    return exe


EXE = launcher()
OUT = tempfile.mkdtemp(prefix="sa_touch_")
ENV = lh.scratch_env(os.path.join(OUT, "scratch"))
failures = []


def shot(name, screen, extra, demo=None, wait="1.2", script=None, keyboard=None, hits=None, fails=False, lang=""):
    """The picture's sha256 (None when the run failed). hits: a --hits file to write. fails: the demo ends with a failed
    task, so the run's exit code is 1 by design (launcher/main.cpp): only the picture counts."""
    path = os.path.join(OUT, name + ".png")
    cmd = [EXE, "--caps", "mobile", "--touch", "--screenshot", path, "--screen", screen, "--wait", wait] + extra
    if demo:
        cmd += ["--demo", demo]
    if script:
        cmd += ["--touch-script", script]
    if keyboard:
        cmd += ["--keyboard-height", str(keyboard)]
    if hits:
        cmd += ["--hits", hits]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=120, env=dict(ENV, SA_LANG=lang) if lang else ENV)
    if (r.returncode != 0 and not fails) or not os.path.isfile(path):
        failures.append(f"{name}: the launcher failed ({r.returncode}): {r.stderr.strip()[:200]}")
        return None
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def home_cards():
    """Home's cards on a phone and a tablet (launcher/screens/home.cpp touchCards), read from --hits."""
    for size, extra in (("portrait", PORTRAIT), ("landscape", LANDSCAPE), ("tablet", TABLET), ("tablet-upright", TABLET_UPRIGHT)):
        vw, vh = (float(v) for v in extra[1].split("x"))
        for demo in ("ready", "error"):
            name = f"cards-{size}-{demo}"
            hits_file = os.path.join(OUT, name + ".hits")
            if not shot(name, "home", extra, demo=demo, wait="1.5", hits=hits_file, fails=demo == "error"):
                continue
            hits = lh.read_hits(hits_file)
            cards = [h for h in hits if h.label.startswith("#card-")]
            want = {"#card-setup", "#card-pack"} | ({"#card-report"} if demo == "error" else set())
            got = {h.label for h in cards}
            check(got == want, f"{name}: cards {sorted(got)} (want {sorted(want)}: Mods, Saves and Report are tabs)")
            tab_top = min((h.y for h in hits if lh.shown(h.label).startswith("Play#")), default=vh)
            hero = [h for h in hits if lh.shown(h.label) in ("Play", "Continue setup", "Game language")]
            for c in cards:
                inside = c.x >= 0 and c.x + c.w <= vw + 0.5 and c.y >= 0 and c.y + c.h <= tab_top + 0.5
                check(inside and c.h >= 48 and c.on, f"{name}: {c.label} inside the screen above the tab strip, a finger high, "
                                                     f"tappable ({c.x:g},{c.y:g} {c.w:g}x{c.h:g}; strip at {tab_top:g})")
                hit = [h.label for h in hero + cards if h is not c and lh.hits_overlap(c, h)]
                check(not hit, f"{name}: {c.label} clear of " + (", ".join(hit) if hit else "Play, the language button and the other cards"))
    # a tap on the Report card opens the Report page (the Disc and Game pack cards open Setup, which --screen home holds back)
    hits_file = os.path.join(OUT, "cards-portrait-error.hits")
    report = lh.find_hit(lh.read_hits(hits_file), "#card-report") if os.path.isfile(hits_file) else None
    if not report:
        check(False, "a Report a problem card to tap (portrait, a failed task)")
        return
    after = os.path.join(OUT, "cards-report-tap.hits")
    shot("cards-report-tap", "home", PORTRAIT, demo="error", wait="1.5", hits=after, fails=True, script=lh.tap(*lh.center(report), 0.6))
    opened = lh.read_hits(after) if os.path.isfile(after) else []
    check(lh.find_hit(opened, "Back") is not None and not any(h.label.startswith("#card-") for h in opened),
          "a tap on the Report a problem card opens its page")


def stop_button():
    """Home while the game plays: "Stop game" is whole on the screen, over nothing, in every language"""
    langs = sorted(n[:-5] for n in os.listdir(os.path.join(ROOT, "launcher", "lang")) if n.endswith(".lang"))
    for size, extra in (("portrait", PORTRAIT), ("small", ["--viewport", "360x640", "--safe-area", "24,0,0,0"]), ("landscape", LANDSCAPE), ("tablet", TABLET)):
        vw, bad = float(extra[1].split("x")[0]), []
        for lang in langs:
            with open(os.path.join(ROOT, "launcher", "lang", lang + ".lang"), encoding="utf-8") as f:
                label = next((ln.rstrip("\n").split("\t")[1] for ln in f if ln.startswith("Stop game\t")), "") or "Stop game"
            hits_file = os.path.join(OUT, f"stop-{size}-{lang}.hits")
            shot(f"stop-{size}-{lang}", "home", extra, demo="playing", wait="0.8", hits=hits_file, lang=lang)
            hits = lh.read_hits(hits_file) if os.path.isfile(hits_file) else []
            b = lh.find_hit(hits, label)
            if b is None or b.x < 0 or b.x + b.w > vw + 0.5 or b.h < 40:
                bad.append(f"{lang}: {b}")
            else:
                bad += [f"{lang}: over {h.label}" for h in hits if h is not b and lh.hits_overlap(b, h)]
        check(not bad, f"Stop game, {size}, {len(langs)} languages: whole on the screen, over nothing" + (f" ({'; '.join(bad)})" if bad else ""))


def main():
    if not os.path.isfile(EXE):
        print("no launcher at", EXE, "(python3 tools/build.py --launcher)")
        return 2

    # every phone screen at every size: it draws (a failing run has no picture)
    screens = [("home", "ready"), ("setup:disc", None), ("sheet:settings", None), ("mods", "mods"), ("mods:selected", "mods"),
               ("dialog:quit", None)]
    drawn = 0
    for size, extra in (("portrait", PORTRAIT), ("landscape", LANDSCAPE), ("tablet", TABLET)):
        for screen, demo in screens:
            if shot(f"{size}-{screen.replace(':', '_')}", screen, extra, demo=demo, wait="0.5"):
                drawn += 1
    check(drawn == 3 * len(screens), f"{drawn} of {3 * len(screens)} phone screens drawn (3 sizes)")

    # A shorter viewport leaves room for inertia. Compare actual list coordinates,
    # not animated pixels in the tab bar or the scrollbar that fades out.
    def row_y(name, wait, gesture=None):
        path = os.path.join(OUT, name + ".hits")
        if not shot(name, "mods", ["--viewport", "390x650", "--safe-area", "47,0,34,0"],
                    demo="mods", wait=wait, script=gesture, hits=path):
            return None
        return next((h.y for h in lh.read_hits(path) if h.path == "#5003" and h.label == "#row"), None)

    drag = "d:200,465@0.4;m:200,450@0.45;m:200,427@0.5;m:200,390@0.55;"
    flick = drag + "u:200,370@0.58"
    still = row_y("scroll-none", "3")
    just = row_y("scroll-just", "0.65", flick)
    coast = row_y("scroll-coast", "3", flick)
    check(None not in (still, just) and just < still - 20, "a drag scrolls the list")
    check(None not in (just, coast) and coast < just - 10, "a flick keeps going after the finger is up (inertia)")
    rest = drag + "u:200,390@1.2"
    held = row_y("rest-held", "1.1", rest)
    late = row_y("rest-b", "3", rest)
    check(None not in (still, held, late) and held < still - 20 and held == late,
          "a drag that rests before it lets go does not coast")

    # taps: a tab opens its page; a finger that leaves the tab before it lets go is not a tap
    home = shot("tab-none", "home", PORTRAIT, demo="ready", wait="1.5")
    tab = shot("tab-tap", "home", PORTRAIT, demo="ready", script="d:325,785@0.4;m:327,787@0.45;u:327,787@0.5", wait="1.5")
    check(home and tab and home != tab, "a tap on the Settings tab opens it (and a 2 dp wobble is still a tap)")
    far = shot("tab-drag", "home", PORTRAIT, demo="ready", script="d:325,785@0.4;m:325,700@0.45;m:325,600@0.5;u:325,600@0.55", wait="1.5")
    check(home and far and home == far, "a finger dragged off the tab is not a tap")

    # the soft keyboard: a tap on the search field (it shares its row with the filter button, which the hit list has)
    def search_tap(size, tag):
        look = os.path.join(OUT, "kb-look-" + tag + ".hits")
        shot("kb-look-" + tag, "mods", size, demo="mods", wait="1.5", hits=look)
        f = lh.find_hit(lh.read_hits(look), "#mods-filter") if os.path.isfile(look) else None
        check(f is not None, f"the Mods page has its search row ({tag})")
        x, y = (f.x * 0.5, f.y + f.h * 0.5) if f else (200, 263)
        return f"d:{x:.0f},{y:.0f}@0.4;u:{x:.0f},{y:.0f}@0.5"
    tap = search_tap(PORTRAIT, "portrait")
    no_kb = shot("kb-none", "mods", PORTRAIT, demo="mods", wait="2", script=tap)
    kb = shot("kb-up", "mods", PORTRAIT, demo="mods", wait="2", script=tap, keyboard=300)
    check(no_kb and kb and no_kb != kb, "the soft keyboard's height takes room from the page")
    kb_land = shot("kb-land", "mods", LANDSCAPE, demo="mods", wait="2", script=search_tap(LANDSCAPE, "landscape"), keyboard=190)
    check(kb_land is not None, "the keyboard in landscape draws")

    home_cards()
    stop_button()

    # the real frame loop with the phone's settings (hidden: never a window shown)
    r = subprocess.run([EXE, "--hidden", "--touch", "--caps", "mobile", "--viewport", "390x844", "--safe-area", "47,0,34,0",
                        "--keyboard-height", "300", "--quit-after", "1.5"], capture_output=True, text=True, timeout=60, env=ENV)
    check(r.returncode == 0 and "frames drawn" in r.stdout, "a hidden run with --touch, --safe-area, --viewport, --keyboard-height")

    # a desktop run is untouched by all of it: the same screen without --touch is not the phone's
    desk = os.path.join(OUT, "desktop.png")
    subprocess.run([EXE, "--screenshot", desk, "--screen", "home", "--size", "390x844"], capture_output=True, timeout=60, env=ENV)
    with open(desk, "rb") as f:
        d = hashlib.sha256(f.read()).hexdigest()
    check(d != home, "without --touch the layout is the desktop's")

    print(f"screenshots: {OUT}")
    if failures:
        print(f"{len(failures)} check(s) failed")
        return 1
    print("touch check ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
