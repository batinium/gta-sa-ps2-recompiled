#!/usr/bin/env python3
"""What the game's own scripts do once per frame: every loop of main.scm and script.img that turns with a WAIT of a frame or so.

    python3 tools/scm_perframe.py [--program NAME] [--code NAME [--range A-B]] [--check]      (the disc image: SA_ISO)

A script written "WAIT 0, do something" did it 30 times a second on the PS2. What adds up there (a counter, a push, a turn, a chance)
runs faster at a higher frame rate unless src/game/sa_timing_scripts_core.h names it. For each program the tool follows the code
(jumps, GOSUBs, switch tables), finds the loops that wait at most FRAME ms per turn and prints in them:
  add     a constant is added to a variable (or it is multiplied) that the same loop does not set anew
  moved   the same for a value that the loop reads from a thing (its place, angle, speed in any direction, health) and gives back to it
  chance  a random number is drawn
  push    a speed, a force or a turn is given to a thing (relative ones: per call; absolute ones are marked "set")
  hurt    health is changed, something is damaged
A share of the way is often taken a line before the one that gives it back ("x = place - aim, x *= 0.01, place -= x"): read around a "moved" line.
"fixed" behind a line: kFixes / kPulls / kPrograms handles it. --code NAME prints that program's commands.
--check: every row of kFixes and kPulls still names an instruction of that kind on this disc, inside a loop. Exit 1 when not.
The disc's data stays in memory: keep what this prints out of the repository.
"""
import argparse
import os
import re
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cleo_opcodes  # noqa: E402  names and operand lists
import sa_disc  # noqa: E402
import toolchain  # noqa: E402
from scm_convert import SPECIAL, TYPE_LEN, parse_header  # noqa: E402

FRAME = 70  # ms: a WAIT up to this long is one or two frames of the PS2
CORE = os.path.join(HERE, "..", "src", "game", "sa_timing_scripts_core.h")
ADDS = {0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F}
MULTIPLIES = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17}
VAR_ADDS = set(range(0x58, 0x68))   # variable += / -= variable
SETS = {0x04, 0x05, 0x06, 0x07} | set(range(0x84, 0x94))
CHANCE = {0x0099: "GENERATE_RANDOM_INT", 0x0208: "RANDOM_FLOAT_IN_RANGE", 0x0209: "RANDOM_INT_IN_RANGE"}
PUSH = {0x07D5: "APPLY_FORCE_TO_CAR", 0x07DA: "ADD_TO_CAR_ROTATION_VELOCITY", 0x05A7: "ADD_TO_OBJECT_VELOCITY",
        0x034D: "ROTATE_OBJECT", 0x034E: "SLIDE_OBJECT"}  # 034D and 034E: scaled for every script (objectOf)
SCALED = {0x034D, 0x034E}
HURT = {0x0224: "set CAR_HEALTH", 0x0223: "set CHAR_HEALTH", 0x0851: "DAMAGE_CHAR", 0x0109: "ADD_SCORE", 0x017B: "ADD_AMMO"}

# what reads a place, an angle or a health -> what gives it back
READS = {0x00A0: {0x00A1}, 0x00AA: {0x00AB, 0x04D9}, 0x01BB: {0x01BC, 0x0815}, 0x0172: {0x0173}, 0x0174: {0x0175}, 0x0176: {0x0177, 0x0453},
         0x0226: {0x0223}, 0x0227: {0x0224}, 0x02E3: {0x04BA},
         0x083D: {0x083C}, 0x059F: {0x0381}, 0x05A6: {0x05A7}, 0x06A2: {0x04BA, 0x07D5}}  # the speed of a person, an object (its turn), a car
GIVES = {0x0851, 0x0109, 0x017B}  # each time anew


class Program:
    def __init__(self, name, data, at, kind):
        self.name, self.data, self.at, self.kind = name, data, at, kind  # `at`: where it lies in its file; offsets count from its start
        h = 2166136261
        for b in data[:64]:
            h = (h ^ b) * 16777619 & 0xFFFFFFFF
        self.hash = h
        self.code, self.bad = {}, []
        self.entries = {0}


def value(data, q):
    """-> (next offset, type, value)"""
    t = data[q]
    if t == 0x0E:
        return q + 2 + data[q + 1], t, data[q + 2:q + 2 + data[q + 1]].decode("latin1")
    if t not in TYPE_LEN:
        raise ValueError("operand type %02X" % t)
    n, raw = TYPE_LEN[t], data[q + 1:q + 1 + TYPE_LEN[t]]
    form = {1: "<i", 2: "<H", 3: "<H", 4: "<b", 5: "<h", 6: "<f", 0x0A: "<H", 0x0B: "<H", 0x10: "<H", 0x11: "<H"}.get(t)
    if form:
        return q + 1 + n, t, struct.unpack(form, raw)[0]
    if t in (7, 8, 0x0C, 0x0D, 0x12, 0x13):  # array: first element, index variable
        return q + 1 + n, t, struct.unpack("<HHBB", raw)
    return q + 1 + n, t, raw.split(b"\0")[0].decode("latin1")


def game_command(data, p, ops):
    """-> (next offset, id, negated, operands) of the command at p"""
    raw = struct.unpack_from("<H", data, p)[0]
    op, q, out = raw & 0x7FFF, p + 2, []
    if op == 0x05B6:
        return q + 128, op, bool(raw & 0x8000), out
    if op in SPECIAL:
        count, tail = SPECIAL[op]
    elif op in ops and ops[op]["cls"] != "Special" and op < 0x0A4A:
        count, tail = len(ops[op]["sig"].replace("*", "")), "*" in ops[op]["sig"]
    else:
        raise ValueError("command %04X" % op)
    for _ in range(count):
        q, t, v = value(data, q)
        out.append((t, v))
    while tail and data[q]:
        q, t, v = value(data, q)
        out.append((t, v))
    return q + (1 if tail else 0), op, bool(raw & 0x8000), out


def walk_code(prog, start, ops):
    """fills prog.code from `start` on: offset -> (next, id, negated, operands, places it can go to in this function, function it calls)"""
    def place(v):
        return -v if v < 0 else v if prog.kind == "main" else None  # a jump into main.scm from elsewhere: not followed

    work = [start]
    while work:
        p = work.pop()
        while p not in prog.code:
            try:
                q, op, neg, args = game_command(prog.data, p, ops)
            except (ValueError, IndexError, struct.error) as e:
                prog.bad.append("%d: %s" % (p, e))
                break
            goes, calls = [q], None
            if op == 0x02:
                goes = [place(args[0][1])]
            elif op in (0x4C, 0x4D):
                goes = [q, place(args[0][1])]
            elif op == 0x50:
                calls = place(args[0][1])
            elif op in (0x4E, 0x51):
                goes = []
            elif op in (0x0871, 0x0872):
                more = struct.unpack_from("<H", prog.data, q)[0] == 0x0872  # the table goes on
                goes = [q] * more + [place(v) for i, (_t, v) in enumerate(args) if i % 2 == 1 and (op == 0x0872 or i >= 3) and v]
            goes = [g for g in goes if g is not None and 0 <= g < len(prog.data)]
            prog.code[p] = (q, op, neg, args, goes, calls)
            if calls is not None:
                prog.entries.add(calls)
                work.append(calls)
            work += [g for g in goes if g != q]
            if q not in goes:
                break
            p = q


def function_of(prog, entry):
    seen, work = set(), [entry]
    while work:
        p = work.pop()
        if p in seen or p not in prog.code:
            continue
        seen.add(p)
        work += prog.code[p][4]
    return seen


def groups(nodes, goes):
    """strongly connected groups (Tarjan, without recursion)"""
    index, low, on, stack, out, n = {}, {}, set(), [], [], 0
    for root in nodes:
        if root in index:
            continue
        work = [(root, iter(goes(root)))]
        index[root] = low[root] = n
        n += 1
        stack.append(root)
        on.add(root)
        while work:
            v, it = work[-1]
            for w in it:
                if w not in nodes:
                    continue
                if w not in index:
                    index[w] = low[w] = n
                    n += 1
                    stack.append(w)
                    on.add(w)
                    work.append((w, iter(goes(w))))
                    break
                if w in on:
                    low[v] = min(low[v], index[w])
            else:
                work.pop()
                if work:
                    low[work[-1][0]] = min(low[work[-1][0]], low[v])
                if low[v] == index[v]:
                    g = set()
                    while True:
                        w = stack.pop()
                        on.discard(w)
                        g.add(w)
                        if w == v:
                            break
                    out.append(g)
    return out


def short_wait(row):
    return row[1] == 0x01 and row[3][0][0] in (1, 4, 5) and row[3][0][1] <= FRAME


def long_wait(row):
    return row[1] == 0x01 and not short_wait(row)


def loops(prog):
    """-> {offset: number of the loop}: commands that run once per frame, called functions included"""
    code = prog.code
    funcs = {e: function_of(prog, e) for e in prog.entries}
    waits = {e: any(short_wait(code[p]) for p in f) for e, f in funcs.items()}
    changed = True
    while changed:
        changed = False
        for e, f in funcs.items():
            if not waits[e] and any(code[p][5] is not None and waits.get(code[p][5]) for p in f):
                waits[e] = changed = True
    each, called, n = {}, [], 0
    for e, f in funcs.items():
        nodes = {p for p in f if not long_wait(code[p])}
        for g in groups(nodes, lambda p: code[p][4]):
            if len(g) < 2 or not any(short_wait(code[p]) or code[p][5] is not None and waits.get(code[p][5]) for p in g):
                continue
            n += 1
            for p in g:
                each[p] = n
                if code[p][5] is not None:
                    called.append((code[p][5], n))
    done = set()
    while called:
        e, n = called.pop()
        if e in done or e not in funcs:
            continue
        done.add(e)
        for p in funcs[e]:
            each.setdefault(p, n)
            if code[p][5] is not None:
                called.append((code[p][5], n))
    return each


def operands_text(args):
    out = []
    for t, v in args:
        if t in (2, 0x0A, 0x10):
            out.append("$%d" % (v // 4))
        elif t in (3, 0x0B, 0x11):
            out.append("@%d" % v)
        elif t in (7, 8, 0x0C, 0x0D, 0x12, 0x13):
            out.append("%s%d[%s%d]" % ("$" if t in (7, 0x0C, 0x12) else "@", v[0] // (4 if t in (7, 0x0C, 0x12) else 1), "$" if v[3] & 0x80 else "@", v[1] // (4 if v[3] & 0x80 else 1)))
        else:
            out.append("%g" % v if t == 6 else repr(v))
    return " ".join(out)


def variable(arg):
    t, v = arg
    return (t in (2, 7, 0x0A, 0x0C), v if not isinstance(v, tuple) else ("array", v[0])) if t in (2, 3, 7, 8) else None


def fixes():
    """(program hash, place) -> kind, of kFixes; (hash, place after) of kPulls; hashes of kPrograms"""
    src = open(CORE, encoding="utf-8").read()
    part = lambda name: re.search(name + r"\[\] = \{(.*?)\n    \};", src, re.S).group(1)  # noqa: E731
    fix = {(int(h, 16), int(a)): (int(o, 16), k) for h, a, o, k in re.findall(r"\{0x([0-9A-F]+)u, (\d+), 0x([0-9A-F]+), (k\w+)(?:, \d+)?\}", part("kFixes"))}
    pulls = {(int(h, 16), int(a)) for h, a in re.findall(r"\{0x([0-9A-F]+)u, (\d+)\}", part("kPulls"))}
    return fix, pulls, {int(h, 16) for h in re.findall(r"\{0x([0-9A-F]+)u, (?:true|false)\}", part("kPrograms"))}


def disc_programs(iso, ops):
    img = sa_disc.IsoImage(iso)
    scm = img.read_file(img.find("DATA/SCRIPT/MAIN.SCM"))
    pack = img.read_file(img.find("DATA/SCRIPT/SCRIPT.IMG"))
    h = parse_header(scm)
    out = []
    ends = sorted(h["mission_offsets"] + [len(scm)])
    for i, at in enumerate(h["mission_offsets"]):
        out.append(Program("m%d" % i, scm[at:ends[ends.index(at) + 1]], at, "mission"))
    count = struct.unpack_from("<I", pack, 4)[0]
    for i in range(count):
        lba, size, _, name = struct.unpack_from("<IHH24s", pack, 8 + 32 * i)
        out.append(Program(name.split(b"\0")[0].decode("latin1").rsplit(".", 1)[0].upper(), pack[lba * 2048:(lba + size) * 2048], 0, "streamed"))
    out.append(Program("MAIN", scm[:h["main_size"]], 0, "main"))
    for p in out:
        walk_code(p, 0, ops)
        while p.kind == "main":  # its threads begin at the places that START_NEW_SCRIPT names
            more = {row[3][0][1] for row in p.code.values() if row[1] == 0x4F} - p.entries
            if not more:
                break
            p.entries |= more
            for m in more:
                walk_code(p, m, ops)
        if p.kind == "mission":
            named = next((row[3][0][1] for _, row in sorted(p.code.items()) if row[1] == 0x03A4), "")
            p.name = "%s %s" % (p.name, named.strip().upper())
    return out


COMPARES = {0x18: ">", 0x19: ">", 0x28: ">=", 0x29: ">=", 0x38: "==", 0x39: "=="}  # variable and constant
SWAPPED = {0x1A: ">", 0x1B: ">", 0x2A: ">=", 0x2B: ">="}                         # constant and variable


class Turns:
    """Can a command run in turn after turn of its loop? Follows the code from the command back to it with the values of the few
    variables that decide whether it is reached (a stage counter, a flag, a clock that is set to 0)."""
    AGAIN, STATES = 3, 4000

    def __init__(self, prog, ops):
        self.prog, self.ops = prog, ops
        self.each = loops(prog)
        self.funcs = {e: function_of(prog, e) for e in prog.entries}
        self.callers = {}
        for p, row in prog.code.items():
            if row[5] is not None:
                self.callers.setdefault(row[5], set()).add(p)
        self.home = {}
        for e, f in self.funcs.items():
            for p in f:
                self.home.setdefault(p, set()).add(e)
        self.sets = {p: self.changes(row) for p, row in prog.code.items()}
        self.tests = {p: self.test(p) for p, row in prog.code.items() if row[1] in (0x4C, 0x4D)}
        self.written, self.ways = {}, None
        for e in prog.entries:
            self.touched(e, set())

    def changes(self, row):
        """the variables a command writes: {variable: new constant or None}"""
        _q, op, _neg, args, _g, _c = row
        if op in SETS and args:
            v = variable(args[0])
            return {v: args[1][1] if op in (4, 5, 6, 7) and len(args) > 1 and args[1][0] in (1, 4, 5, 6) else None} if v else {}
        if op in ADDS | MULTIPLIES | VAR_ADDS and args:
            return {variable(args[0]): None}
        sig = self.ops[op]["sig"] if op in self.ops else ""
        return {variable(a): None for i, a in enumerate(args) if i < len(sig) and sig[i] in "IFNCVJwg" and variable(a)}

    def touched(self, entry, busy):
        """every variable a called function changes"""
        if entry in self.written or entry in busy:
            return self.written.get(entry, set())
        busy.add(entry)
        out = set()
        for p in self.funcs[entry]:
            out |= set(self.sets[p])
            if self.prog.code[p][5] is not None:
                out |= self.touched(self.prog.code[p][5], busy)
        self.written[entry] = out
        return out

    def test(self, p):
        """the conditions a jump at p asks: (all of them needed?, [(variable, compare, constant, negated)])"""
        out, need = [], True
        q = getattr(self, "before", None)
        if q is None:
            q = self.before = {row[0]: at for at, row in self.prog.code.items()}
        at = q.get(p)
        for _ in range(9):
            if at is None:
                return True, [None]
            _n, op, neg, args, _g, _c = self.prog.code[at]
            if op == 0xD6:
                need = args[0][1] < 20
                break
            row = None
            if len(args) == 2:
                if op in COMPARES and args[1][0] in (1, 4, 5):
                    row = (variable(args[0]), COMPARES[op], args[1][1], neg)
                elif op in SWAPPED and args[0][0] in (1, 4, 5):
                    row = (variable(args[1]), "<" if SWAPPED[op] == ">" else "<=", args[0][1], neg)
            out.append(row if row and row[0] else None)
            at = q.get(at)
        return need, out

    def verdict(self, p, env):
        """True / False / None (not known) of the conditions of the jump at p"""
        need, rows = self.tests[p]
        known = []
        for row in rows:
            if row is None or env.get(row[0]) is None:
                known.append(None)
                continue
            v, how, c, neg = env[row[0]], row[1], row[2], row[3]
            known.append({">": v > c, ">=": v >= c, "==": v == c, "<": v < c, "<=": v <= c}[how] != neg)
        if need:
            return False if False in known else None if None in known else True
        return True if True in known else None if None in known else False

    def cases(self, p, env):
        """a switch: [(its variable, value or None, place)], only the one that fits when the value is known"""
        row = self.prog.code[p]
        name, args, more = variable(row[3][0]), list(row[3][4:]), row[0]
        while more in self.prog.code and self.prog.code[more][1] == 0x0872:
            args += self.prog.code[more][3]
            more = self.prog.code[more][0]
        count = row[3][1][1]
        out = [(name, args[i][1], self.place(args[i + 1][1])) for i in range(0, len(args) - 1, 2)][:count]
        other = self.place(row[3][3][1])  # the default's place, or the end of the switch
        now = env.get(name)
        if now is not None:
            return [c for c in out if c[1] == now] or [(name, None, other)]
        return (out if name in env else [(name, None, c[2]) for c in out]) + [(name, None, other)]

    def place(self, v):
        return -v if v < 0 else v

    def onward(self, p):
        """where the code goes from p, calls and returns included"""
        row = self.prog.code[p]
        if row[5] is not None:
            return [row[5]] if row[5] in self.prog.code else [row[0]]
        if row[1] == 0x51:
            return [self.prog.code[c][0] for e in self.home.get(p, ()) for c in self.callers.get(e, ())]
        return row[4]

    def deciding(self, target):
        """variables of the tests that decide, within one turn, whether the command is reached; the closest first"""
        if self.ways is None:
            self.ways = {}
            for p in self.each:
                for g in self.onward(p):
                    if g in self.each:
                        self.ways.setdefault(g, []).append(p)
        near, layer, order = {target}, [target], []
        while layer:
            nxt = []
            for p in layer:
                for w in self.ways.get(p, ()):
                    if w not in near and self.prog.code[w][1] != 0x01:
                        near.add(w)
                        nxt.append(w)
                        if w in self.tests or self.prog.code[w][1] == 0x0871:
                            order.append(w)
            layer = nxt
        out = []
        for w in order:
            if self.prog.code[w][1] == 0x0871:
                out.append(variable(self.prog.code[w][3][0]))
            elif sum(g in near for g in self.prog.code[w][4]) == 1:
                out += [row[0] for row in self.tests[w][1] if row and row[0] not in out]
        return [v for v in dict.fromkeys(out) if v][:5]

    def fresh(self, target, own):
        """the places that set the variable anew on every way to the command within its turn; None: some way brings an old value"""
        seen, work, out = {target}, [target], []
        self.deciding(target)
        while work:
            for w in self.ways.get(work.pop(), ()):
                if w == target or short_wait(self.prog.code[w]):
                    return None
                if w in seen:
                    continue
                seen.add(w)
                if own in self.sets[w] and self.prog.code[w][1] not in ADDS | MULTIPLIES | VAR_ADDS:
                    out.append(w)
                else:
                    work.append(w)
        return out

    def moved(self, target, own, sets):
        """(place that reads the value from a thing, place that gives it back) or None"""
        code = self.prog.code
        for w in sets:
            row, by = code[w], w
            if row[1] in SETS and len(row[3]) > 1 and variable(row[3][1]):  # a copy of a variable that was read just before
                copied, at = variable(row[3][1]), sorted(p for p in code if w - 600 < p < w)
                by = next((p for p in reversed(at) if copied in self.sets[p]), w)
                row = code[by]
            if row[1] in READS and row[3]:
                near = [p for p in code if target < p < target + 5000 and code[p][1] in READS[row[1]] and code[p][3][0] == row[3][0]]
                if near:
                    return by, min(near)
        return None

    def repeats(self, target, own):
        """True: the command can run in AGAIN turns in a row. own: a variable that must not be set anew in between (or None)"""
        if own and self.around(target, own, [own]) is False:  # its own value already says no
            return False
        names = self.deciding(target)
        if own and own not in names:
            names.append(own)
        return self.around(target, own, names)

    def around(self, target, own, names):
        start = (target, tuple([None] * len(names)), 0, 0, ())
        seen, work = {start}, [start]
        code = self.prog.code
        while work:
            p, values, waits, turns, stack = work.pop()
            row = code.get(p)
            if row is None:
                continue
            if p == target and (waits or turns == 0 and values.count(None) == len(names) and not stack and not waits):
                if waits:
                    turns += 1
                    if turns >= self.AGAIN:
                        return True
                    waits = 0
            env = dict(zip(names, values))
            if long_wait(row):
                continue
            if short_wait(row):
                waits += 1
                if waits > 2:
                    continue
            dead = False
            for v, c in self.sets[p].items():
                if v not in env:
                    continue
                if row[1] in ADDS and v == variable(row[3][0]):
                    step = row[3][1][1]
                    if env[v] is not None and isinstance(step, (int, float)):
                        env[v] += step if row[1] <= 0x0B else -step
                        if abs(env[v]) > 60:
                            env[v] = None  # a counter of an inner loop: too many values to follow
                elif v == own and p != target and row[1] not in MULTIPLIES | VAR_ADDS:
                    dead = True
                else:
                    env[v] = c
            if dead:
                continue
            nexts = []
            if row[5] is not None:
                if len(stack) < 5 and row[5] in code:
                    nexts = [(row[5], env, stack + (row[0],))]
                else:
                    for v in self.written.get(row[5], ()):
                        if v in env:
                            env[v] = None
                    nexts = [(row[0], env, stack)]
            elif row[1] == 0x51:
                if stack:
                    nexts = [(stack[-1], env, stack[:-1])]
                else:
                    nexts = [(code[c][0], env, ()) for e in self.home.get(p, ()) for c in self.callers.get(e, ())]
            elif row[1] == 0x0871:
                nexts = [(g, env if v is None else {**env, name: v}, stack) for name, v, g in self.cases(p, env)]
            elif p in self.tests:
                is_true = self.verdict(p, env)
                yes, no = (row[4][0], row[4][-1]) if row[1] == 0x4D else (row[4][-1], row[4][0])
                need, rows = self.tests[p]
                if is_true is not False:
                    e = dict(env)
                    if need or len(rows) == 1:
                        for r in rows:
                            if r and r[1] == "==" and not r[3]:
                                e[r[0]] = r[2]
                    nexts.append((yes, e, stack))
                if is_true is not True:
                    e = dict(env)
                    if len(rows) == 1 and rows[0] and rows[0][1] == "==" and rows[0][3]:
                        e[rows[0][0]] = rows[0][2]
                    nexts.append((no, e, stack))
            else:
                nexts = [(g, env, stack) for g in row[4]]
            for g, e, st in nexts:
                state = (g, tuple(e.get(n) for n in names), waits, turns, st)
                if g in self.each and state not in seen:
                    seen.add(state)
                    work.append(state)
            if len(seen) > self.STATES:
                return None  # too many ways: a person has to look
        return False


def program_rows(prog, ops, fix, pulls, whole):
    """the rows of one program: (place, group, what, operands, loop, fixed)"""
    turns = Turns(prog, ops)
    rows = []
    for p in sorted(turns.each):
        q, op, neg, args, _g, _c = prog.code[p]
        kind = what = own = None
        if op in ADDS | MULTIPLIES | VAR_ADDS and args:
            kind, what, own = "add", ops[op]["name"], variable(args[0])
        elif op in CHANCE:
            kind, what = "chance", CHANCE[op]
        elif op in PUSH:
            kind, what = "push", PUSH[op]
        elif op in HURT and (op in GIVES or variable(args[1])):  # a health of a fixed number is no matter how often it is set
            kind, what = "hurt", HURT[op]
        if kind == "add" and own and (at := turns.fresh(p, own)) is not None:
            moved = turns.moved(p, own, at)  # it adds up all the same when it is read from a thing and given back to it
            if moved:
                done = (prog.hash, p) in fix or prog.hash in whole
                rows.append((p, "moved", what, operands_text(args), turns.each[p], "fixed" if done else "", "read at %d, given back at %d" % moved))
            continue
        if kind and (again := turns.repeats(p, own)) is not False:
            done = (prog.hash, p) in fix or (prog.hash, q) in pulls or (prog.hash, 0) in pulls and op == 0x07D5 or prog.hash in whole or op in SCALED
            rows.append((p, kind, what, operands_text(args), turns.each[p], "fixed" if done else "", "" if again else "?"))
    return rows


def job_rows(job):
    prog, ops, tables = job
    return prog, [] if prog.hash in tables[2] else program_rows(prog, ops, *tables)


def check(progs, fix, pulls):
    """rows of the header that fit nothing on this disc"""
    by, wrong, seen = {p.hash: p for p in progs}, [], 0
    for (h, at), (op, _kind) in fix.items():
        p = by.get(h)
        ok = p and at in p.code and p.code[at][1] == op
        seen += bool(ok)
        if not ok:
            wrong.append("kFixes 0x%08X %d: no command %02X there" % (h, at, op))
    for h, after in pulls:
        p = by.get(h)
        ok = p and any(row[1] == 0x07D5 and (after == 0 or row[0] == after) for row in p.code.values())
        seen += bool(ok)
        if not ok:
            wrong.append("kPulls 0x%08X %d: no push before it" % (h, after))
    return seen, wrong


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    for name, text in (("--program", "only programs whose name has this in it"), ("--code", "print the commands of this program (* = once per frame)")):
        ap.add_argument(name, metavar="NAME", help=text)
    ap.add_argument("--range", default="0-999999999", help="--code: places A-B")
    ap.add_argument("--check", action="store_true", help="the table against the disc")
    a = ap.parse_args()
    iso = os.environ.get("SA_ISO") or toolchain.find_iso(None)
    if not iso:
        print("INCOMPLETE: no disc image (SA_ISO)")
        return 3
    ops, _ = cleo_opcodes.build_ops(None, None)
    progs = disc_programs(iso, ops)
    fix, pulls, whole = fixes()
    if a.code:
        lo, hi = (int(x) for x in a.range.split("-"))
        for p in progs:
            if a.code.upper() not in p.name.split():
                continue
            each = loops(p)
            for at in sorted(p.code):
                if lo <= at <= hi:
                    _q, op, neg, args, goes, _c = p.code[at]
                    print("%s%6d %04X %s%s %s" % ("*" if at in each else " ", at, op, "NOT " if neg else "", ops[op]["name"] if op in ops else "?", operands_text(args)))
        return 0
    if a.check:
        seen, wrong = check(progs, fix, pulls)
        print("\n".join(wrong + ["scm_perframe: %d of %d rows found on the disc" % (seen, len(fix) + len(pulls))]))
        return 1 if wrong else 0
    chosen = [p for p in progs if p.code and (not a.program or a.program.upper() in p.name)]
    with ProcessPoolExecutor(3) as pool:
        for p, rows in pool.map(job_rows, [(p, ops, (fix, pulls, whole)) for p in chosen]):
            print("== %s 0x%08X, %d commands%s%s" % (p.name, p.hash, len(p.code), ", runs as a whole at 30" if p.hash in whole else "",
                                                     ", not decoded: " + "; ".join(p.bad[:3]) if p.bad else ""), flush=True)
            for at, kind, what, args, loop, done, note in rows:
                print("  %6d %-6s %-28s %-34s loop %-3d %s %s" % (at, kind, what, args, loop, done, note))
    return 0


if __name__ == "__main__":
    sys.exit(main())
