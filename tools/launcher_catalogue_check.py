#!/usr/bin/env python3
"""Mods > Catalogue in the launcher (docs/MOD_PACKS.md "The page"): the search, the filters, the sections, with the built-in list and with
made-up ones, on a computer's and a phone's window. Hidden runs only (--screenshot, never a window); every folder is a scratch one and
nothing is fetched but from a server of its own on 127.0.0.1. The rules behind it without a launcher: tools/catalogue_view_check.py.

  * every entry stands in the section of its category, no empty section; a press folds one, launcher.ini keeps it, the next start has it
  * a search opens every section, takes words in any order without accents, finds older names; its X empties it; Tab and Enter reach it
  * the filters: only those that change something are offered, Clear ends them, an open card stays
  * Tab goes on below the edge and the list follows; a dropped file opens its card in a folded section
  * a list without categories (one from before the key) is one plain list; an unknown or damaged category goes under Other
  * 300 made-up entries: the time a frame takes, and the whole way down in reach
  * a phone (upright, on its side): nothing past the edge, 48 dp to hit, in every language
  * Refresh catalogue, for every game: asked for on the press alone, with the game's name and nothing about the player; a newer, the same and
    an older list, another game's, an empty one, rubbish, an unknown category, 404, no network; what was taken is there at the next start

    python3 tools/launcher_catalogue_check.py [--keep DIR] [--online] [path/to/GTASALauncher]
    python3 tools/launcher_catalogue_check.py --game bully|stories [--keep DIR] [path/to/the launcher]
--online, and any other game than San Andreas: Refresh catalogue alone (the rest above is about San Andreas' entries).
--keep DIR: the pictures stay in DIR. Exit code 0 when everything holds.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402  Checks: the ok / FAIL lines
import launcher_hits as lh  # noqa: E402
import mod_packs  # noqa: E402

KEEP = lh.pop_option(sys.argv, "--keep")
GAME = lh.pop_option(sys.argv, "--game") or "sa"
mod_packs.select_game(GAME)


def catalogue_launcher_path():
    name = mod_packs.games.load(GAME).get("launcher")
    if GAME == "sa" or [a for a in sys.argv[1:] if not a.startswith("--")]:
        return lh.launcher_exe()
    mac = os.path.join(lh.ROOT, name + ".app", "Contents", "MacOS", name)
    return mac if os.path.isfile(mac) else os.path.join(lh.ROOT, name + (".exe" if os.name == "nt" else ""))


EXE = catalogue_launcher_path()
check = gamectl.Checks()
DESKTOP = ["--size", "1100x700"]
TALL = ["--size", "1100x2400"]
UPRIGHT = ["--caps", "mobile", "--touch", "--viewport", "360x807", "--scale", "2", "--safe-area", "32,0,16,0"]
SIDEWAYS = ["--caps", "mobile", "--touch", "--viewport", "807x360", "--scale", "2", "--safe-area", "0,32,16,32"]
TABLET = ["--caps", "mobile", "--touch", "--viewport", "820x1180", "--scale", "1", "--safe-area", "24,0,16,0"]
SMALL = ["--size", "720x480"]
LANGUAGES = ("en", "de", "es", "fr", "id", "it", "pl", "pt-BR", "ru", "tr")
TAB, ENTER = "k:9", "k:13"
RECIPES = mod_packs.recipe_docs()


class Page:
    """The page with a list of its own (None: the built-in one), a launcher.ini and installed mods {folder: (pack id, version)}."""

    def __init__(self, work, name, recipes=None, ini="", mods=None):
        self.name, self.work = name, os.path.join(work, name)
        self.mods = os.path.join(self.work, "mods")
        os.makedirs(self.mods)
        for folder, (pack, version) in (mods or {}).items():
            os.makedirs(os.path.join(self.mods, folder))
            with open(os.path.join(self.mods, folder, "a.dff"), "w") as f:
                f.write(folder)
            with open(os.path.join(self.mods, folder, "mod.ini"), "w") as f:
                f.write("name=%s\npack=%s\npack_id=%s\npack_version=%s\n" % (folder, folder, pack, version))
        self.env = lh.scratch_env(os.path.join(self.work, "env"), SA_MODS_DIR=self.mods, SA_LAUNCHER_SAVE_SETTINGS="1")
        self.build = os.path.join(self.work, "env", "home")
        os.makedirs(self.build, exist_ok=True)
        self.ini = os.path.join(self.build, "launcher.ini")
        if ini:
            with open(self.ini, "w") as f:
                f.write(ini)
        if recipes is not None:
            with open(os.path.join(self.build, "catalogue.json"), "w") as f:
                json.dump({"format": 1, "serial": 2000000000, "recipes": recipes}, f)

    def run(self, shot, view, script="", wait=1.2, lang="en"):
        """The widgets of the last frame."""
        png = os.path.join(self.work, "%s-%s.png" % (self.name, shot))
        hits = png[:-4] + ".hits"
        cmd = [EXE, "--screenshot", png, "--screen", "mods:packs", "--wait", str(wait), "--hits", hits, *view]
        if script:
            cmd += ["--touch-script", script]
        r = subprocess.run(cmd, env=dict(self.env, SA_LANG=lang), capture_output=True, text=True, timeout=300, cwd=self.work)
        if r.returncode:
            check(False, "%s %s: the launcher runs (%s)" % (self.name, shot, r.stderr.strip()[:200]))
            return []
        return lh.read_hits(hits)

    def saved(self):
        with open(self.ini, encoding="utf-8") as f:
            return next((line.split("=", 1)[1].split() for line in f if line.startswith("folded_categories=")), [])


def shown_sections(hits):
    return [h.label[len("#cat-section-"):] for h in hits if h.label.startswith("#cat-section-")]


def shown_rows(hits):
    return [h.label[len("#row"):] for h in hits if h.label.startswith("#row") and len(h.label) > 4]


def press_on(hits, label, t, hover=True):
    h = lh.find_hit(hits, label) or next((x for x in hits if x.label.startswith(label) and x.on), None)
    if h is None:
        check(False, "%r is on the page" % label)
        return ""
    return lh.tap(*lh.center(h), t, hover=hover)


def type_text(hits, text, t):
    return lh.join(press_on(hits, "#cat-search-box", t), "t:%s@%g" % (text, t + 0.3))


def in_sections(recipes):
    out = {}
    for r in recipes:
        out.setdefault(r.get("category", "other"), []).append(r)
    return [(c, sorted(out[c], key=lambda r: r["name"].lower())) for c in mod_packs.CATEGORIES if c in out]


def built_in(work):
    page = Page(work, "ten")
    want = in_sections(RECIPES)
    hits = page.run("page", TALL)
    check(shown_sections(hits) == [c for c, _ in want], "the sections are the entries' categories, none empty (%s)" % shown_sections(hits))
    check(shown_rows(hits) == [r["id"] for _, rs in want for r in rs], "every entry stands in its section, by name (%s)" % shown_rows(hits))
    page.run("desktop", DESKTOP)
    first, entries = want[0]
    hits = page.run("folded", DESKTOP, press_on(hits, "#cat-section-" + first, 0.8), 1.6)
    left = [r["id"] for _, rs in want[1:] for r in rs]
    check(shown_sections(hits) == [c for c, _ in want] and shown_rows(hits) == left, "a press folds a section and leaves its heading (%s)" % shown_rows(hits))
    check(page.saved() == [first], "launcher.ini keeps it (%s)" % page.saved())
    hits = page.run("again", TALL)
    check(shown_rows(hits) == left, "folded at the next start")
    word = entries[0]["name"].split()[0].lower()
    hits = page.run("found", DESKTOP, type_text(hits, word, 0.8), 1.8)
    check(entries[0]["id"] in shown_rows(hits), "a search opens the folded section (%r: %s)" % (word, shown_rows(hits)))
    check(page.saved() == [first], "and does not change what is kept")
    clear = press_on(hits, "#cat-clear", 1.8)
    hits = page.run("cleared", TALL, lh.join(type_text(hits, word, 0.8), clear), 2.6)
    check(shown_rows(hits) == left and not lh.find_all(hits, "#cat-clear"), "the X empties the search, the section is folded again")
    hits = page.run("words", DESKTOP, type_text(hits, "natalia HD rosa", 0.8), 1.8)
    check(shown_rows(hits) == ["rosa-project-evolved"], "words in any order, over name, author and summary, without accents (%s)" % shown_rows(hits))
    hits = page.run("older-name", DESKTOP, type_text(hits, "rosa evolved", 0.8), 1.8)
    check(set(shown_rows(hits)) == {"rosa-project-evolved", "tde-20th-anniversary"}, "an older name (replaces) is found (%s)" % shown_rows(hits))
    hits = page.run("nothing", DESKTOP, type_text(hits, "no such mod", 0.8), 1.8)
    check(not shown_rows(hits) and not shown_sections(hits), "nothing found: no sections")
    hits = page.run("panel", DESKTOP, press_on(hits, "#cat-filter", 0.8), 1.6)
    check(not [h for h in hits if "#cat-filters" in h.path and h.label.startswith(("Installed", "Works on"))], "a filter that changes nothing is not offered")
    fold = press_on(hits, "Fold all categories", 1.6)
    hits = page.run("fold-all", DESKTOP, lh.join(press_on(hits, "#cat-filter", 0.8), fold), 2.4)
    check(not shown_rows(hits) and shown_sections(hits) == [c for c, _ in want] and len(page.saved()) == len(want), "Fold all folds all")
    # the keyboard alone: Tab to the first section, Enter opens it
    order = [h.label for h in hits if h.on]
    page.run("keys-look", DESKTOP)
    at = [h.label for h in page.run("keys-look", DESKTOP) if h.on].index("#cat-section-" + first)
    hits = page.run("keys", DESKTOP, lh.join(*["%s@%g" % (TAB, 0.8 + 0.05 * i) for i in range(at + 1)], "%s@%g" % (ENTER, 1.2 + 0.05 * at)), 2.2 + 0.05 * at)
    check(first not in page.saved() and len(shown_rows(hits)) > 0, "Tab and Enter open a section (%d stops, %s)" % (at + 1, page.saved()))
    box = [h.label for h in hits if h.on].index("#cat-search-box")
    hits = page.run("keys-search", DESKTOP, lh.join(*["%s@%g" % (TAB, 0.8 + 0.05 * i) for i in range(box + 1)], "%s@%g;t:snow@%g" % (ENTER, 1.8, 2.1)), 3)
    check(shown_rows(hits) == ["sa-snow-conversion"], "Tab and Enter reach the search (%s)" % shown_rows(hits))
    return order


def dropped(work):
    page = Page(work, "drop", ini="folded_categories=maps missions whole_game\n")
    folder = os.path.join(page.work, "Rosa", "RoSA Project Evolved")
    os.makedirs(folder)
    with open(os.path.join(folder, "rosa_a.txd"), "w") as f:
        f.write("x")
    hits = page.run("card", DESKTOP, "f:%s@0.8" % os.path.dirname(folder), 2)
    check("rosa-project-evolved" in shown_rows(hits) and bool(lh.find_all(hits, "Install")), "a dropped file opens its card in a folded section (%s)" % shown_rows(hits))


def filters(work):
    recipes = json.loads(json.dumps(RECIPES))
    for r in recipes:
        r.pop("needs_launcher", None)
        if r["id"] == "urbanize":
            r["platforms"] = dict.fromkeys(mod_packs.PLATFORMS, "not_yet")
        if r["id"] == "project-props":
            r["version"] = "9"
        if r["id"] in ("dyom", "dyom-fog"):
            r["category"] = "space ships" if r["id"] == "dyom" else ["a list"]
    page = Page(work, "filters", recipes, mods={"Project Props": ("project-props", "4.2"), "Xmas": ("xmas-megapack", "2023-12-30")})
    hits = page.run("page", TALL)
    check(shown_sections(hits)[-1] == "other" and set(shown_rows(hits)[-2:]) == {"dyom", "dyom-fog"}, "an unknown category and one that is no text go under Other")
    open_panel = press_on(hits, "#cat-filter", 0.8)
    panel = page.run("panel", DESKTOP, open_panel, 1.6)
    offered = [h.label for h in panel if "#cat-filters" in h.path]
    check([x for x in offered if x[-1].isdigit()] == ["Works on this device 9", "Installed 2", "Not installed 8", "Update available 1"], "four filters with their counts (%s)" % offered)
    for name, want in (("Works on this device", 9), ("Installed", 2), ("Not installed", 8), ("Update available", 1)):
        hits = page.run(name.split()[0].lower(), TALL, lh.join(open_panel, press_on(panel, name, 1.4)), 2.2)
        check(len(shown_rows(hits)) == want and bool(lh.find_all(hits, "Clear")), "%s: %d entries, and Clear (%d)" % (name, want, len(shown_rows(hits))))
    both = lh.join(open_panel, press_on(panel, "Installed", 1.4), press_on(panel, "#cat-search-box", 1.9), "t:fog@2.2")
    hits = page.run("all-hidden", DESKTOP, both, 3)
    check(not shown_rows(hits) and bool(lh.find_all(hits, "Clear")), "found but filtered away: the page says so, with Clear")
    hits = page.run("clear", DESKTOP, lh.join(both, press_on(hits, "Clear", 3)), 3.8)
    check(shown_rows(hits) == ["dyom-fog"] and not lh.find_all(hits, "Clear"), "Clear ends the filters and shows what was searched for (%s)" % shown_rows(hits))
    card = page.run("card-look", TALL, lh.join(open_panel, press_on(panel, "Not installed", 1.4)), 2.2)
    hits = page.run("open-card", TALL, lh.join(open_panel, press_on(panel, "Not installed", 1.4), press_on(card, "#rowproper-fixes", 2.2), press_on(panel, "Installed", 2.8)), 3.6)
    check(set(shown_rows(hits)) == {"proper-fixes", "project-props", "xmas-megapack"}, "an open card stays under a filter (%s)" % shown_rows(hits))
    hits = page.run("size", TALL, lh.join(open_panel, press_on(panel, "Download size", 1.4)), 2.2)
    maps = [r["id"] for r in sorted((r for r in recipes if r["category"] == "maps"), key=lambda r: (r["download_mb"] is None, r["download_mb"] or 0))]
    check(shown_rows(hits)[:len(maps)] == maps, "by size: the smallest first, the unknown ones last (%s)" % shown_rows(hits))
    return page


def without_categories(work):
    old = [{k: v for k, v in r.items() if k not in ("category", "needs_launcher")} for r in RECIPES]
    page = Page(work, "old-list", old)
    hits = page.run("page", TALL)
    check(shown_rows(hits)[:-1 if shown_rows(hits)[-1:] == [""] else None] == [r["id"] for r in old] and not shown_sections(hits) and not lh.find_all(hits, "#cat-filter"),
          "a list without the key: every entry, one plain list in its own order, no filters (%d)" % len(shown_rows(hits)))
    mixed = Page(work, "mixed-list", [old[0]] + [r for r in RECIPES if r["id"] == "dyom"])
    hits = mixed.run("page", TALL)
    check(shown_sections(hits) == ["missions", "other"], "an entry without the key among others: under Other (%s)" % shown_sections(hits))


def three_hundred():
    """A made-up list, only for this check."""
    colours = ("Red", "Blue", "Old", "New", "Quiet", "Loud", "Tiny", "Grand", "Rusty", "Shiny")
    things = {"vehicles": "Truck", "weapons": "Rifle", "peds": "Jacket", "maps": "Harbour", "audio": "Radio", "scripts": "Script", "ui": "Radar",
              "missions": "Heist", "whole_game": "Conversion", "other": "Thing"}
    out = []
    for i in range(300):
        c = mod_packs.CATEGORIES[(i * 7) % 10]
        r = json.loads(json.dumps(next(x for x in RECIPES if x["id"] == "project-props")))
        r.pop("needs_launcher", None)
        r.update(id="made-up-%03d" % i, name="%s %s %03d" % (colours[i % 9], things[c], i), authors=["Author %d" % (i % 23)], category=c,
                 summary="Made up for a test. It changes nothing.", download_mb=None if i % 5 == 0 else (i * 37) % 900 + 1)
        r["recognise"] = {"layout": "any", "folder_names": ["made up %d" % i], "file_names": ["made-up-%d" % i]}
        out.append(r)
    return out


def long_list(work):
    page = Page(work, "many", three_hundred())
    size = os.path.getsize(os.path.join(page.build, "catalogue.json"))
    check(size < 1 << 20, "300 entries are a list a launcher takes (%d KB of 1024)" % (size >> 10))
    top = page.run("page", DESKTOP)
    for name, view in (("desktop", DESKTOP), ("phone", UPRIGHT)):
        took = []
        for wait in (2, 12):  # the difference is 600 frames
            start = time.time()
            page.run("time-" + name, view, "m:300,400@0.1", wait)
            took.append(time.time() - start)
        ms = (took[1] - took[0]) / 600 * 1000
        print("     300 entries, %s: %.2f ms a frame" % (name, ms))
        check(ms < 8, "%s: a frame of 300 entries takes less than half of a 60 Hz one" % name)
    end = page.run("end", DESKTOP, ";".join("w:500,500,-60@%g" % (0.6 + 0.1 * i) for i in range(12)), 3)
    check("#row" in [h.label for h in end] and bool([r for r in shown_rows(end) if r.startswith("made-up")]), "the wheel reaches the end of the list")
    hits = page.run("found", DESKTOP, type_text(top, "033 author", 0.8), 1.8)
    check(shown_rows(hits) == ["made-up-033"], "one of 300 is found (%s)" % shown_rows(hits))
    tabs = 60
    hits = page.run("tabs", DESKTOP, ";".join("%s@%g" % (TAB, 0.8 + 0.05 * i) for i in range(tabs)), 5)
    check(bool(shown_rows(hits)) and shown_rows(hits)[0] != shown_rows(top)[0], "Tab goes on below the edge and the list follows")
    page.run("phone", UPRIGHT)
    with open(page.ini, "w") as f:
        f.write("folded_categories=" + " ".join(mod_packs.CATEGORIES) + "\n")
    hits = page.run("folded", DESKTOP)
    check(len(shown_sections(hits)) == 10 and not [r for r in shown_rows(hits) if r], "all folded: ten headings in one window")
    page.run("folded-phone", UPRIGHT)


def edges(hits, width, what, touch):
    over = [(h.label, h.x, h.w) for h in hits if h.x < -0.5 or h.x + h.w > width + 0.5]
    check(not over, "%s: nothing past the edge %s" % (what, over[:3] or ""))
    if not touch:
        return
    head = [h for h in hits if h.label.startswith(("#cat-", "#row"))]
    small = [(h.label, h.h) for h in head if h.h < 47.5 and h is not head[-1]]  # the last one goes on below the edge
    check(bool(head) and not small, "%s: 48 dp to hit %s" % (what, small[:3] or ""))


def phones(work, page):
    for name, view, width in (("upright", UPRIGHT, 360), ("sideways", SIDEWAYS, 807), ("tablet", TABLET, 820), ("small-window", SMALL, 720)):
        touch = "--touch" in view
        hits = page.run(name, view)
        edges(hits, width, name, touch)
        panel = page.run(name + "-panel", view, press_on(hits, "#cat-filter", 0.8, not touch), 1.6)
        edges(panel, width, name + " with the filters", False)
        script = lh.join(press_on(hits, "#cat-filter", 0.8, not touch), press_on(panel, "Not installed", 1.6, not touch), press_on(hits, "#cat-filter", 2.2, not touch))
        edges(page.run(name + "-filtered", view, script, 3), width, name + " filtered", False)
        fold = press_on(hits, "#cat-section-maps", 0.8, not touch)
        folded = page.run(name + "-folded", view, fold, 1.6)
        check("project-props" not in shown_rows(folded), "%s: a %s folds a section" % (name, "finger" if touch else "click"))
        page.run(name + "-unfold", view, press_on(folded, "#cat-section-maps", 0.8, not touch), 1.6)
        check("maps" not in page.saved(), "%s: and opens it" % name)
    for lang in LANGUAGES[1:]:
        hits = page.run("upright-" + lang, UPRIGHT, "", 1.2, lang)
        edges(hits, 360, lang, True)
        opened = page.run("upright-panel-" + lang, UPRIGHT, press_on(hits, "#cat-filter", 0.8, False), 1.6, lang)
        edges(opened, 360, lang + " with the filters", False)
        chips = [h for h in opened if "#cat-filters" in h.path and h.label[-1:].isdigit()]
        check(len(chips) == 4, "%s: four filters in the panel (%d)" % (lang, len(chips)))
        if chips:
            page.run("upright-filtered-" + lang, UPRIGHT, lh.join(press_on(hits, "#cat-filter", 0.8, False), lh.tap(*lh.center(chips[0]), 1.6), press_on(hits, "#cat-filter", 2.2, False)), 3, lang)


class Server:
    """Answers every GET with `answer` (status, body) and keeps the requests' (path, headers)."""

    def __init__(self):
        self.answer, self.asked = (404, b""), []
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                outer.asked.append((self.path, dict(self.headers.items())))
                status, body = outer.answer
                self.send_response(status)
                self.send_header("Content-Type", "text/plain; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *_):
                pass

        self.http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = "http://127.0.0.1:%d/catalogue.json" % self.http.server_address[1]
        threading.Thread(target=self.http.serve_forever, daemon=True).start()


class Online:
    """One player's folders; press() is one start of the launcher with the button pressed, look() one without."""

    def __init__(self, work, name, server):
        self.name, self.work, self.server = name, os.path.join(work, "online-" + name), server
        g = mod_packs.games.load(GAME)
        self.build = os.path.join(self.work, "env", "home") if GAME == "sa" else os.path.join(self.work, "build")  # not made: nothing was built yet
        extra = {} if GAME == "sa" else {g["build_folder"]["variable"]: self.build, g["data_folder"]["variable"]: os.path.join(self.work, "data")}
        self.env = lh.scratch_env(os.path.join(self.work, "env"), SA_MODS_DIR=os.path.join(self.work, "mods"), SA_LAUNCHER_SAVE_SETTINGS="1", **extra)
        self.kept = os.path.join(self.build, "catalogue.json")

    def run(self, shot, script="", wait=1.2, view=TALL, title=None, url=None):
        png = os.path.join(self.work, "%s-%s.png" % (self.name, shot))
        title = title or (mod_packs.TITLES[-1] if mod_packs.TITLES else None)
        cmd = [EXE] + (["--game", title] if title else []) + ["--screenshot", png, "--screen", "mods:packs", "--wait", str(wait), "--hits", png[:-4] + ".hits", "--state", *view]
        if script:
            cmd += ["--touch-script", script]
        r = subprocess.run(cmd, env=dict(self.env, SA_CATALOGUE_URL=url or self.server.url), capture_output=True, text=True, timeout=300, cwd=self.work)
        line = next((x for x in r.stdout.splitlines() if x.startswith("catalogue: ")), "catalogue: serial=0 entries=0 status=")
        self.status = line.split("status=", 1)[1]
        self.hits = lh.read_hits(png[:-4] + ".hits") if r.returncode == 0 else []
        self.rows = [x for x in shown_rows(self.hits) if x]
        return self

    def look(self, shot, **more):
        return self.run(shot, **more)

    def press(self, shot, answer=None, view=TALL, **more):
        before = self.run(shot + "-before", view=view, **more)
        button = next((h for h in before.hits if h.label.endswith("#cat-refresh")), None)
        if button is None:
            check(False, "%s: Refresh catalogue is on the page" % shot)
            return before
        if answer:
            self.server.answer = answer
        self.server.asked.clear()
        return self.run(shot, lh.tap(*lh.center(button), 0.8, hover="--touch" not in view), 3.5, view, **more)


NOTHING, OLDER, FAILED = "Nothing here yet. Look again later.", "There is no newer list online. This one stays.", "Couldn't refresh the catalogue"


def published_list(serial, recipes, game=GAME, **more):
    doc = {"format": 1, "game": game, "serial": serial, "recipes": recipes, **more}
    if game is None:
        del doc["game"]
    return 200, json.dumps(doc).encode()


def made_up_entry(rid, **more):
    r = {"format": 1, "id": rid, "name": "Entry " + rid, "category": "vehicles", "version": "1.0", "authors": ["Nobody"], "page": "https://example.com/" + rid,
         "summary": "Made up for a check.", "download_mb": None, "unpacked_mb": None, "min_memory_mb": None,
         "recognise": {"layout": "single", "folder_names": [rid], "file_names": [rid]}, "platforms": dict.fromkeys(mod_packs.PLATFORMS, "untested"),
         "parts": [{"match": None, "main": True, "status": "untested", "note": None}], "never_installed": [], "kind": "mod"}
    r.update(more)
    return r


def online(work):
    server, serial, mine = Server(), mod_packs.published()["serial"], mod_packs.recipe_docs()
    empty = not mine
    shown = sorted(r["id"] for r in mine)
    page = Online(work, "list", server)
    page.look("start")
    check(sorted(page.rows) == shown and not server.asked and not page.status, "%s: the built-in list, and nothing is asked for without a press (%s)" % (GAME, page.rows))
    page.press("missing", (404, b"404: Not Found"))
    check(page.status == (NOTHING if empty else OLDER) and sorted(page.rows) == shown and not os.path.exists(page.kept), "404: %r, the list stays" % page.status)
    agent = {"sa": "GTASARecompiled-catalogue", "bully": "BullyRecompiled-catalogue", "stories": "GTAStoriesRecompiled-catalogue"}[GAME]
    head = {k.lower(): v for k, v in server.asked[0][1].items()} if server.asked else {}
    check(len(server.asked) == 1 and head.get("user-agent") == agent and set(head) == {"host", "user-agent", "accept"} and server.asked[0][0] == "/catalogue.json",
          "one press is one request with %s and nothing else: %s" % (agent, head))
    page.press("no-network", url="http://127.0.0.1:9/catalogue.json")
    check(page.status == FAILED and sorted(page.rows) == shown, "no network: %r" % page.status)
    for what, answer in (("same", published_list(serial, mine + [made_up_entry("fresh")])), ("older", published_list(serial - 1, [made_up_entry("fresh")]))):
        page.press(what, answer)
        check(page.status == (NOTHING if empty else "The catalogue is up to date") and sorted(page.rows) == shown and not os.path.exists(page.kept), "%s serial: %r" % (what, page.status))
    other = "bully" if GAME != "bully" else "sa"
    bad = [("another game's", published_list(serial + 5, [made_up_entry("fresh")], other)), ("another game's, empty", published_list(serial + 5, [], other)),
           ("no game, empty", published_list(serial + 5, [], None)), ("a web page", (200, b"<html>hello</html>")), ("a cut", (200, published_list(serial + 5, [made_up_entry("fresh")])[1][:-9])),
           ("no recipes", (200, json.dumps({"format": 1, "game": GAME, "serial": serial + 5}).encode())), ("unreadable entries only", published_list(serial + 5, [{"id": "x"}])),
           ("a server fault", (500, b"no"))]
    if GAME != "sa":
        bad.append(("no game", published_list(serial + 5, [made_up_entry("fresh")], None)))
    for what, answer in bad:
        page.press("bad", answer)
        check(page.status == FAILED and sorted(page.rows) == shown and not os.path.exists(page.kept), "%s list is refused: %r" % (what, page.status))
    if GAME == "sa":  # the lists of 0.1.3 and before
        before = Online(work, "unnamed", server).press("taken", published_list(serial + 5, mine + [made_up_entry("fresh")], None))
        check(before.status == "Catalogue updated: 1 new" and "fresh" in before.rows, "a list from before the key is taken: %r" % before.status)
    # Shared lists are selected by project before any recipe or serial is consumed.
    shared = Online(work, "shared", server)
    projects = {other: json.loads(published_list(serial + 20, [made_up_entry("foreign")], other)[1])}
    shared.press("missing-project", (200, json.dumps({"schema": 1, "projects": projects}).encode()))
    check(shared.status == FAILED and not os.path.exists(shared.kept), "shared list without this project refused")
    projects[GAME] = json.loads(published_list(serial + 10, mine + [made_up_entry("fresh")])[1])
    shared.press("selected", (200, json.dumps({"schema": 1, "projects": projects}).encode()))
    check(shared.status == "Catalogue updated: 1 new" and sorted(shared.rows) == sorted(shown + ["fresh"]),
          "shared list selects only this project's recipes")
    shared.look("cached")
    check(sorted(shared.rows) == sorted(shown + ["fresh"]), "shared list survives offline restart")
    newer = published_list(serial + 10, mine + [made_up_entry("fresh", category="space ships")])
    page.press("newer", newer)
    check(page.status == "Catalogue updated: 1 new" and sorted(page.rows) == sorted(shown + ["fresh"]), "a newer list: %r %s" % (page.status, page.rows))
    if not empty:
        check(shown_sections(page.hits)[-1] == "other" and page.rows[-1] == "fresh", "an unknown category goes under Other (%s)" % shown_sections(page.hits))
    check(os.path.isfile(page.kept) and open(page.kept, "rb").read() == newer[1], "it is kept")
    server.asked.clear()
    page.look("restart")
    check("fresh" in page.rows and not server.asked, "and there at the next start, without asking again (%s)" % page.rows)
    page.press("missing-later", (404, b""))
    check(page.status == OLDER and "fresh" in page.rows, "404 later: %r, what was fetched stays" % page.status)
    with open(page.kept, "wb") as f:
        f.write(published_list(serial + 20, [made_up_entry("foreign")], other)[1])
    page.look("foreign-kept")
    check(sorted(page.rows) == shown, "a kept list of another game is not used (%s)" % page.rows)
    if mod_packs.MAY_BE_EMPTY:
        page = Online(work, "empty", server).press("empty", published_list(serial + 30, []))
        check(page.status == NOTHING and not page.rows and os.path.isfile(page.kept), "a newer list without an entry is a list: %r" % page.status)
        page.press("empty-phone", published_list(serial + 30, []), UPRIGHT)
        edges(page.hits, 360, "an empty page on a phone", False)
    if mod_packs.TITLES:
        first, last = mod_packs.TITLES[0], mod_packs.TITLES[-1]
        page = Online(work, "titles", server).press("other-title", published_list(serial + 40, [made_up_entry("fresh", titles=[first])]))
        check(page.status == NOTHING and not page.rows, "%s: a list with an entry for %s alone: %r" % (last, first, page.status))
        check(page.look("its-title", title=first).rows == ["fresh"], "%s has it at the next start: one kept list for both" % first)
    if not empty:
        page = Online(work, "phone", server).press("phone", (404, b""), UPRIGHT)
        check(page.status == OLDER, "a phone's page: %r" % page.status)
    server.http.shutdown()


def main():
    if not os.path.isfile(EXE):
        print("no launcher at", EXE, "(python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_catalogue_")
    try:
        online(work)
        if GAME != "sa" or "--online" in sys.argv:
            return 1 if check.fails else 0
        built_in(work)
        dropped(work)
        page = filters(work)
        without_categories(work)
        phones(work, page)
        long_list(work)
    finally:
        if KEEP:
            os.makedirs(KEEP, exist_ok=True)
            for d in os.listdir(work):
                for f in os.listdir(os.path.join(work, d)):
                    if f.endswith((".png", ".hits")):
                        shutil.copy2(os.path.join(work, d, f), KEEP)
        shutil.rmtree(work, ignore_errors=True)
    print("launcher_catalogue_check:", "%d FAILED" % len(check.fails) if check.fails else "all ok")
    return 1 if check.fails else 0


if __name__ == "__main__":
    sys.exit(main())
