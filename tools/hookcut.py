#!/usr/bin/env python3
"""Hooks that use the result of a game function which an EE checkpoint can cut short.

    python3 tools/hookcut.py [--game sa|bully|vcs|lcs]     the calls to look at, one line each
    python3 tools/hookcut.py --all                         every call of a game function from our code, the safe ones too
    python3 tools/hookcut.py --show                        with the lines after the call
    python3 tools/hookcut.py --exits                       hooks with a way out that neither calls the game nor sets ctx->pc
    python3 tools/hookcut.py --callee 0x10CED0             can this function be cut short, how big is it with all it calls, can it wait?
    python3 tools/hookcut.py --whole                       judges the places of callWhole that hold checkpoints back; exit 1: one needs a reason

A converted function looks for a due checkpoint at every call it makes and at every loop's end. When one is due it returns at once, its
callers with it, and the scheduler finishes it later from the guest's registers. A hook that called it goes on too early: registers and
memory hold half an answer, what the hook does next is not done again after the real end, and a register it writes is one the function
still needs. Safe: nothing after the call, a function that neither calls nor loops ("leaf"), checkpoints deferred around the call
(core::hook::CheckpointDefer, or callWhole of core/guest/whole_call.h: "whole"; "watched": only counted), or a look at g_checkpointUnwind / ctx->pc before the result is used ("asks": read the code, it only says
that the word is there). Never defer around a function that waits or runs long: --callee says which system calls it can reach.

A loop that looks at memory until an interrupt handler has changed it is a wait too, and held back it never ends. WAIT_LOOPS names those
known (the flush of RenderWare's drawing packet, which the end of every texture goes through). Calls through a pointer (virtual functions,
RenderWare's device table) are not followed: "not known" is no "cannot wait". The San Andreas stop of 24 December went through two of them.
--whole: a place with a way to a wait, with calls through a pointer or with a callee the scan does not find needs a comment
"hookcut: <why it is right>" on the line of its WholeSite or right above it ("hookcut: callee 0x10CD50: ..." names a callee not found).

A text scan of our code and of the generated code: it needs generated-<game>/ and no build. It lists, it does not judge (but for --whole).
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import codeindex as ci  # noqa: E402
import guestdb  # noqa: E402
import guesthooks  # noqa: E402

CALL = re.compile(r"(?<![\w.>:])((?:[\w:]|->|\.)*\w(?:<[^<>;(){}]*>|\[[^\[\]]*\])?)\s*\(\s*([\w.>-]*(?:ram|RAM|mem)\w*(?:\(\))?)\s*,\s*(&?[\w.>-]+)\s*,\s*(&?[\w.>-]+)\s*\)")
GUARD = re.compile(r"CheckpointDefer\s+\w|deferCheckpoints\s*\(|\bWhole\s+\w+\s*\(|\bBorrowed\s*<")  # (Bully's Whole and Borrowed: timing_step.h)
HOST = re.compile(r"(?i)run_?time|\brt\b")  # the third argument of a game function; else it is one of our own helpers
WHOLE = re.compile(r"callWhole\(\s*(\w+)\s*,\s*&?([^,;]+?)\s*,\s*([\w.>-]+)\s*,\s*([\w.>&-]+)\s*,\s*[\w.>-]+\s*\)")  # core/guest/whole_call.h
ASKS = re.compile(r"g_checkpointUnwind|ctx->pc\s*[!=]=|\bc?\w*[.>]pc\s*[!=]=")
WAITS = {"WaitSema", "SleepThread", "sceSifCallRpc", "WaitEventFlag", "SuspendThread", "ExitThread", "ExitDeleteThread", "RotateThreadReadyQueue",
         "sceGsSyncV", "sceGsSyncPath", "sceCdSync", "sceCdDiskReady", "sceSifSyncIop", "sceMcSync"}

# Game functions that loop until an interrupt handler has run (found by reading; a game that is not here has none known, which is not none).
WAIT_LOOPS = {
    "sa": {0x34DC80: "flush of the drawing packet", 0x34F420: "all drawing done"},
    "bully": {0x2335E0: "flush of the drawing packet", 0x234D80: "all drawing done", 0x1F6C90: "vertical blank", 0x1F5A80: "vertical blank"},
}
# Calls through a pointer whose target is known: RenderWare's raster end goes through the device's table.
POINTERS = {"sa": {0x342EA0: [0x355848]}}
REASON = re.compile(r"hookcut:\s*(\S.*)")


class Callees:
    """What the generated code of a function does: calls, loops, system calls."""
    def __init__(self, game):
        self.game, self.graph, self.seen = game, guestdb.callgraph(game=game) or {"callees": {}}, {}

    def own(self, addr):
        if addr not in self.seen:
            p = guestdb.generated_file(addr, game=self.game)
            text = guestdb._read(p) if p else ""
            self.seen[addr] = None if not text else {
                "calls": len(re.findall(r"GuestBranchKind::(?:Direct|Indirect)Call", text)), "indirect": "GuestBranchKind::IndirectCall" in text,
                "jumps": len(re.findall(r"GuestBranchKind::(?:Direct|Indirect)Jump|^\s*\w+_0x[0-9a-f]+\(rdram, ctx, runtime\)", text, re.M)), "loops": text.count("eeCheckpointDue("),
                "system": set(re.findall(r"ps2_(?:syscalls|stubs)::(\w+)", text))}
        return self.seen[addr]

    def cut(self, addr):
        o = self.own(addr)
        return None if o is None else bool(o["calls"] or o["loops"] or o["jumps"])

    def reach(self, addr, most=3000):
        """(functions it can reach, those with a loop, has an indirect call, {system call that waits: the way there})"""
        todo, way, loops, indirect, waits = [addr], {addr: None}, 0, 0, {}
        while todo and len(way) < most:
            a = todo.pop(0)
            o = self.own(a)
            found = set(o["system"] & WAITS) if o else set()
            if a in WAIT_LOOPS.get(self.game, {}):
                found.add("0x%X %s" % (a, WAIT_LOOPS[self.game][a]))
            if o:
                loops += bool(o["loops"])
                indirect += o["indirect"]
            for s in found - set(waits):
                path, b = [], a
                while b is not None:
                    path.append("%X" % b)
                    b = way[b]
                waits[s] = " < ".join(path)
            for callee in [c for c, _, _ in self.graph["callees"].get("%X" % a, [])] + POINTERS.get(self.game, {}).get(a, []):
                if callee not in way:
                    way[callee] = a
                    todo.append(callee)
        return len(way), loops, indirect, waits

    def text(self, addr):
        o = self.own(addr)
        if o is None:
            return "no generated code found"
        if not self.cut(addr):
            return "leaf"
        n, loops, indirect, waits = self.reach(addr)
        return "%d calls, %d loops; reaches %d functions, %d with loops%s%s" % (
            o["calls"], o["loops"], n, loops, "; not known: %d with calls through a pointer" % indirect if indirect else "", "; can wait: " + ", ".join(sorted(waits)) if waits else "")


def originals(scan):
    """{(file, variable the replaced function is kept in): [address, ...]} from the calls that install the hooks."""
    out = {}
    for r in scan.found:
        line = scan.stripped(r["file"]).split("\n")
        stmt = " ".join(line[r["line"] - 1:r["line"] + 2])
        for m in re.finditer(r"([\w.\[\]:>-]*[oO]rig[\w.\[\]]*|g_(?:real|game|next|prev)\w*)", stmt):
            out.setdefault((r["file"], re.sub(r"\[.*?\]", "[]", m.group(1))), []).extend(r["addresses"])
            break
    return out


def hook_around(funcs, line):
    inside = [f for f in funcs if f["line"] <= line <= f["end"] and "#" not in f["sig"]]
    return max(inside, key=lambda f: f["line"]) if inside else None


def skip_statement(code, i, end):
    """The place behind the statement (or block, or if with its else) that starts at i."""
    while i < end and code[i].isspace():
        i += 1
    m = re.compile(r"(?:if|for|while|switch)\b[^(]*(?=\()").match(code, i)
    if m:
        i = skip_statement(code, guesthooks.call_args(code, m.end())[1], end)
        m = re.compile(r"\s*else\b").match(code, i)
        return skip_statement(code, m.end(), end) if m else i
    depth = 0
    while i < end:
        c = code[i]
        depth += (c in "({[") - (c in ")}]")
        i += 1
        if depth == 0 and c in ";}":
            break
    return i


def after(code, at, end):
    """What can run after the statement at `at` before the function's end; "" when nothing can."""
    out, i = [], skip_statement(code, at, end)
    while i < end:
        while i < end and code[i].isspace():
            i += 1
        if i >= end:
            break
        m = re.compile(r"else\b").match(code, i)  # not after this branch
        if m:
            i = skip_statement(code, m.end(), end)
        elif code[i] == "}":
            i += 1
        elif re.compile(r"return\s*;").match(code, i):
            break
        else:
            j = skip_statement(code, i, end)
            out.append(code[i:j])
            if re.compile(r"return\b").match(code, i):
                break
            i = j
    return "\n".join(out)


def calls(game):
    index = ci.load() if game == "sa" else ci.load_with_games(game=game)
    scan = guesthooks.Scan(ci.ROOT, index, game)
    kept = originals(scan)
    for rel in sorted(scan.index):
        code = scan.stripped(rel)
        for m in sorted([*CALL.finditer(code), *WHOLE.finditer(code)], key=lambda x: x.start()):
            whole = m.re is WHOLE
            name, ctx = (m.group(2), m.group(4)) if whole else (m.group(1), m.group(3))
            if not whole and not HOST.search(m.group(4)):
                continue
            if re.search(r"PS2_GUEST_CC|\bvoid\s*$", code[max(0, m.start() - 40):m.start()]) or name in ("if", "while", "return"):
                continue
            line = code.count("\n", 0, m.start(1)) + 1
            f = hook_around(scan.index[rel]["funcs"], line)
            if not f:
                continue
            starts = [0] + [x.end() for x in re.finditer("\n", code)]
            begin, end = starts[f["line"] - 1], starts[f["end"]] if f["end"] < len(starts) else len(code)
            statement = code[max(code.rfind(c, 0, m.start()) for c in ";{}") + 1:m.start()]
            rest = "" if re.search(r"\breturn\s*$", statement) else after(code, m.start(), end)
            args = re.search(r"<([^<>]*)>", name)
            addr = scan.value(args.group(1), rel) if args else kept.get((rel, re.sub(r"\[.*?\]", "[]", name)), [])
            watched = whole and re.search(r"\b%s\{[^;]*Kind::Watch" % m.group(1), code)
            yield {"file": rel, "whole": "watched" if watched else "whole" if whole else "", "site": m.group(1) if whole else "", "line": line, "in": f["name"], "name": name, "ctx": ctx, "addresses": sorted(set(addr)), "after": rest,
                   "deferred": bool(GUARD.search(code[begin:m.start()])), "asks": bool(ASKS.search(rest))}


def site_reason(scan, rel, site):
    """The "hookcut:" comment at the place's WholeSite: on its line or in the comment right above it."""
    with open(os.path.join(ci.ROOT, rel), encoding="utf-8") as f:
        lines = f.read().split("\n")
    for i, text in enumerate(lines):
        if not re.search(r"WholeSite\s+%s\b" % re.escape(site), text):
            continue
        j = i
        while j >= 0 and (j == i or lines[j].strip().startswith("//")):
            m = REASON.search(lines[j])
            if m:
                return m.group(1)
            j -= 1
    return ""


def judge_whole(game, facts):
    """Every place that holds checkpoints back for its call; the number of those that need a reason and have none."""
    index = ci.load() if game == "sa" else ci.load_with_games(game=game)
    scan = guesthooks.Scan(ci.ROOT, index, game)
    bad, places = 0, 0
    for c in calls(game):
        if c["whole"] != "whole":
            continue
        places += 1
        reason = site_reason(scan, c["file"], c["site"])
        named = re.match(r"callee (0x[0-9A-Fa-f]+)[:;,.]?\s*", reason)  # the scan does not find it: the comment says which one it is
        if named and not c["addresses"]:
            c["addresses"], reason = [int(named.group(1), 16)], reason[named.end():]
        doubts = [] if c["addresses"] else ["callee not found"]
        for a in c["addresses"]:
            if facts.own(a) is None:
                doubts.append("0x%X: no generated code found" % a)
                continue
            _, _, indirect, waits = facts.reach(a)
            doubts += ["0x%X waits in %s: %s" % (a, w, way) for w, way in sorted(waits.items())]
            if indirect:
                doubts.append("0x%X not known: %d functions with calls through a pointer" % (a, indirect))
        state = "cannot wait" if not doubts else "reason" if reason else "NO REASON"
        bad += state == "NO REASON"
        print("%-11s %s:%d %s %s" % (state, c["file"], c["line"], c["site"], " ".join("0x%X" % a for a in c["addresses"])))
        for d in doubts:
            print("            %s" % d)
        if doubts and reason:
            print("            -> %s" % reason)
    print("hookcut: %d places hold checkpoints back, %d without a reason" % (places, bad))
    return bad


HOOK = re.compile(r"PS2_GUEST_CC\s+void\s+([\w:]+)\s*\([^)]*?R5900Context\s*\*\s*(\w+)[^)]*\)\s*\{")
KEYWORD = re.compile(r"(if|for|while|switch|do|else|try|catch)\b")


class Exits:
    """The ways out of a hook. A way is settled when ctx->pc was set or a game function ran on it (that sets it); a helper that gets ctx
    counts when it does one of these itself."""

    def __init__(self, scan):
        self.bodies, self.known = {}, {}
        for rel in sorted(scan.index):
            code = scan.stripped(rel)
            starts = [0] + [m.end() for m in re.finditer("\n", code)]
            for f in scan.index[rel]["funcs"]:
                a, b = starts[f["line"] - 1], starts[f["end"]] if f["end"] < len(starts) else len(code)
                self.bodies.setdefault(f["name"], []).append(code[a:b])

    def settles(self, name):
        if name not in self.known:
            self.known[name] = False  # (a helper that calls itself)
            self.known[name] = any(self.settled(b[b.find("{"):], None) for b in self.bodies.get(name, []))
        return self.known[name]

    def settled(self, text, ctx):
        if re.search(r"(?:->|\.)\s*pc\s*=(?!=)", text):
            return True
        for m in re.finditer(r"([\w\]>)]+)\s*\(", text):
            args = guesthooks.call_args(text, m.end() - 1)[0]
            name = m.group(1).split("::")[-1]
            if len(args) >= 3 and HOST.search(args[-1]) and not self.bodies.get(name):
                return True  # through a pointer, ps2GameFunction<>, callGuest, callWhole
            if (ctx is None or any(re.search(r"\b%s\b" % ctx, x) for x in args)) and name in self.bodies and self.settles(name):
                return True
        return False

    def ways(self, code, i, end, ctx, done, out):
        """Statements code[i:end]: adds the place of every unsettled way out; (what holds at the end, None: never reached)."""
        while i < end:
            while i < end and (code[i].isspace() or code[i] in ";}"):
                i += 1
            if i >= end:
                break
            j = skip_statement(code, i, end)
            m = KEYWORD.match(code, i)
            if code[i] == "{":
                done = self.ways(code, i + 1, j - 1, ctx, done, out)
            elif m and m.group(1) == "if":
                at = code.index("(", i)
                body = guesthooks.call_args(code, at)[1]
                before = done or self.settled(code[at:body], ctx)
                then = skip_statement(code, body, end)
                a = self.ways(code, body, then, ctx, before, out)
                e = re.compile(r"\s*else\b").match(code, then)
                b = self.ways(code, e.end(), j, ctx, before, out) if e else before
                done = b if a is None else a if b is None else a and b
            elif m and m.group(1) in ("for", "while", "switch"):
                at = code.index("(", i)
                body = guesthooks.call_args(code, at)[1]
                before = done or self.settled(code[at:body], ctx)
                self.ways(code, body, j, ctx, before, out)
                done = before
            else:
                done = done or self.settled(code[i:j], ctx)
                if re.compile(r"return\b").match(code, i):
                    if not done:
                        out.append(i)
                    return None
            if done is None:
                return None
            i = j
        return done

    def of(self, code):
        for m in HOOK.finditer(code):
            end = skip_statement(code, m.end() - 1, len(code))
            out = []
            if self.ways(code, m.end(), end - 1, m.group(2), False, out) is False:
                out.append(end - 1)
            yield m.group(1), code.count("\n", 0, m.start()) + 1, [code.count("\n", 0, x) + 1 for x in out]


def exits(game):
    scan = guesthooks.Scan(ci.ROOT, ci.load() if game == "sa" else ci.load_with_games(game=game), game)
    find, hooks, shown = Exits(scan), 0, 0
    for rel in sorted(scan.index):
        for name, line, places in find.of(scan.stripped(rel)):
            hooks += 1
            if places:
                shown += 1
                print("%s:%d %s  leaves at line %s" % (rel, line, name, ", ".join(map(str, places))))
    print("hookcut: %d functions with a game function's shape, %d with a way out that sets no pc" % (hooks, shown))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--all", action="store_true", help="the safe calls too")
    ap.add_argument("--show", action="store_true", help="with the lines after the call")
    ap.add_argument("--callee", type=lambda s: int(s, 0), metavar="ADDR", help="only about this game function")
    ap.add_argument("--whole", action="store_true", help="judge the places of callWhole; exit 1 when one needs a reason and has none")
    ap.add_argument("--exits", action="store_true", help="hooks that can leave ctx->pc at the function's entry")
    guestdb.add_game_arg(ap)
    a = ap.parse_args()
    bad = 0
    for game in guestdb.pick_games(a.game):
        print("== %s ==" % guestdb.title(game))
        if a.exits:
            exits(game)
            continue
        if a.whole and not guestdb.generated_home(guestdb.ROOT, game):
            print("hookcut: skipped, no generated code of this game here")
            continue
        facts = Callees(game)
        if a.whole:
            bad += judge_whole(game, facts)
            continue
        if a.callee is not None:
            print("0x%X  %s" % (a.callee, facts.text(a.callee)))
            for s, way in sorted(facts.reach(a.callee)[3].items()):
                print("    %s: %s" % (s, way))
            continue
        total = shown = 0
        for c in calls(game):
            total += 1
            leaf = bool(c["addresses"]) and all(facts.cut(x) is False for x in c["addresses"])
            state = c["whole"] if c["whole"] else "nothing after" if not c["after"] and not c["ctx"].startswith("&") else "leaf" if leaf else "deferred" if c["deferred"] else "asks" if c["asks"] else "LOOK"
            if state != "LOOK" and not a.all:
                continue
            shown += 1
            where = " ".join("0x%X" % x for x in c["addresses"][:4]) or "?"
            print("%-13s %s:%d %s  %s(%s)  %s  %s" % (state, c["file"], c["line"], c["in"], c["name"], c["ctx"], where,
                                                       facts.text(c["addresses"][0]) if c["addresses"] and not leaf else ""))
            if a.show:
                for t in [t for t in c["after"].split("\n") if t.strip()][:12]:
                    print("        |" + t[:170])
        print("hookcut: %d calls of game functions, %d listed" % (total, shown))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
