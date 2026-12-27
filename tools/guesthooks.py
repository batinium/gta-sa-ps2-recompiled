#!/usr/bin/env python3
"""Which game functions the code in src/ replaces, and by what. Two features that replace the same one form a chain nobody planned: the one
installed last runs first, and one that does not call the function it found switches the other off.

    python3 tools/guesthooks.py          every function replaced more than once, and the places whose address is not known; exit 1 on a problem
    python3 tools/guesthooks.py --all    every replacement
    python3 tools/guesthooks.py --game bully    another game's code (bully, vcs, lcs, or a file or folder of it); without it San Andreas, the gate's scope

A text scan, no build. It starts at replaceFunction / registerFunction and finds the helpers around them by itself (core::hook::replace,
hookIfFound, a file's own hook()): a function that hands its address parameter on is a helper. Addresses are read through the constants,
aliases and tables of src/. The check is a rule of tools/check_duplicates.py (hook-twice, hook-unknown).
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codeindex as ci  # noqa: E402

# Functions replaced more than once on purpose: address -> (the files, first installed first; why that works). The one installed last runs
# first and has to call the one before. The order is that of the install() calls in src/main.cpp; the overrides come before all of them.
G = "src/game/"
CHAINS = {
    0x100FD0: ((G + "sa_texarena.cpp", G + "sa_drawdist.cpp"), "the heap checks run around the arena's answer (a block in the arena does not move)"),
    0x10CED0: ((G + "sa_texarena.cpp", G + "sa_drawdist.cpp"), "the heap checks run around the arena's allocation"),
    0x10D2C0: ((G + "sa_texarena.cpp", G + "sa_drawdist.cpp"), "the heap checks run around the arena's free"),
    0x19A1C0: ((G + "sa_net_stats.cpp", G + "sa_newweapons.cpp"), "the level that everyone has in a fight is asked for from inside a new weapon's own table; else each calls the one before"),
    0x166730: ((G + "sa_ee_native.cpp", G + "sa_timing_physics.cpp"), "the frame rate fix of the drive force calls the self-call wrapper"),
    0x169010: ((G + "sa_timing.cpp", G + "sa_timing_physics.cpp"), "the burnout fix calls the force log (SA_TIMING_DIAG=1 only)"),
    0x1F9DD0: ((G + "sa_timing_scripts.cpp", G + "sa_timing_script_ms.cpp"), "the lost milliseconds are added to the clocks, then the pass runs"),
    0x1FA720: ((G + "sa_timing_scripts.cpp", G + "sa_timing_script_ms.cpp"), "the lost milliseconds are added to the clocks, then the script runs or rests"),
    0x1FA870: ((G + "sa_scriptguard.cpp", G + "sa_cleo.cpp"), "CLEO commands of a main.scm are taken out first, the rest goes through the guard"),
    0x1FFB30: ((G + "sa_scriptguard.cpp", G + "sa_timing_scripts.cpp"), "the frame rate fix scales the command's numbers, then calls the guard, which is the whole function and calls nothing: it has to stay first"),
    0x1FFB70: ((G + "sa_scriptguard.cpp", G + "sa_timing_scripts.cpp"), "as 0x1FFB30, for the force on a lowrider"),
    0x201AC0: ((G + "sa_controls.cpp", G + "sa_trainer.cpp"), "the free camera runs after the camera of the mouse and the stick"),
    0x21C780: ((G + "sa_jitterrec.cpp", G + "sa_overlaysync.cpp", G + "sa_camtrace.cpp"), "three recorders: each calls the one before, then notes the camera"),
    0x231500: ((G + "sa_ee_scene.cpp", G + "sa_population.cpp"), "the spawn rules correct the answer of the native version"),
    0x24C580: ((G + "sa_timing.cpp", G + "sa_timing_physics.cpp"), "the jump and boat fixes call the force log (SA_TIMING_DIAG=1 only)"),
    0x271130: ((G + "sa_drawdist.cpp", G + "sa_foliage.cpp"), "the real distance of a fading entity goes to the bounded list"),
    0x273CF0: ((G + "sa_drawdist.cpp", G + "sa_foliage.cpp"), "the real distance of a fading entity goes to the bounded list"),
    0x27DEA0: ((G + "sa_mapcol.cpp", G + "sa_spawnguard.cpp"), "the guard refuses what is not an entity, the map mods' bounds are set for the rest"),
    0x581600: ((G + "sa_missionwait.cpp", G + "sa_cleo.cpp"), "a PC main.scm's line gets this disc's number first, then the wait for it starts anew"),
    0x2A2C30: ((G + "sa_trainer_quest.inc", G + "sa_net_map.cpp"), "either one may leave the check for closed areas out; else each calls the one before"),
    0x2A66A0: ((G + "sa_ee_native.cpp", G + "sa_hudscript.cpp"), "the line is noted for the HUD, then the self-call wrapper draws it"),
    0x2A6E20: ((G + "sa_glyphs.cpp", G + "sa_hudscript.cpp", G + "sa_menumouse.cpp"), "who prints is noted, then the button symbols are drawn; the pause menu's tab names are noted for the mouse (they only call the one before)"),
    0x2AFFA0: ((G + "sa_hudscript.cpp", G + "sa_timing.cpp"), "the HUD's blinking at 30 fps is set around the frame the HUD scripts see"),
    0x2C1420: ((G + "sa_ee_native.cpp", G + "sa_newweapons.cpp", G + "sa_drawdist.cpp"), "the streaming guard calls the self-call wrapper; a mod's model of a disc weapon is asked for between them"),
    0x27B450: ((G + "sa_timing.cpp", G + "sa_pardraw.cpp"), "SA_PARDRAW only: the drawing thread's frame ends here, the game's goes on to the timer"),
    0x300050: ((G + "sa_loading.cpp", G + "sa_drawdist.cpp"), "the read is noted, then timed; the timed one (SA_LOAD_LOG) calls the game's own code: it has to stay first"),
    0x325200: ((G + "sa_timing_physics.cpp", G + "sa_timing_script_ms.cpp"), "the lost milliseconds are added to a burning bike's counter after its control, the standing still fix included"),
    0x344090: ((G + "sa_ee_scene.cpp", G + "sa_rwcheck.cpp", G + "sa_pardraw.cpp"), "a looped list is repaired before the native version walks it; SA_PARDRAW notes drawing's frames in it first"),
    0x3C7B20: ((G + "sa_newids.cpp", G + "sa_drawdist.cpp"), "old collision is freed, then the big buffer is used; that one calls the game's own code: it has to stay first"),
    0x3C7D70: ((G + "sa_newids.cpp", G + "sa_drawdist.cpp"), "as 0x3C7B20, the older file format"),
    0x53B368: ((G + "sa_timing.cpp", G + "sa_timing_physics.cpp"), "the water and lean fixes call the force log (SA_TIMING_DIAG=1 only)"),
    0x550248: ((G + "sa_overrides.cpp", G + "sa_timing_sky.cpp"), "the stars hold their numbers, every other caller gets the 31-bit rand"),
}
# Replacements whose address only a run knows: (file, address argument) -> why
AT_RUN_TIME = {
    ("src/core/rw/flip_pacing.cpp", "game.vblankHandler"): "shared RenderWare flip: the game hands its addresses in (San Andreas: sa_timing.cpp kFnFlipHandler)",
    ("src/core/rw/flip_pacing.cpp", "game.dmaQueue"): "shared RenderWare flip (San Andreas: kFnDmaQueue 0x34D028; SA_PARDRAW's sa_pardraw.cpp replaces it again after it: the frame that is out is waited for, then the queue goes on as ever)",
    ("src/core/rw/flip_pacing.cpp", "game.packetFlush"): "shared RenderWare flip (San Andreas: kFnPacketFlush 0x34DC80; SA_PARDRAW's sa_pardraw.cpp replaces it again after it, as 0x34D028)",
    ("src/core/rw/widescreen.cpp", "game.cameraSize"): "shared RenderWare widescreen: the game hands its addresses in",
    ("src/core/rw/widescreen.cpp", "game.planes"): "shared RenderWare widescreen: the game hands its addresses in",
    ("src/core/guest/heap.cpp", "layout.afterSetupHeap"): "shared heap move: each game hands in the function crt0 calls after SetupHeap (San Andreas: kAfterSetupHeap in sa_addr.h)",
    ("src/core/guest/heap.cpp", "layout.endOfHeap"): "shared heap move: the game's EndOfHeap stub, if it has one (San Andreas: kEndOfHeap in sa_addr.h)",
    (G + "sa_achievements.cpp", "fn"): "the game's button cheat table, read from its memory (functions of the cheats only)",
    (G + "sa_fntrace.cpp", "addr"): "the list of SA_FNTRACE, a debug tool",
    (G + "sa_lodlights.cpp", "addr"): "puts its own functions back when one of them could not be replaced",
    (G + "sa_pardraw.cpp", "Address"): "SA_PARDRAW only: the heap and streaming functions its install() lists as template arguments",
    (G + "sa_quicksave.cpp", "h.at"): "the six kFnCard* functions of the memory card code; sa_mapsave.cpp takes other ones there",
}

# What was looked at for each game: (CHAINS, AT_RUN_TIME). A game that is not here (Stories, not ported yet) is only listed, never judged.
REVIEWED = {
    "sa": (CHAINS, AT_RUN_TIME),
    "bully": ({0x288970: (("games/bully/timing_fights.cpp", "games/bully/script_presses.cpp"), "the script's Cross request is noted, then the stick timing fix runs if enabled"),
               0x36C0C0: (("games/bully/timing_fights.cpp", "games/bully/direct_keys.cpp"), "which way a stick has to spin is noted, then the frame rate fix runs"),
               0x1888B0: (("games/bully/net_traffic.cpp", "games/bully/freeze_guards.cpp"), "the empty seat is repaired before the traffic hook checks the rider"),
               0x1D4000: (("games/bully/mouse_look.cpp", "games/bully/noclip.cpp"), "noclip runs first, then calls the mouse camera"),
               0x398030: (("games/bully/menu_mouse.cpp", "games/bully/text_words.cpp"), "text substitutions call the menu's width recorder"),
               0x39EDE0: (("games/bully/scholarship.cpp", "games/bully/freeze_guards.cpp"), "the freeze guard handles its mission case, then calls the Scholarship check"),
               0x404EE0: (("games/bully/se_map.cpp", "games/bully/net_places.cpp"), "the multiplayer map calls the Scholarship blips before adding player marks"),
               0x43F230: (("games/bully/quicksave.cpp", "games/bully/se_save.cpp"), "the Scholarship save calls quicksave's fill before recording levels")},
              {("games/bully/script_trace.cpp", "address"): "BULLY_TRACE_SCRIPT, a debug tool: the functions the game itself hands to Lua",
               ("games/bully/net_coop.cpp", "address"): "install's hook lambda receives each address and saves the previous function in g_original by Hook",
               ("games/bully/net_deeds.cpp", "address"): "install's hook lambda receives each address and saves the previous function in g_original by Hook"}),
}

# name -> the places of the address and of the new function; ps2_overlay::wrap takes the function found at an address, not the address
DIRECT = {"replaceFunction": (0, 1), "registerFunction": (0, 1), "lookupFunction": (0, None), "ps2_overlay::wrap": (0, 1),
          "core::hook::replace": (1, 2)}
IDENT = r"[A-Za-z_]\w*"
REF = re.compile(r"(?:::)?%s(?:::%s)*" % (IDENT, IDENT))


def _blank(m):
    """A comment or a string as spaces, so that places and lines stay."""
    return re.sub(r"[^\n]", " ", m.group(0))


def strip(text):
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', _blank, text, flags=re.S)


def call_args(text, at, angles=False):
    """The arguments of the bracket that opens at text[at]: ([text, ...], the place after it)."""
    depth, start, out = 0, at + 1, []
    for i in range(at, len(text)):
        c = text[i]
        if c in "([{" or (angles and c == "<"):
            depth += 1
        elif c in ")]}" or (angles and c == ">" and text[i - 1] != "-"):
            depth -= 1
        if (c == "," and depth == 1) or depth == 0:
            if text[start:i].strip() or c == ",":
                out.append(" ".join(text[start:i].split()))
            start = i + 1
            if depth == 0:
                return out, start
    return out, len(text)


class Scan:
    def __init__(self, root, index, game="sa"):
        self.index = {rel: d for rel, d in index.items() if d["lang"] == "c" and
                      (rel.startswith("src/") if game == "sa" else ci.in_game(rel, game) and rel.endswith(ci.C_EXT))}
        self.text, self.consts = {}, {}
        for rel, d in self.index.items():
            with open(os.path.join(root, rel), encoding="utf-8", errors="replace") as f:
                self.text[rel] = f.read()
            for c in d["consts"]:
                self.consts.setdefault(c["name"], []).append((rel, c))
        self.code, self.found = {}, []
        self.scan()

    def stripped(self, rel):
        if rel not in self.code:
            self.code[rel] = strip(self.text[rel])
        return self.code[rel]

    # ---- the calls
    def scan(self):
        helpers = [(None, None, name, pos) for name, pos in DIRECT.items()]  # (its file or None: everywhere, namespace, name, places)
        known = set()
        while helpers:
            only, space, name, pos = helpers.pop()
            rx = re.compile(r"(?<![\w.>])((?:%s::)*)%s\s*\(" % (IDENT, name) if space else r"((?:\.|->|\b))%s\s*\(" % name)
            for rel in [only] if only else sorted(self.index):
                if name not in self.text[rel]:
                    continue
                code = self.stripped(rel)
                for m in rx.finditer(code):
                    if space and m.group(1) and m.group(1).rstrip(":").split("::")[-1] != space.split("::")[-1]:
                        continue
                    args, _ = call_args(code, m.end() - 1, True)
                    line = code.count("\n", 0, m.start(1)) + 1
                    if len(args) <= max(p or 0 for p in pos) or re.match(r"(const\s+)?%s\s*[&*]?\s+[&*]?%s$" % (REF.pattern, IDENT), args[pos[0]]):
                        continue  # the helper's own head
                    addr, fn = args[pos[0]], args[pos[1]] if pos[1] is not None else ""
                    outer, params = self.around(rel, m.start(1), line)
                    if name == "ps2_overlay::wrap":
                        before = re.findall(r"\b%s\s*=[^;=]*?\b(?:lookupFunction|cutsceneFunction)\(([^()]*)\)" % re.escape(addr), code[:m.start(1)])
                        addr = before[-1].strip() if before else addr
                    if addr in params:
                        if pos[1] is None:
                            continue  # a lookup in a helper replaces nothing
                        new = (None if rel.endswith((".h", ".inc")) else rel, outer["qual"].rpartition("::")[0] or "-", outer["name"],
                               (params.index(addr), params.index(fn) if fn in params else None))
                        if new[:3] not in known:
                            known.add(new[:3])
                            helpers.append(new)
                    elif not re.match(r"g_orig\w*$", fn):  # (with the function it found: the feature takes itself out again)
                        self.found.append({"call": name, "arg": addr, "fn": fn, "file": rel, "line": line,
                                           "addresses": self.value(addr, rel) if not REF.fullmatch(addr) or not self.local(addr, rel, outer) else []})

    def around(self, rel, at, line):
        """The function around a call, as {name, qual, line, end}, and the names of its parameters."""
        code = self.stripped(rel)
        inside = [f for f in self.index[rel]["funcs"] if f["line"] <= line <= f["end"] and f["name"] + "(" in f["sig"] and "#" not in f["sig"]]
        if inside:
            f = max(inside, key=lambda f: f["line"])
            params = call_args(f["sig"], f["sig"].index("(", f["sig"].index(f["name"] + "(")))[0]
        else:  # the index loses its way after a macro that makes functions: the last head before the call
            heads = list(re.finditer(r"^ *[\w:<>&* ]+?\b(%s)(\([^(){};]*\))\s*\{" % IDENT, code[:at], re.M))
            if not heads:
                return None, []
            h = heads[-1]
            f = {"name": h.group(1), "qual": h.group(1), "line": code.count("\n", 0, h.start()) + 1, "end": line}
            params = call_args(h.group(2), 0)[0]
        return f, [re.split(r"\W+", p.split("=")[0].strip())[-1] for p in params]

    def local(self, name, rel, outer):
        """Is `name` a variable of the function around the call?"""
        if not outer:
            return False
        body = "\n".join(self.stripped(rel).split("\n")[outer["line"] - 1:outer["end"]])
        return re.search(r"\buint32_t\s+(?:%s\s*=[^;]*,\s*)?%s\b|\[[^\]]*\b%s\b[^\]]*\]\s*:" % (IDENT, name, name), body) is not None \
            and not re.search(r"\bconstexpr\s+uint32_t\s+%s\b" % name, body)

    # ---- the addresses
    def headers(self, rel):
        """The headers that file `rel` includes: of src/, or next to it, or (Stories' "game/x.h") of that name in the game."""
        out = []
        for h in re.findall(r'^\s*#\s*include\s*"([^"]+)"', self.text[rel], re.M):
            if "src/" + h in self.index:
                out.append("src/" + h)
            elif not rel.startswith("src/"):
                out += [r for r in self.index if r.endswith("/" + h.split("/")[-1])]
        return out

    def constant(self, ref, rel):
        """(file, constant) that `ref` means in file `rel`; several when the name alone does not say which."""
        ref = ref.lstrip(":")
        head, _, rest = ref.partition("::")
        code = self.stripped(rel)
        alias = None
        for where in [rel] + self.headers(rel) if rest else []:
            alias = alias or re.search(r"\bnamespace\s+%s\s*=\s*([\w:]+)\s*;" % head, self.stripped(where))
        if alias:
            ref = alias.group(1).lstrip(":") + "::" + rest
        name = ref.split("::")[-1]
        all_ = self.consts.get(name, [])
        if "::" not in ref:
            own = [c for c in all_ if c[0] == rel]
            if own:
                return own
            used = re.search(r"\busing\s[^;=]*?([\w:]+::%s)\b[^;=]*;" % name, code)
            spaces = re.findall(r"\busing\s+namespace\s+([\w:]+)\s*;", code)
            for full in ([used.group(1)] if used else []) + [s + "::" + name for s in spaces]:
                hit = [c for c in all_ if ("::" + c[1]["scope"] + "::" + name).endswith("::" + full.lstrip(":"))]
                if hit:
                    return hit
            return all_
        hit = [c for c in all_ if ("::" + c[1]["scope"] + "::" + name).endswith("::" + ref)]
        short = [c for c in hit if c[1]["scope"] in (ref.rpartition("::")[0], "gtasa::" + ref.rpartition("::")[0])]
        return short or hit

    def value(self, text, rel, depth=0):
        """The addresses `text` stands for in file `rel` ([]: not known); a table indexed by a variable gives them all."""
        text = text.strip()
        if re.fullmatch(r"0[xX][0-9A-Fa-f]+[uU]?|\d+[uU]?", text):
            return [int(text.rstrip("uU"), 0)]
        if depth > 6:
            return []
        m = re.fullmatch(r"(%s)\s*\[(.*?)\](?:\.(\w+))?" % REF.pattern, text)
        if m:
            return self.table(m.group(1), m.group(2), m.group(3), rel, depth)
        if not REF.fullmatch(text):
            return []
        got = set()
        for where, c in self.constant(text, rel):
            got.add(tuple([c["value"]] if c.get("value") is not None else self.value(c.get("value_text") or "", where, depth + 1)))
        return list(got.pop()) if len(got) == 1 else []

    def table(self, ref, index, field, rel, depth):
        name = ref.split("::")[-1]
        head = re.compile(r"\b(%s)\s+(?:const\s+)?%s\s*\[[^\]]*\]\s*=?\s*\{" % (REF.pattern, name))
        for where in [rel] + sorted(r for r in self.index if r != rel and r.endswith(".h") and name in self.text[r]):
            code = self.stripped(where)
            m = head.search(code)
            if not m:
                continue
            rows = call_args(code, m.end() - 1)[0]
            if index.isdigit():
                rows = rows[int(index):int(index) + 1]
            if field:
                s = re.search(r"\bstruct\s+%s\s*\{(.*?)\}\s*;" % m.group(1).split("::")[-1], code, re.S)
                names = [re.sub(r"\[.*?\]|=.*", "", n).split()[-1].lstrip("*&") for part in (s.group(1).split(";") if s else []) if part.strip()
                         for n in part.split(",")]
                at = names.index(field) if field in names else None
                rows = [call_args(r, 0)[0] for r in rows]
                rows = [r[at] if at is not None and at < len(r) else "" for r in rows]
            got = [self.value(r, where, depth + 1) for r in rows]
            return sorted({v for g in got for v in g if v}) if got and all(got) else []  # 0: the row has none
        return []


def replacements(root=ci.ROOT, index=None, game="sa"):
    """[{call, arg, fn, file, line, addresses}]: every call in the game's code (San Andreas: src/) that replaces or looks up a game
    function; addresses []: not known."""
    if index is None:
        index = ci.load(root) if game == "sa" else ci.load_with_games(root, game=game)
    found = Scan(root, index, game).found
    if game in ("vcs", "lcs"):  # code of both cities names the other one's addresses too
        other = "Lcs" if game == "vcs" else "Vcs"
        found = [r for r in found if not re.match(r"(?:\w+::)*k%s[A-Z]" % other, r["arg"])]
    return sorted(found, key=lambda r: (r["file"], r["line"]))


def hook_problems(found, chains=None, at_run_time=None):
    """-> ([{rule, path, message}], {address: [replacement]} of those replaced by more than one function, how many have no known address)."""
    chains, at_run_time = CHAINS if chains is None else chains, AT_RUN_TIME if at_run_time is None else at_run_time
    out, by, unknown = [], {}, []
    for r in found:
        if r["call"] == "lookupFunction":
            continue
        for a in r["addresses"]:
            by.setdefault(a, []).append(r)
        if not r["addresses"]:
            unknown.append(r)
            if (r["file"], r["arg"]) not in at_run_time:
                out.append({"rule": "hook-unknown", "path": "%s:%d" % (r["file"], r["line"]), "message":
                            "replaces the game function %s, whose address tools/guesthooks.py cannot read: use a constant, or add it to AT_RUN_TIME there with the reason" % r["arg"]})
    twice = {a: rs for a, rs in sorted(by.items()) if len({(r["file"], r["fn"]) for r in rs}) > 1}
    for a, rs in twice.items():
        files = sorted(f for f, _ in {(r["file"], r["fn"]) for r in rs})
        if files != sorted(chains.get(a, ((), ""))[0]):
            out.append({"rule": "hook-twice", "path": "%s:%d" % (rs[-1]["file"], rs[-1]["line"]), "message":
                        "the game function 0x%X is replaced by %s: the last one installed runs first and must call the one before. When it does, "
                        "add the files in that order to CHAINS in tools/guesthooks.py with the reason"
                        % (a, ", ".join("%s:%d (%s)" % (r["file"], r["line"], r["fn"].lstrip("&")) for r in rs))})
    for a in sorted(set(chains) - set(twice)):
        out.append({"rule": "hook-twice", "path": "tools/guesthooks.py", "message": "0x%X in CHAINS is no longer replaced twice: take it out" % a})
    for f, arg in sorted(set(at_run_time) - {(r["file"], r["arg"]) for r in unknown}):
        out.append({"rule": "hook-unknown", "path": "tools/guesthooks.py", "message": "%s %s in AT_RUN_TIME is gone: take it out" % (f, arg)})
    return out, twice, len(unknown)


def main():
    import guestdb  # noqa: E402  (it imports this module)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--all", action="store_true", help="every replacement")
    guestdb.add_game_arg(ap)
    a = ap.parse_args()
    return max(show_game(g, a.all, guestdb.title(g)) for g in guestdb.pick_games(a.game))


def show_game(game, every, title):
    print("== %s ==" % title)
    chains, at_run_time = REVIEWED.get(game, ({}, {}))
    found = [r for r in replacements(game=game) if r["call"] != "lookupFunction"]
    if every:
        for r in found:
            print("%-22s %s:%d  %s(%s, %s)" % (" ".join("0x%X" % a for a in r["addresses"][:6]) or "?", r["file"], r["line"], r["call"], r["arg"], r["fn"]))
    bad, twice, unknown = hook_problems(found, chains, at_run_time)
    judged = game in REVIEWED
    for a, rs in twice.items():
        print("0x%X  %s\n    %s" % (a, ", ".join("%s:%d %s" % (r["file"], r["line"], r["fn"]) for r in rs), chains.get(a, ("", "NOT IN CHAINS" if judged else "not looked at yet"))[1]))
    for p in bad if judged else []:
        print("[%s] %s: %s" % (p["rule"], p["path"], p["message"]))
    print("guest hooks: %s (%d replacements, %d functions replaced more than once, %d addresses not known)"
          % ("listed only, no chain of this game was reviewed" if not judged else "%d problem(s)" % len(bad) if bad else "ok", len(found), len(twice), unknown))
    return 1 if bad and judged else 0


if __name__ == "__main__":
    sys.exit(main())
