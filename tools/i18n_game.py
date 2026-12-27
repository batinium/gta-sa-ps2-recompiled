#!/usr/bin/env python3
"""The in-game menus' texts (src/ui/gametext.h, src/ui/lang/*.lang): find them in the code, check every language file.
Run through tools/i18n.py (extract-game, check-game, stats-game); the file format and helpers are i18n.py's.

What counts as a text: a string literal in one of the shapes below. The shared widgets look the English text up where they draw it,
so most texts are plain literals handed to a registry or a row builder, not tr() calls. A text in a shape not listed here stays English
in every language; `i18n misses` (control channel) shows what the screen asked for and found no line for, and the shape is added here.

  explicit        tr("...") trs trf trn tagged TR_NOOP (trf / tagged / trn patterns carry {0} {1})
  settings        .spec(key, LABEL, HELP ...) .toggle .choice(key, LABEL, HELP, {{CHOICE, v}...}) .menuKey, Rows{PAGE, SECTION},
                  .label / .help / .button / .lockedNote / .title / .note / .saveLabel = "...", choices = {{"...", n}...}
  F2 layout       the categories, sub-categories, groups and label overrides of src/settings/settings_layout.cpp
  trainer rows    sub / toggle / action / info / number / row("...") in the trainer, the Mods tab and the world pages
  touch layouts   the names of their contexts (the button editor's list)
  listed tables   TABLES below: the literals of one table or function of one file (feature rows, pad button names, category words)
  stories         games/stories (stories_texts below); what the shared files lack is in its own, games/stories/lang
  bully           games/bully (bully_texts below): its own rows, helpers and tables, shape by shape; launcher.h is the launcher's (tools/i18n.py)
  tables          the unified menu's entries {id, tab, TITLE, HELP, ...}, tabs add(id, TITLE, GROUP, HELP, ...), {TITLE, HELP}
                  pairs of the help table
"""
import glob
import os
import re

import i18n

ROOT = i18n.ROOT
LANG = os.path.join(ROOT, "src", "ui", "lang")
STR = i18n.STR
LIT = re.compile(r'L?"((?:[^"\\]|\\.)*)"')

# where texts live (everything under src/ that builds a menu, a toast, a registry)
SCAN_DIRS = ["src/ui", "src/core", "src/game", "src/settings", "src/platform/touch", "src/util/settings_rows.h", "games/bully"]
SCAN_FILES = ["src/main.cpp", "src/net/reach.cpp", "src/android/feel.cpp"]
SKIP = ("sa_fntrace", "sa_cleo_opcodes", "sa_lua_prelude")

# file -> [(what starts the table or the function: the next { } block is read, {options})]: every literal in it that looks like a text.
# prefix / suffix: what the code puts around it ("Remap " + "Cross"); only: a pattern the literal must match; plus: texts the code builds.
TABLES = {
    "sa_lua.cpp": [(r"int l_tr\(", {"plus": ("Up", "Down", "choose", "back", "Up/Down  Enter  Back")})],  # ui.menu of the scripts (sa_lua_prelude.inc)
    "sa_vehfeat.cpp": [(r"const Row rows\[\] =", {}), (r"const KeyRow keys\[\] =", {})],
    "sa_envpage.cpp": [(r"std::vector<Row> r =", {"not": r".*\.$"}), (r"std::vector<Row> r =", {"only": r".*\.$", "suffix": " Applies after a restart."})],
    "sa_limits.cpp": [(r"constexpr CapInfo kCaps\[kNumCaps\] =", {"not": r"[a-z_]+$"})],
    "sa_controls.cpp": [(r"constexpr PadMapEntry kPadMap\[16\] =", {}), (r"const targets\[16\] =", {"prefix": "Remap "}), (r"const targets\[16\] =", {"plus": tuple("Remap " + b for b in ("L1", "L2", "L3", "R1", "R2", "R3"))}), (r"sources\.push_back\((?=\{\")", {})],
    "sa_padchord.cpp": [(r"const kButtonNames\[\] =", {})],
    "tool_keys_core.h": [(r"const ToolInfo table\[kToolCount\] =", {"not": r"[a-z]+$"})],
    "tool_keys.cpp": [(r"s\.choices =", {"not": r"[A-Z][a-z]+\+[A-Z][a-z]+$"})],
    "sa_dbgoverlay.cpp": [(r"s\.choices =", {})],
    "sa_foliage.cpp": [(r"lookRow\(\"graphics\.foliage_distance\"", {"plus": ("100% (as detail distance)",)})],
    "upscale_settings.cpp": [(r"const char \*kUpscalerHelp =", {"plus": ("How a smaller picture is enlarged to the window.",)})],
    "sa_profile.cpp": [(r"addButton\(kBattery,", {"plus": ("Battery", "30 fps and PS2 detail. Cool and long on battery.", "30 fps at twice the resolution, light texture filtering, a little more traffic.",
                                                           "60 fps and more detail, for fast phones and tablets.")})],
    "pad_choice.cpp": [(r"\"Controller \" \+", {"plus": tuple("Controller %d" % i for i in range(1, 5))})],
    "menu_touch_draw.cpp": [(r"void drawGo\(", {"plus": ("Go",)})],
    "bully/menu_settings.cpp": [(r"void setOrder\(\)", {"plus": ("Timing",)})],
    "touch_slots.cpp": [(r"\"Custom \" \+", {"plus": tuple("Custom %d" % i for i in range(1, 9))})],
    "sa_coop.cpp": [(r"const char \*modeName\(int m\)", {}), (r'"Two players: pad = player 2"', {"plus": ("Two players: pad = player 2", "Shared: keyboard + pad = player 1")})],
    "achievements/net.cpp": [(r"const char \*failureMessage\(Failure f\)", {})],
    "sa_modmgr_verdict.cpp": [(r"const char \*groupTitle\(WhyGroup g\)", {}), (r"appliedText\(const std::string &kind\)", {"only": r".* .*"})],
    "sa_modmgr_detail.cpp": [(r"kindWords\(Kind k\)", {})],
    "sa_modmgr_catalog.cpp": [(r"const char \*categoryName\(Category c\)", {})],
    "sa_trainer_lists.cpp": [(r"std::vector<Cat> c =", {}), (r"kModVehicles =(?=[^;]*;)", {"plus": ("Mod vehicles", "a mod's new vehicle")}), (r"const char \*weaponCategory\(int id\)", {}),
                             (r"&pedCategories\(\)", {}), (r"&weather\(\)", {}), (r"&cheats\(\)", {})],
    "sa_trainer_places.cpp": [(r'"Countryside / desert"', {"plus": ("Countryside / desert", "Airports", "Safehouses", "Interiors", "Two-player markers")})],
    "mod_meta.h": [(r"static const char \*const l\[\] =(?= \{\"Vehicles\")", {})],
    "sa_trainer_vehicle.cpp": [(r"kCatName\[\w*\] =", {})],
    "sa_tuning.cpp": [(r"const char \*slotName\(int slot\)", {})],
    "sa_menu_tabs.cpp": [(r"kTitles\[kModsPageCount\] =", {})],
}

EXPLICIT = re.compile(r"\b(?:tr|trs|trf|tagged|TR_NOOP)\(")
EXPLICIT_N = re.compile(r"\btrn\(")
# call name -> which arguments (0-based) are texts
CALLS = {
    "spec": (1, 2), "toggle": (1, 2), "choice": (1, 2), "menuKey": (1, 2), "lookRow": (1, 2), "addAction": (1, 2, 3),  # settings::Rows (key, label, help, ...)
}
ROW_CALLS = ("sub", "toggle", "action", "info", "number", "row", "pickRow", "listRow", "page", "plainRow", "modSubRow", "actionRow", "toggleRow", "infoRow", "subRow", "choiceRow", "toolRow", "settingChoiceRow")  # first argument: the row's label
ASSIGN = re.compile(r"\.(label|help|button|lockedNote|title|note|saveLabel|hint|sub|chip|headline|badgeText)\s*=\s*" + STR + r"\s*[;,)]")
ASSIGN_COND = re.compile(r"\.(label|help|button|title|note|sub|value|saveLabel)\s*=\s*[^;\"]*\?\s*" + STR + r"\s*:\s*" + STR)
CHOICE_ITEM = re.compile(r"\{\s*" + STR + r"\s*,\s*[-\w:+ ()*/.%]+\}")
PAIR = re.compile(r"^\s*\{\s*" + STR + r"\s*,\s*" + STR + r"\s*\}\s*,?\s*(//.*)?$", re.M)


def decode(lits):
    return i18n.decode(lits)


def text_ok(key, shape=True):
    """A key worth translating: has a letter, is not a code id (a_b, a.b), not a format-only or path-like text."""
    k = key.strip()
    if not k or not re.search(r"[A-Za-z]{2}", k):
        return False
    if shape and (key[0] in " \n\t,:;)." or key[-1] in " \n\t"):  # a piece of a longer text that code joins: no screen asks for it alone
        return False
    if re.fullmatch(r"[a-z0-9_.:/\-]+", k) and re.search(r"[_.:/\d-]", k):  # an id, a key name, a file name (a plain word is a text)
        return False
    if k.startswith(("SA_", "%", "/", ".")) or "://" in k:
        return False
    if not re.search(r"[A-Za-z]", re.sub(r"\b(?:MB|GB|KB|fps|ms|min|s|x|px|Hz|kHz|PS2|HD|FPS|V|K)\b", "", re.sub(r"[\d\s.,:%+\-/()]", "", k))):
        return False  # numbers with units ("120 fps", "+12 MB", "4:3"): the same in every language
    if re.fullmatch(r"[A-Z0-9_]+", k) and "_" in k:  # CONSTANT_NAME
        return False
    return True


def split_args(text, start):
    """The arguments of a call from just after its "(" (balanced; string literals and char literals skipped): [(start, end)]."""
    out, depth, i, n, a = [], 0, start, len(text), start
    while i < n:
        c = text[i]
        if c == '"':
            i += 1
            while i < n and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
        elif c == "'":
            i += 1
            while i < n and text[i] != "'":
                i += 2 if text[i] == "\\" else 1
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                out.append((a, i))
                return out
            depth -= 1
        elif c == "," and depth == 0:
            out.append((a, i))
            a = i + 1
        i += 1
    return out


def literal_texts(arg):
    """The text when the argument is only string literals (adjacent ones joined; std::string( ) / a ternary allowed), else None."""
    a = arg.strip()
    m = re.fullmatch(r"(?:std::string\()?\s*((?:L?\"(?:[^\"\\]|\\.)*\"\s*)+)\)?", a)
    if m:
        return [decode(m.group(1))]
    if "?" in a and ":" in a and re.search(r'\?\s*(?:std::string\()?"', a):  # cond ? "a" : "b" (a branch that is not a literal is left out)
        lits = [decode(x.group(1)) for x in re.finditer(STR, a.split("?", 1)[1])]
        if lits:
            return lits
    return None


def args_of(text, m, idx):
    """The literal texts of the arguments `idx` of the call that starts after the match m."""
    args = split_args(text, m.end())
    out = []
    for i in idx:
        if i < len(args):
            out += literal_texts(text[args[i][0]:args[i][1]]) or []
    return out


def lits(text):
    return [decode(m.group(1)) for m in re.finditer(STR, text)]


# games/bully: per file, [(pattern that ends right before the call's "(" or starts a block, kind, what)]
#   call  (names, args)  the literal arguments of every call of one of the names ("x" -> the argument is joined with `suffix`)
#   block (start)        every literal of the { } block after the start
#   rows  (regex)        the literals (groups) of every match
BULLY_CALLS = {
    "trainer.cpp": [("add", (1, 2)), ("addPage", (0, 1)), ("addAction", (0, 1)), ("addSwitch", (0, 1)), ("addValue", (0, 1)), ("addChoices", (0,)), ("say", (0,)), ("endMission", (1,)), ("askAndSay", (1,))],
    "options.cpp": [("ownOnOffRow", (1, 2)), ("ownListRow", (1, 2)), ("pick", (1, 2, 3, 4))],
}
BULLY_BLOCKS = {
    "trainer.cpp": [r"std::string whyNot\(\)", r"const char \*kHelpOf\b"],
    "options.cpp": [r"std::string upscalerNote\(\)", r"std::string showUpscaler\(int v\)", r"std::string blurNote\(\)", r"std::string showRate\(int v\)", r"std::string showResolution\(int v\)",
                    r"std::string showQuality\(int v\)", r"std::string showSmoothing\(int v\)"],
    "menu_settings.cpp": [r"const char \*keySection\(int act\)"],
    "recorder.cpp": [],
}
BULLY_ROWS = {  # the literals of the groups of each match
    "trainer.cpp": [r"\{\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*\"[A-Za-z ;$0-9]*\"\s*,\s*\"[A-Za-z ;]*\"\s*,\s*[\d.]+\s*\}",  # g_kept: label, help, on, off, every
                    r"\{\s*\"[a-z]+\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*Id::",  # the tabs of the trainer
                    r"\{\s*" + STR + r"\s*,\s*\"(?:Ped|ClockSet|Weather|PlayerAdd)[A-Za-z ]*[\" ]",  # kManners (also below), the choice lists: name, then the script call
                    r"g_section = (?:[^;\"]*\?\s*)?" + STR + r"(?:\s*:\s*(?:" + STR + r"|nullptr))?\s*;", r"\b(?:Kind::Info,|add\(Kind::\w+,)\s*" + STR + r"\s*,\s*" + STR],
    "options.cpp": [r"helpExtra = \[[^\]]*\]\s*(?:\([^)]*\))?\s*\{[^;]*;", r"\{\s*(?:k\w+|\"[^\"]+\")\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*[,}]",
                    r"return v == bully::\w+\s*\?\s*" + STR],
    "menu_settings.cpp": [r"\{\s*\"BULLY_[A-Z_]+\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*" + STR, r"registerSize\(" + STR, r"\bprofiles::registerSettings\(\{[^\"]*" + STR + r"\s*,\s*" + STR,
                          r"\"Controls\",\s*\"[A-Za-z ]+\"\}\.spec\([^,]*,\s*" + STR, r"Rows\{" + STR + r"\s*,\s*" + STR + r"\}"],
    "defaults.cpp": [r"Rows\s+\w+\{" + STR + r"\s*,\s*" + STR + r"\}\s*,\s*\w+\{" + STR + r"\s*,\s*" + STR],
    "menu_host.cpp": [r"return launcher \? " + STR + r"\s*:\s*" + STR],
    "mods.cpp": [r"toast::show\(before\.empty\(\) \? " + STR],
    "scholarship.cpp": [r"toast::show\(" + STR],
    "recorder.cpp": [r"\? " + STR + r"\s*:\s*" + STR + r", file\)", r"tell\(" + STR, r"std::pair\{Tool::\w+, " + STR],
    "controls.cpp": [r"\{\"[a-z_0-9]+\",\s*" + STR + r",\s*" + STR + r",\s*\{"],
}


# games/stories, the same three kinds. The texts only Stories has are in its own files, games/stories/lang/<code>.lang: they are built in behind
# the shared ones (src/core/core.cmake recomp_core_languages), so the shared files hold nothing of one game more.
STORIES_CALLS = {
    "stories_trainer.cpp": [("add", (1, 2)), ("addPage", (0, 1)), ("addAction", (0, 1)), ("addSwitch", (0, 2)), ("addValue", (0, 2)), ("forDriver", (0, 1))],
    "stories_menus.cpp": [("sessionRow", (1, 2, 3)), ("registerSize", (0,))],
    "stories_capture.cpp": [("row", (1,))],
    "vcs_world_detail.cpp": [("percentSpec", (1, 2))],
    "vcs_save_anywhere.cpp": [("finishRequest", (0,))],
    "lcs_save.cpp": [("blockRefused", (0,))],
    "vcs_trainer.cpp": [("post", (0,)), ("vehicleAction", (0,)), ("finish", (2,))],
    "lcs_trainer.cpp": [("post", (0,)), ("vehicleAction", (0,)), ("finish", (2,))],
}
STORIES_BLOCKS = {
    "stories_trainer.cpp": [r"kKinds\[\] ="],
    "vcs_trainer.cpp": [r"kWeatherNames\[\] =", r"names\[ToggleCount\] ="],
    "vcs_save_anywhere.cpp": [r"std::string reasonNow\(", r"std::string loadReasonNow\("],
    "lcs_save.cpp": [r"std::string reasonNow\(", r"std::string blockLoadReason\("],
    "lcs_trainer.cpp": [r"kWeatherNames\[\] =", r"names\[ToggleCount\] =", r"std::string help\(const std::string &label\)"],
}
STORIES_ROWS = {
    "stories_trainer.cpp": [r"\{\s*\"[a-z]+\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*Id::"],
    "stories_menus.cpp": [r"\{\s*\"[A-Z][^\"]*\"\s*,\s*\"[^\"]*\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*\},",  # kPlaces: F2's category and heading
                          r"\{\s*\"VCS_[A-Z_]+\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*" + STR],
    "vcs_input.cpp": [r"\{\"[a-z0-9_]+\",\s*" + STR + r",\s*\"[A-Za-z-]+\",\s*Target::"],
    "vcs_trainer.cpp": [r"notice = " + STR + r"\s*[,;]", r"\{\{" + STR + r", -1\}\}"],
    "lcs_trainer.cpp": [r"notice = " + STR + r"\s*[,;]", r"\{\{" + STR + r", -1\}\}"],
}


def bully_texts(base, text):
    """The texts games/bully shows through the shared widgets, in the shapes of its own helpers (BULLY_* above)."""
    out = []
    for name, idx in BULLY_CALLS.get(base, ()):
        for m in re.finditer(r"(?<![\w:>.])%s\(" % name, text):
            out += args_of(text, m, idx)
    for start in BULLY_BLOCKS.get(base, ()):
        for m in re.finditer(start, text):
            out += lits(block_after(text, m.end()))
    for rx in BULLY_ROWS.get(base, ()):
        for m in re.finditer(rx, text, re.S):
            for g in m.groups():
                if g is not None:
                    out.append(decode(g))
            if rx.startswith("helpExtra"):
                out += lits(m.group(0))
    if base == "trainer.cpp":
        out += ["Chapter %d" % c for c in range(1, 7)]
        out += [k + " Press Enter to do it." for k in args_of_all(text, "addChoices", 1)]
        for m in re.finditer(r"\bkManners\[\] =", text):  # the sentence the code builds from a manner
            for n in re.finditer(r"\{\s*" + STR + r"\s*,\s*\"", block_after(text, m.end())):
                out.append("Appears in front of you and %s." % decode(n.group(1)))
    if base == "trainer_data.h":
        head = text.split("constexpr Outfit kOutfits")[0]
        out += lits(head)
    if base == "menu_settings.cpp":
        out += ["Not on the PS2 pad.", "On the PS2 pad: {0}."]
        for m in re.finditer(BULLY_ROWS[base][0], text, re.S):  # an env row's help with what the shared page adds to it
            out.append(decode(m.group(3)) + " Applies after a restart.")
    return out


def stories_texts(base, text):
    """The same for games/stories (STORIES_* above)."""
    out = []
    for name, idx in STORIES_CALLS.get(base, ()):
        for m in re.finditer(r"(?<![\w:>.])%s\(" % name, text):
            out += args_of(text, m, idx)
    for start in STORIES_BLOCKS.get(base, ()):
        for m in re.finditer(start, text):
            out += lits(block_after(text, m.end()))
    for rx in STORIES_ROWS.get(base, ()):
        for m in re.finditer(rx, text):
            out += [decode(g) for g in m.groups() if g is not None]
    return [s for s in out if s[:1] != '"' and s not in ("VCS", "LCS")]  # the piece behind a name in a sentence put together; the packs' marks


def args_of_all(text, name, idx):
    out = []
    for m in re.finditer(r"(?<![\w:>.])%s\(" % name, text):
        out += args_of(text, m, (idx,))
    return out


def sourceFiles(dirs=None, files=None):
    out = []
    for d in SCAN_DIRS if dirs is None else dirs:
        p = os.path.join(ROOT, d)
        if os.path.isfile(p):
            out.append(p)
            continue
        for ext in ("cpp", "h", "inc", "mm"):
            out += glob.glob(os.path.join(p, "**", "*." + ext), recursive=True)
    out += [os.path.join(ROOT, f) for f in (SCAN_FILES if files is None else files)]
    return sorted(f for f in set(out) if os.path.isfile(f) and not any(k in os.path.basename(f) for k in SKIP) and os.path.basename(f) not in ("gametext.cpp", "gametext.h", "launcher.h") and os.sep + "lang" + os.sep not in f
                  and "text_words" not in f and os.sep + "launcher" + os.sep not in os.path.relpath(f, ROOT))
    # (a game's launcher.h and launcher/ folder are the launcher's: tools/i18n.py; text_words.cpp rewrites the PS2 game's own texts)


def blank_comments(text):
    """Comments blanked (same length), so a quoted example in a comment is no text."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def block_after(text, start):
    """The { } block that starts at or after `start` (balanced; string and character literals skipped)."""
    i = n = text.find("{", start)
    depth = 0
    while 0 <= i < len(text):
        c = text[i]
        if c in "\"'":
            q = c
            i += 1
            while i < len(text) and text[i] != q:
                i += 2 if text[i] == "\\" else 1
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return text[n:i + 1]
        i += 1
    return ""


def table_texts(path, text):
    """The texts of the file's listed tables (TABLES); a table that is no longer there is an error: the list must follow the code. A key
    is a file name, or folder/file name where two files share a name (achievements/net.cpp, not Bully's net.cpp)."""
    out = []
    base = os.path.basename(path)
    for start, opt in TABLES.get(os.path.basename(os.path.dirname(path)) + "/" + base, TABLES.get(base, ())):
        hits = list(re.finditer(start, text))
        if not hits:
            raise SystemExit("i18n_game.TABLES: %s has no %r any more" % (base, start))
        out += opt.get("plus", ())
        for m in hits if "plus" not in opt else ():
            for lit in re.finditer(STR, block_after(text, m.end())):
                k = decode(lit.group(1))
                if text_ok(k) and re.match(opt.get("only", ""), k) and not ("not" in opt and re.match(opt["not"], k)):
                    out.append(opt.get("prefix", "") + k + opt.get("suffix", ""))
    return out


def collect(sources=None):
    """{English text: first source file} for the whole game (`sources`: of these files only)."""
    found = {}

    def add(key, path, shape=True):
        if text_ok(key, shape):
            found.setdefault(key, os.path.relpath(path, ROOT))

    for path in sourceFiles() if sources is None else sources:
        raw = open(path, encoding="utf-8", errors="replace").read()
        text = blank_comments(raw)
        base = os.path.basename(path)
        for k in table_texts(path, text):
            add(k, path)
        if os.sep + "games" + os.sep + "bully" + os.sep in path:
            for k in bully_texts(base, text):
                add(k, path)
        if os.sep + "games" + os.sep + "stories" + os.sep in path:
            for k in stories_texts(base, text):
                add(k, path)
        # explicit
        for m in EXPLICIT.finditer(text):
            args = split_args(text, m.end())
            if args:
                for k in literal_texts(text[args[0][0]:args[0][1]]) or []:
                    add(k, path, shape=False)  # a tr() call asks for exactly this text, pieces and all
        for m in EXPLICIT_N.finditer(text):
            for a in split_args(text, m.end())[:2]:
                for k in literal_texts(text[a[0]:a[1]]) or []:
                    add(k, path)
        # settings registrations: Rows::spec / toggle / choice / menuKey / lookRow (member calls) with a literal label
        for m in re.finditer(r"(?:[.>]|\b(?=addAction\(\"))(spec|toggle|choice|menuKey|lookRow|addAction)\(", text):
            args = split_args(text, m.end())
            for i in CALLS[m.group(1)]:
                if i < len(args):
                    for k in literal_texts(text[args[i][0]:args[i][1]]) or []:
                        add(k, path)
            if m.group(1) in ("choice", "lookRow") and len(args) > 3:
                for c in CHOICE_ITEM.finditer(text[args[3][0]:args[3][1]]):
                    add(decode(c.group(1)), path)
        for m in re.finditer(r"\bRows\s*\w*\s*[{(]\s*" + STR + r"\s*,\s*" + STR, text):
            add(decode(m.group(1)), path), add(decode(m.group(2)), path)
        for m in re.finditer(r"\bsettings::Rows\s+\w+\s*\{\s*" + STR + r"\s*,\s*" + STR, text):
            add(decode(m.group(1)), path), add(decode(m.group(2)), path)
        for m in ASSIGN.finditer(text):
            add(decode(m.group(2)), path)
        for m in ASSIGN_COND.finditer(text):
            add(decode(m.group(2)), path), add(decode(m.group(3)), path)
        # a page's title by its number, the marks at the end of a row, why the garage says no
        for m in re.finditer(r"const char \*\w*[tT]itle\((?:int|const) ?[^)]*\)\s*\{", text):
            for lit in re.finditer(STR, block_after(text, m.end() - 1)):
                add(decode(lit.group(1)), path)
        for m in re.finditer(r"(?:\bmarks\.push_back\(\{|\brefuse\(why, )" + STR, text):
            add(decode(m.group(1)), path)
        # choices lists
        for m in re.finditer(r"\b(?:choices|corners|steps)\b\s*(?:=|\.push_back\(|\{)", text):
            end = text.find(";", m.end())
            for c in CHOICE_ITEM.finditer(text[m.end():end if end > 0 else m.end() + 4000]):
                add(decode(c.group(1)), path)
        for m in re.finditer(r"std::vector<settings::Choice>\s+\w+\s*=\s*", text):
            end = text.find(";", m.end())
            for c in CHOICE_ITEM.finditer(text[m.end():end if end > 0 else m.end() + 4000]):
                add(decode(c.group(1)), path)
        for m in re.finditer(r"s\.choices\.push_back\(\{\s*" + STR, text):
            add(decode(m.group(1)), path)
        # trainer rows (first argument, and a help argument where the builder takes one)
        if base.startswith(("sa_trainer", "sa_menu_tabs", "sa_modplaces", "sa_modmgr", "sa_modkeys", "sa_keymap_view", "sa_coop", "sa_trainer_world", "sa_wardrobe")):
            for m in re.finditer(r"(?<![\w.:>])(?:%s)\(\s*" % "|".join(ROW_CALLS), text):
                args = split_args(text, text.index("(", m.start()) + 1)
                for a in args:
                    if not text[a[0]:a[1]].lstrip().startswith("["):  # a lambda
                        for k in literal_texts(text[a[0]:a[1]]) or []:
                            add(k, path)
        # button prompts: act(Act::X, LABEL, TOUCH[, key]), text(LABEL, TOUCH, PAD), finger(TEXT), shortcut(KEY, LABEL)
        if base in ("prompts_menus.cpp", "prompts_core.cpp", "prompts.cpp"):
            for name, idx in (("act", (1, 2)), ("text", (0, 1, 2)), ("finger", (0,)), ("shortcut", (1,)), ("pill", (1,))):
                for m in re.finditer(r"(?<![\w.:>])%s\(" % name, text):
                    args = split_args(text, m.end())
                    for i in idx:
                        if i < len(args):
                            for k in literal_texts(text[args[i][0]:args[i][1]]) or []:
                                add(k, path)
        # the key bindings table: {"id", SECTION, LABEL, HELP, default key}
        if base == "control_keys.h":
            for m in re.finditer(r"\{\"[a-z0-9_]+\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*" + STR +
                                 r"\s*,\s*(?:[A-Za-z_]\w*::)+[A-Za-z_]\w*\s*\}", text):
                for g in (1, 2, 3):
                    add(decode(m.group(g)), path)
        # entry table {id, tab, TITLE, HELP, W, fn}
        if base == "sa_menu_entries.cpp":
            for m in re.finditer(r"\{\s*\"[a-z0-9_.]+\"\s*,\s*\"[a-z0-9_]+\"\s*,\s*" + STR + r"\s*,\s*" + STR, text):
                add(decode(m.group(1)), path), add(decode(m.group(2)), path)
        # tabs: add("id", TITLE, GROUP, HELP, ...)
        for m in re.finditer(r"(?<![\w.])add\(\s*\"[a-z0-9_]+\"\s*,\s*" + STR + r"\s*,\s*" + STR + r"\s*,\s*" + STR, text):
            for g in (1, 2, 3):
                add(decode(m.group(g)), path)
        # {TITLE, HELP} pairs of the help table
        if base in ("sa_trainer_help_table.inc",):
            for m in PAIR.finditer(text):
                add(decode(m.group(1)), path), add(decode(m.group(2)), path)
        # F2 layout
        if base == "settings_layout.cpp":
            for m in re.finditer(r"\b(R|RL|A|AL)\(\s*\"[^\"]*\"\s*,\s*" + STR + r"(?:\s*,\s*" + STR + r")?(?:\s*,\s*" + STR + r")?", text):
                for g in m.groups()[1:]:
                    if g:
                        add(decode(g), path)
            for m in re.finditer(r"\bcategories\(\)[^{]*\{\s*(?:static\s+const[^{]*)?\{([^}]*)\}", text):
                for k in LIT.finditer(m.group(1)):
                    add(decode('"' + k.group(1) + '"'), path)
    if sources is None:
        for path in TOUCH_LAYOUTS:
            for k in context_names(path):
                add(k, path, shape=False)
    return found


# the touch layouts: the button editor lists a layout's contexts by name (platform/touch/touch.cpp editorContexts)
TOUCH_LAYOUTS = [os.path.join(ROOT, *p) for p in (("src", "platform", "touch", "layouts", "default.json"), ("games", "stories", "touch_layout.json"),
                                                  ("games", "bully", "touch_layout.json"))]


def context_names(path):
    text = open(path, encoding="utf-8").read()
    at = re.search(r'"contexts"\s*:\s*\[(.*?)\n\s*\]', text, re.S)
    rows = re.findall(r'\{\s*"id"\s*:\s*"([^"]+)"\s*,\s*"name"\s*:\s*"([^"]+)"', at.group(1)) if at else []
    return [name for which, name in rows if which not in ("settings", "panel")]


OWN = {"games/stories": os.path.join(ROOT, "games", "stories", "lang")}  # a game with language files of its own: its folder -> theirs


def collect_own(folder, shared):
    """The texts of one game's folder that the shared files do not have."""
    return {k: v for k, v in collect(sourceFiles([folder], [])).items() if k not in shared}


def esc(s):
    return i18n.esc(s)


def read(path):
    return i18n.read_lang(path)


def spec_of(s):
    """The printf conversions of a text (%d, %s, %%): they must match, a different one would crash snprintf."""
    return sorted(re.findall(r"%[-+#0]*\d*(?:\.\d+)?[diouxXeEfgGcsp]", s.replace("%%", "")))


def lang_files(folder=LANG):
    return sorted(p for p in glob.glob(os.path.join(folder, "*.lang")))


def write_template(found, folder=LANG):
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "en.lang"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# The template: every text of the in-game menus (tools/i18n.py extract-game). Copy it to <code>.lang, set @code and\n"
                "# @name, and write the translation after the tab. Keep {0} {1} and %d where the English has them.\n"
                "# Leave a text out and the game shows the English.\n@code en\n@name English\n")
        for k in sorted(found):
            f.write(esc(k) + "\t\n")
    return len(found)


def check(strict=False, quiet=False, allow_missing=False):
    """Returns the number of problems; prints a summary per language."""
    found = collect()
    problems = check_files(found, LANG, strict, quiet, allow_missing)
    for folder, langs in OWN.items():
        if not quiet:
            print("%s (its own texts):" % folder)
        problems += check_files(collect_own(folder, found), langs, strict, quiet, allow_missing)
    return problems


def check_files(found, folder, strict, quiet, allow_missing):
    problems = 0
    for path in lang_files(folder):
        info, lines, bad = read(path)
        code = info.get("code", "?")
        if code == "en":
            continue
        base = os.path.basename(path)
        missing = [k for k in found if k not in lines]
        unused = [k for k in lines if k not in found]
        wrong = [k for k in lines if i18n.placeholders(k) != i18n.placeholders(lines[k]) or spec_of(k) != spec_of(lines[k])]
        errs = []
        if not info.get("code") or not info.get("name"):
            errs.append("  needs @code and @name")
        for n in bad:
            errs.append("  line %d has no tab" % n)
        for k in wrong:
            errs.append("  placeholders differ: %r -> %r" % (k, lines[k]))
        if not quiet:
            print("%s (%s): %d translated, %d missing (shown in English), %d unused" % (code, base, len(found) - len(missing), len(missing), len(unused)))
            for e in errs:
                print(e)
            for k in missing[:8]:
                print("  missing: %r (%s)" % (k, found[k]))
            if len(missing) > 8:
                print("  ... and %d more missing" % (len(missing) - 8))
            for k in unused[:5]:
                print("  unused: %r" % k)
        problems += len(errs) + (0 if allow_missing else len(missing)) + (len(unused) if strict else 0)
    return problems


def stats():
    found = collect()
    print("%-8s %-14s %5d texts in the code" % ("en", "English", len(found)))
    for path in lang_files():
        info, lines, _ = read(path)
        if info.get("code") == "en":
            continue
        have = sum(1 for k in found if k in lines)
        print("%-8s %-14s %5d / %d translated, %d still English" % (info.get("code", "?"), info.get("name", ""), have, len(found), len(found) - have))


def main(cmd, strict=False, allow_missing=False):
    if cmd == "extract-game":
        found = collect()
        print("%d texts -> src/ui/lang/en.lang" % write_template(found))
        for folder, langs in OWN.items():
            print("%d texts -> %s/lang/en.lang" % (write_template(collect_own(folder, found), langs), folder))
        return 0
    if cmd == "stats-game":
        stats()
        return 0
    return 1 if check(strict, allow_missing=allow_missing) else 0
