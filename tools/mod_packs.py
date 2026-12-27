#!/usr/bin/env python3
"""Mod pack recipes: what the launcher's Mods > Catalogue page knows about a pack (docs/MOD_PACKS.md). Standard library only.

    python3 tools/mod_packs.py list                  the recipes, their badge (Works / Works in part / Not yet)
    python3 tools/mod_packs.py check                 every recipe in launcher/data/mod_packs/ against the rules below
    python3 tools/mod_packs.py match PATH [--json]   which recipe a .zip / .7z / .rar / folder is (by the names inside, never by a hash alone)
    python3 tools/mod_packs.py args ID               the `tools/mods.py install` flags a recipe adds (pack id, name, parts left off)
    python3 tools/mod_packs.py header [--check]      launcher/model/mod_packs_data.h from the recipes (the launcher's copy of them)
    python3 tools/mod_packs.py publish               the list "Refresh catalogue" fetches (San Andreas: site/catalogue.json) and the header
        --game NAME                                  whose catalogue (tools/games/<game>.json "catalogue"); without it San Andreas'

Each game has its own catalogue: its folders of recipes, its generated header and its published list. They are
named in tools/games/<game>.json under "catalogue" (packs, mods, header, site, index: null when the game has none; site is the published
list, a file of its public repository, read from there or from its website; may_be_empty: a list without an entry is right; titles: the ids of
its games when there are several, GTA Stories' two cities: an entry's own "titles" says which of them it is for, without it all;
categories: true when every entry needs its "category", the section of the page it stands in).

A recipe is DATA: one JSON file, no code, no commands, no paths. Links are https only. We never host, repack, mirror or download a
pack: the player gets the file from the author's page (opened in the browser on a press) and installs the file they got.
The same rules are in launcher/model/mod_packs.cpp; tools/mod_packs_check.py runs both on the same vectors.
"""
import json
import os
import re
import sys
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sa_paths import ROOT  # noqa: E402
import games  # noqa: E402  where each game's catalogue lives


def catalogue_paths(game=None):
    """(packs, mods, header, site, index) of a game's catalogue, absolute; None for what it does not have. packs: its mod pack
    recipes; mods: one recipe per mod (Mods > Catalogue); header: the launcher's copy; site: the list "Refresh catalogue" fetches; index: the page that names every entry with its version."""
    cat = games.load(game).get("catalogue") or {}
    return tuple(os.path.join(ROOT, *cat[k].split("/")) if cat.get(k) else None for k in ("packs", "mods", "header", "site", "index"))


def select_game(game):
    """From now on every command works on `game`'s catalogue."""
    global DATA, CATALOGUE, HEADER, SITE, INDEX, GAME, TITLES, CATEGORY_NEEDED, MAY_BE_EMPTY, GAME_ID
    DATA, CATALOGUE, HEADER, SITE, INDEX = catalogue_paths(game)
    GAME = game
    GAME_ID = games.load(game)["id"]
    TITLES = (games.load(game).get("catalogue") or {}).get("titles") or []
    CATEGORY_NEEDED = bool((games.load(game).get("catalogue") or {}).get("categories"))
    MAY_BE_EMPTY = bool((games.load(game).get("catalogue") or {}).get("may_be_empty"))


select_game(None)
FORMAT = 1
STATUS = ("works", "partly", "not_yet", "untested")      # a part: plain words in the launcher
PLATFORM = ("works", "works_in_part", "not_yet", "untested", "limited")
CATEGORIES = ("vehicles", "weapons", "peds", "maps", "audio", "scripts", "ui", "missions", "whole_game", "other")  # core::modmeta::Category, its order
TOP = {"category", "tag", "needs_launcher", "format", "id", "name", "version", "authors", "page", "page_is", "page_note", "replaces", "summary", "download_mb", "unpacked_mb", "min_memory_mb",
       "recognise", "platforms", "parts", "never_installed", "performance_note", "credits", "source", "known_issues", "steps", "titles"}
LAYOUTS = ("game_folder", "any", "single")  # single: nothing but this pack's mods in it
RECOGNISE = {"layout", "folder_names", "min_names", "file_names", "size_mb_min", "size_mb_max", "inside"}
PART = {"match", "main", "status", "leave_off", "priority", "note", "choice", "unpacked_mb", "memory_mb", "alternative", "only_with"}
NEVER = {"what", "note"}
PLATFORMS = ("windows", "macos", "linux", "android", "ios")
ARCHIVES = (".zip", ".7z", ".rar")


def _text_problem(value, what, limit=400):
    if not isinstance(value, str) or not value.strip():
        return "%s: a text is needed" % what
    if len(value) > limit:
        return "%s: longer than %d characters" % (what, limit)
    if any(ord(c) < 32 for c in value) or any(c in value for c in "`$<>{}|\\"):
        return "%s: no control characters, code or markup (` $ < > { } | \\)" % what
    return None


def url_problem(url):
    """https only, a plain host, no credentials, no spaces: the link is shown in full before it is opened."""
    if not isinstance(url, str):
        return "the link must be a text"
    m = re.fullmatch(r"https://([a-z0-9]([a-z0-9-]*[a-z0-9])?(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+)(:\d{1,5})?(/[A-Za-z0-9._~!*'();:@&=+,/?%#\[\]-]*)?", url)
    if not m:
        return "the link must be an https link with a plain host name, nothing else (no user name, no spaces)"
    if len(url) > 300:
        return "the link is longer than 300 characters"
    return None


def badge(recipe):
    """works / works_in_part / not_yet: from the parts, never from what the author or we would like. 'works' only when every
    main part works; 'not_yet' when no part does anything; 'untested' when nobody tried one; else 'works_in_part'."""
    parts = recipe.get("parts", [])
    if not any(p["status"] in ("works", "partly") for p in parts):
        return "untested" if any(p["status"] == "untested" for p in parts) else "not_yet"
    if all(p["status"] == "works" for p in parts if p.get("main")) and not recipe.get("never_installed"):
        return "works"
    return "works_in_part"


def optional_off(p, recipe):
    """an add-on that is off at first: it keeps its own mark and does not hold back the badge when nobody tried it, or when it
    does not work and the card's known_issues say what is missing (user's decisions 2026-12-19 and 2026-12-20)."""
    return bool(p.get("leave_off")) and not p.get("main") and (p["status"] == "untested" or (p["status"] == "not_yet" and bool(recipe.get("known_issues"))))


def step_ok(s):
    """One of the fixed things an entry can have the launcher do. Nothing here runs or edits a file of the mod."""
    if not isinstance(s, dict):
        return False
    if s.get("do") == "whole_archive":  # [sa] the part's own PC gta3.img / gta_int.img is used (mod.ini img_full=1)
        return set(s) == {"do"} or (set(s) == {"do", "part"} and _text_problem(s["part"], "part", 80) is None)  # "part": only the parts whose name holds this
    f = s.get("file")
    return set(s) == {"do", "file"} and s["do"] == "leave_out" and isinstance(f, str) and bool(f.strip()) and f == f.lower() and not any(c in f for c in "/\\:*?\"<>|") and f not in (".", "..")


def validate_recipe(r, filename=None):
    """A list of problems (empty: the recipe is fine)."""
    bad = []
    if not isinstance(r, dict):
        return ["the file is not a JSON object"]
    for k in r:
        if k not in TOP:
            bad.append("unknown key %r (a recipe is data only: %s)" % (k, ", ".join(sorted(TOP))))
    needs = r.get("needs_launcher", "0.0.0")
    if not (isinstance(needs, str) and re.fullmatch(r"\d+\.\d+\.\d+", needs)):
        bad.append("needs_launcher is a version such as 0.1.4")
    if r.get("format") != FORMAT:
        bad.append("format must be %d" % FORMAT)
    rid = r.get("id", "")
    if not isinstance(rid, str) or not re.fullmatch(r"[a-z0-9][a-z0-9-]{2,60}", rid):
        bad.append("id: lower-case letters, digits and - only (3 to 61 characters)")
    elif filename and os.path.splitext(os.path.basename(filename))[0] != rid:
        bad.append("the file name must be the id (%s.json)" % rid)
    for key in ("name", "version", "summary", "credits"):
        if key in ("version", "credits") and r.get(key) is None:
            continue  # any version of the pack; the authors say it all
        p = _text_problem(r.get(key), key, 600 if key in ("summary", "credits") else 120)
        if p:
            bad.append(p)
    if not isinstance(r.get("authors"), list) or not r["authors"]:
        bad.append("authors: a list with at least one name")
    else:
        bad += [p for a in r["authors"] for p in [_text_problem(a, "authors", 80)] if p]
    page = r.get("page", None)
    if page is not None:
        p = url_problem(page)
        if p:
            bad.append("page: " + p)
    elif not r.get("page_note"):
        bad.append("page is null: page_note must say why and what to search for")
    if r.get("page_is", "author") not in ("author", "mod"):
        bad.append("page_is: author (the author's own page) or mod (a page about the mod)")
    if r.get("category", None if CATEGORY_NEEDED else "other") not in CATEGORIES:
        bad.append("category: one of " + ", ".join(CATEGORIES))
    if "tag" in r and (_text_problem(r["tag"], "tag", 16)):
        bad.append("tag: a short name shown in a chip on the card")
    if "titles" in r and not (isinstance(r["titles"], list) and r["titles"] and all(t in TITLES for t in r["titles"]) and len(set(r["titles"])) == len(r["titles"])):
        bad.append("titles: " + ("a list of " + ", ".join(TITLES) if TITLES else "only for a launcher of several games"))
    if not isinstance(r.get("replaces", []), list) or any(_text_problem(x, "replaces", 80) for x in r.get("replaces", [])):
        bad.append("replaces: a list of names")
    if r.get("page_note") is not None:
        p = _text_problem(r["page_note"], "page_note", 300)
        if p:
            bad.append(p)
    for key in ("download_mb", "unpacked_mb", "min_memory_mb"):
        v = r.get(key, None)
        if v is not None and (not isinstance(v, int) or isinstance(v, bool) or v <= 0 or v > 200000):
            bad.append("%s: a whole number of MB, or null when it is not known (never a guess)" % key)
    rec = r.get("recognise")
    if not isinstance(rec, dict):
        bad.append("recognise: needed (names inside the archive, not a hash)")
    else:
        for k in rec:
            if k not in RECOGNISE:
                bad.append("recognise: unknown key %r" % k)
        if rec.get("layout") not in LAYOUTS:
            bad.append("recognise.layout: one of " + ", ".join(LAYOUTS))
        for key in ("folder_names", "file_names"):
            v = rec.get(key, [])
            if not isinstance(v, list) or not all(isinstance(x, str) and x == x.lower() and x.strip() and not any(c in x for c in "/\\:*?\"<>|") for x in v):
                bad.append("recognise.%s: lower-case names without path characters" % key)
        if rec.get("folder_names") and not isinstance(rec.get("min_names", 1), int):
            bad.append("recognise.min_names: a number")
        if not rec.get("folder_names") and not rec.get("file_names"):
            bad.append("recognise: at least one folder name or file name (a size alone is not enough)")
        for key in ("size_mb_min", "size_mb_max"):
            v = rec.get(key)
            if v is not None and (not isinstance(v, int) or v <= 0):
                bad.append("recognise.%s: a number of MB or null" % key)
    plat = r.get("platforms")
    if not isinstance(plat, dict) or sorted(plat) != sorted(PLATFORMS) or any(v not in PLATFORM for v in plat.values()):
        bad.append("platforms: every one of %s with %s" % (", ".join(PLATFORMS), ", ".join(PLATFORM)))
    parts = r.get("parts")
    if not isinstance(parts, list) or not parts:
        bad.append("parts: a list, one line each")
    else:
        for i, p in enumerate(parts):
            where = "parts[%d]" % i
            if not isinstance(p, dict):
                bad.append(where + ": an object")
                continue
            for k in p:
                if k not in PART:
                    bad.append("%s: unknown key %r" % (where, k))
            m = p.get("match", "")
            if m is not None and (_text_problem(m, where + ".match", 80) or "/" in m or ".." in m):
                bad.append(where + ".match: a part's name (no path), or null for everything else")
            if p.get("status") not in STATUS:
                bad.append("%s.status: one of %s" % (where, ", ".join(STATUS)))
            pr = _text_problem(p["note"], where + ".note", 200) if p.get("note") is not None else None
            if pr:
                bad.append(pr)
            if "priority" in p and (not isinstance(p["priority"], int) or not 0 <= p["priority"] <= 100):
                bad.append(where + ".priority: 0 to 100")
            for key in ("unpacked_mb", "memory_mb"):
                if key in p and (not isinstance(p[key], int) or isinstance(p[key], bool) or not 0 < p[key] <= 200000):
                    bad.append("%s.%s: a whole number of MB (leave it out when it is not known)" % (where, key))
            if p.get("choice") not in (None, True) or (p.get("choice") and not (m and "unpacked_mb" in p)):
                bad.append(where + ".choice: true, on a named part with its unpacked_mb (the page says what it takes before it asks)")
            if p.get("alternative") not in (None, True) or (p.get("alternative") and not (m and p.get("leave_off") and not p.get("main"))):
                bad.append(where + ".alternative: true, on a named part that is left off (another version of the mod: one at a time)")
            if "only_with" in p and (_text_problem(p["only_with"], where + ".only_with", 80) or not (m and p.get("leave_off") and not p.get("main") and p.get("status") in ("works", "untested"))):
                bad.append(where + ".only_with: the name of the other mod, on a named add-on that is left off and works or is untested")
            if p.get("leave_off") and p.get("status") == "works" and not p.get("alternative") and not p.get("only_with"):
                bad.append(where + ": a part that works is not left off (unless it is an alternative or only_with another mod)")
            if p.get("status") == "not_yet" and p.get("match") and not p.get("leave_off"):
                bad.append(where + ": a part that does not work yet must be left off at first (leave_off)")
        if sum(1 for p in parts if p.get("match") is None) > 1:
            bad.append("parts: only one entry may have match null")
    nev = r.get("never_installed", [])
    if not isinstance(nev, list):
        bad.append("never_installed: a list")
    else:
        for i, n in enumerate(nev):
            if not isinstance(n, dict) or set(n) != NEVER or any(_text_problem(n[k], "never_installed[%d].%s" % (i, k), 200) for k in NEVER):
                bad.append("never_installed[%d]: what and note, plain text" % i)
    for key in ("performance_note",):
        if r.get(key) is not None and _text_problem(r[key], key, 300):
            bad.append(_text_problem(r[key], key, 300))
    issues = r.get("known_issues", [])
    if not isinstance(issues, list) or any(_text_problem(x, "known_issues", 200) for x in issues):
        bad.append("known_issues: a list of short plain texts")
    steps = r.get("steps", [])
    if not isinstance(steps, list) or not all(step_ok(s) for s in steps):
        bad.append('steps: a list of {"do": "leave_out", "file": "a lower-case file name"} or {"do": "whole_archive"}, with "part" for one part of a pack')
    inside = rec.get("inside", []) if isinstance(rec, dict) else []
    if not isinstance(inside, list) or not all(isinstance(x, str) and x == x.lower() and x.strip() and not x.startswith("/") and ".." not in x and "\\" not in x for x in inside):
        bad.append("recognise.inside: lower-case paths of files inside the archive ('/' between folders)")
    # truth first: the badge says what the parts say
    if isinstance(parts, list) and parts and all(isinstance(p, dict) and p.get("status") in STATUS for p in parts):
        if badge(r) == "works" and any(p["status"] != "works" and not optional_off(p, r) for p in parts):
            bad.append("a pack is 'Works' only when every part works or is an add-on left off at first (a broken one: with known_issues)")
    return bad


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def load_all(folder=None):
    """(file name, recipe) of every pack and every catalogue mod, or of one folder."""
    out = []
    for d in [folder] if folder else [x for x in (DATA, CATALOGUE) if x]:
        for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            if n.endswith(".json"):
                out.append((n, load(os.path.join(d, n))))
    return out


# ---- what a file is -------------------------------------------------------------------------------------------------------
def names_of(path):
    """The file paths inside a .zip or a folder, '/' separated, or a .7z / .rar an installed unpacker can list; None: cannot be read."""
    if os.path.isdir(path):
        out = []
        for d, dirs, files in os.walk(path):
            dirs[:] = [x for x in dirs if not os.path.islink(os.path.join(d, x))]
            for f in files:
                out.append(os.path.relpath(os.path.join(d, f), path).replace(os.sep, "/"))
        return out
    if path.lower().endswith((".7z", ".rar")):
        listed = mods_tool().list_external(path) if mods_tool() else None
        return None if listed is None else [f[0].replace("\\", "/") for f in listed]
    try:
        with zipfile.ZipFile(path) as z:
            return [i.filename.replace("\\", "/") for i in z.infolist() if not i.is_dir()]
    except (OSError, zipfile.BadZipFile):
        return None


def modloader_children(names):
    """Lower-case names of the folders directly in modloader/ (the game folder itself at the top or one or two wrappers down)."""
    out = set()
    for n in names:
        parts = n.split("/")
        for depth in range(min(3, len(parts) - 2)):
            if parts[depth].lower() == "modloader":
                out.add(parts[depth + 1].lower())
                break
    return out


def mods_tool():
    """tools/mods.py, or None where it is not (a game's public source without San Andreas' mod tool: then a .7z / .rar cannot be
    listed and no file is a PC game folder; a .zip or a folder is read all the same)."""
    try:
        import mods  # here: the checks of the recipes alone need none of it
    except ImportError:
        return None
    return mods


def is_game_folder(names):
    return mods_tool() is not None and mods_tool().game_folder_prefix([n for n in names if n and not n.endswith("/")]) is not None


def plain(name):
    """A name to compare: lower case, '_' and '-' as spaces."""
    return " ".join(re.sub(r"[_-]", " ", name.lower()).split())


def holds(name, word):
    """`name` holds `word` as a word of its own ("rosa", not "prosa"), whatever stands between its words."""
    return re.search(r"(?<![a-z])%s(?![a-z])" % re.escape(plain(word)), plain(name)) is not None


def named(recipe, file_name):
    """The file's own name holds one of the recipe's file names."""
    return any(holds(os.path.basename(file_name), w) for w in recipe["recognise"].get("file_names", []))


def only_this_pack(recipe, names):
    """Layout "single": the names that tell the pack when nothing else is in the file, else []. Below the folders everything shares,
    each mod (a folder, or the files lying there) must hold one of the recipe's folder names in the name of a folder or a file;
    or the folders there are the recipe's parts, two of them at least ("Exterior", "Interior")."""
    mods = mods_tool()
    if mods is None:
        return []
    paths = [n.split("/") for n in names if mods.ext(n) in mods.USEFUL and mods.ext(n) not in mods.IMAGES]
    if not paths or is_game_folder(names):
        return []
    words = recipe["recognise"].get("folder_names", [])
    common = os.path.commonprefix([p[:-1] for p in paths])
    for i, folder in enumerate(common):  # a game-tree folder ("models") is inside a mod, not around mods
        if folder.lower() in mods.GAME_TREE and folder.lower() != "modloader":
            common = common[:i]
            break
    hits = {w for w in words if any(holds(c, w) for c in common)}
    if hits:
        return sorted(hits)
    groups = {}
    for p in paths:
        rest = p[len(common):]
        key = rest[0].lower() if len(rest) > 1 and rest[0].lower() not in mods.GAME_TREE else ""
        groups.setdefault(key, set()).update(w for w in words if any(holds(c, w) for c in rest))
    parts = [p["match"].lower() for p in recipe["parts"] if p.get("match")]
    if len(groups) > 1 and all(any(x in g for x in parts) for g in groups):
        return sorted(groups)
    return sorted(set().union(*groups.values())) if all(groups.values()) else []


def match(recipe, names, size_bytes=None, file_name=""):
    """('sure' | 'likely' | 'no', [what matched]). 'sure': the layout and enough of the part folders are there. 'likely': the file's
    name says so and the layout fits. A hash is never used: versions change."""
    rec = recipe["recognise"]
    why = []
    inside = rec.get("inside", [])
    if inside and names and all(any(n.lower() == w or n.lower().endswith("/" + w) for n in names) for w in inside):
        return "sure", ["files inside: " + ", ".join(inside)]
    hint = named(recipe, file_name)
    if rec["layout"] == "single":
        found = only_this_pack(recipe, names or [])
        if found:
            return "sure", ["names: " + ", ".join(found)]
        return ("likely", ["the file name"]) if hint and names and not is_game_folder(names) else ("no", [])
    layout = is_game_folder(names) if names is not None and rec["layout"] == "game_folder" else (names is not None and rec["layout"] == "any")
    kids = modloader_children(names or [])
    hits = sorted({w for w in rec.get("folder_names", []) if any(w in k for k in kids)})
    mb = None if size_bytes is None else size_bytes >> 20
    if mb is not None and ((rec.get("size_mb_min") and mb < rec["size_mb_min"]) or (rec.get("size_mb_max") and mb > rec["size_mb_max"])):
        return "no", ["the size does not fit"]
    if layout and len(hits) >= rec.get("min_names", 1) and rec.get("folder_names"):
        return "sure", ["part folders: " + ", ".join(hits)]
    if layout and hint:
        return "likely", ["the file name"] + (["part folders: " + ", ".join(hits)] if hits else [])
    return "no", why


def find_in_downloads(folder, recipe):
    """Files in `folder` (not below it) with an archive extension whose NAME holds one of the recipe's file names: newest first.
    Only names are read, never the content."""
    out = []
    try:
        for n in os.listdir(folder):
            p = os.path.join(folder, n)
            if os.path.isfile(p) and n.lower().endswith(ARCHIVES) and named(recipe, n):
                out.append((os.path.getmtime(p), p))
    except OSError:
        return []
    return [p for _, p in sorted(out, reverse=True)]


def install_args(recipe):
    """The flags tools/mods.py install takes for this pack."""
    a = ["--pack-id", recipe["id"], "--pack-name", recipe["name"]]
    if recipe.get("version"):
        a += ["--pack-version", recipe["version"]]
    for text in recipe.get("replaces", []):
        a += ["--replace", text]
    for p in recipe["parts"]:
        if p.get("match") and p.get("leave_off"):
            a += ["--leave-off", p["match"]]
        if p.get("match") and "priority" in p:
            a += ["--priority", "%s=%d" % (p["match"], p["priority"])]
    for s in recipe.get("steps", []):
        if s["do"] == "leave_out":
            a += ["--leave-out", s["file"]]
        elif s["do"] == "whole_archive":
            a += ["--archive-of", s["part"]] if "part" in s else ["--whole-archive"]
    return a


# ---- the launcher's copy ----------------------------------------------------------------------------------------------------
def recipe_docs():
    return ([r for _, r in load_all(DATA)] if DATA else []) + ([dict(r, kind="mod") for _, r in load_all(CATALOGUE)] if CATALOGUE else [])


def published():
    """The published list as it is, {} when there is none."""
    if not SITE:
        return {}
    try:
        return load(SITE)
    except (OSError, ValueError):
        return {}


def site_text():
    """The published list. Its serial changes only when the recipes do: a launcher uses a fetched list only when its serial is
    higher than the one it has. The serial is the time of publishing, so two people's changes never get the same one: the line
    conflicts in git, and publishing again settles it. "game" says whose list it is: a launcher takes no other game's. A list from before
    that key (San Andreas') gets it with its next change."""
    old, docs = published(), recipe_docs()
    if old.get("recipes") == docs and old.get("game", GAME_ID) == GAME_ID:
        new = old
    else:
        new = {"format": FORMAT, "game": GAME_ID, "serial": max(int(old.get("serial", 0)) + 1, int(time.time())), "recipes": docs}
    return json.dumps(new, ensure_ascii=True, indent=1) + "\n"


def recipes_header_text():
    """launcher/model/mod_packs_data.h: the recipes as one JSON array in C++ string pieces (no file is read at run time, a phone
    has the same data)."""
    docs = recipe_docs()
    text = json.dumps(docs, ensure_ascii=True, separators=(",", ":"))
    pieces = [text[i:i + 8000] for i in range(0, len(text), 8000)]
    rel = lambda p: os.path.relpath(p, ROOT).replace(os.sep, "/") + "/"
    made = " and ".join(rel(p) for p in (DATA, CATALOGUE) if p)
    lines = ["// GENERATED by tools/mod_packs.py header%s from %s: do not edit by hand." % ("" if GAME in (None, "sa") else " --game " + GAME, made),
             "#pragma once", "", "namespace launcher::modpacks", "{",
             "    inline constexpr long kBundledSerial = %d; // %s" % (int(published().get("serial", 0)), rel(SITE)[:-1] if SITE else "no published list: it is built in"),
             "    inline const char *const kRecipePieces[] = {"]
    lines += ['        R"SAJSON(%s)SAJSON",' % p for p in pieces]
    lines += ["        nullptr};", "}", ""]
    return "\n".join(lines)


def main(argv):
    if "--game" in argv:
        i = argv.index("--game")
        select_game(argv[i + 1] if i + 1 < len(argv) else "")
        argv = argv[:i] + argv[i + 2:]
    if not HEADER:
        print("%s has no mod catalogue (tools/games/%s.json)" % (GAME, GAME), file=sys.stderr)
        return 2
    cmd = argv[1] if len(argv) > 1 else "list"
    if cmd == "list":
        for n, r in load_all():
            print("%-28s %-13s %s %s" % (r["id"], badge(r), r["name"], r["version"] or ""))
        return 0
    if cmd == "check":
        total = 0
        for n, r in load_all():
            problems = validate_recipe(r, n)
            for p in problems:
                print("%s: %s" % (n, p))
            total += len(problems)
        print("recipes: %d problem(s)" % total)
        return 1 if total else 0
    if cmd == "match" and len(argv) > 2:
        names = names_of(argv[2])
        size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(argv[2]) for f in fs) if os.path.isdir(argv[2]) else (os.path.getsize(argv[2]) if os.path.isfile(argv[2]) else None)
        found = [(r, match(r, names, size, argv[2])) for _, r in load_all()]
        answer = [{"id": r["id"], "match": m[0], "why": m[1]} for r, m in found]
        if "--json" in argv:
            print(json.dumps(answer))
        else:
            for a in answer:
                print("%-28s %s %s" % (a["id"], a["match"], "; ".join(a["why"])))
        return 0
    if cmd == "args" and len(argv) > 2:
        for _, r in load_all():
            if r["id"] == argv[2]:
                print(json.dumps(install_args(r)))
                return 0
        print("no recipe " + argv[2], file=sys.stderr)
        return 1
    if cmd == "publish":
        problems = [p for n, r in load_all() for p in validate_recipe(r, n)]
        if not load_all() and not MAY_BE_EMPTY:
            problems.append("no entry at all: launchers would lose the whole list (tools/games/<game>.json may_be_empty)")
        if problems:
            print("\n".join(problems))
            return 1
        if SITE:
            text = site_text()
            with open(SITE, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            print("wrote %s (serial %d)" % (SITE, published()["serial"]))
        return main([argv[0], "header"])
    if cmd == "header":
        text = recipes_header_text()
        if "--check" in argv:
            try:
                same = open(HEADER, encoding="utf-8").read() == text
            except OSError:
                same = False
            print("mod_packs_data.h " + ("is current" if same else "is OUT OF DATE: run python3 tools/mod_packs.py header"))
            return 0 if same else 1
        with open(HEADER, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        print("wrote " + HEADER)
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
