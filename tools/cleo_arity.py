#!/usr/bin/env python3
"""Operand table of the game's script commands, read from the user's ELF (SLUS_209.46 v1.03).

    python3 -I tools/cleo_arity.py ELF OUT.txt [--check]

For every command id 0x0000-0x0A49 the command's handler is run in a small MIPS interpreter (the group function of the
script engine, with $a1 = id) until it returns. The routines that read operands are not run but recorded:
CollectParameters(n) = n values (the peek at the next value, 0x1F7AA0, reads nothing), StoreParameters(n) = n output variables, GetPointerToScriptVariable = one variable
(read and written), ReadTextLabel = one text operand. Values taken from the collected parameters are followed to the
pool lookups (ped / vehicle / object handles) and to the model table (model ids). A handler that reads the script's
instruction pointer itself (lists of values, jumps) is marked `special`.

Output, one line per handled command:  ID KINDS [cond] [special] [unhandled]
  KINDS: one letter per operand in order (the letters of src/game/sa_cleo_opcodes.inc: n value, c ped, v vehicle,
  j object, m model, s text, N output variable, w variable read and written, - none)
The file holds operand kinds only (facts about the command interface), no code; keep it outside the repository. The
game does the same analysis itself when CLEO scripts first start (src/game/sa_cleo_arity.cpp); this tool is for
tools/cleo_survey.py --arity and for checking the hand-written table.
--check compares the result with the hand-written table and prints differences.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import elfio  # noqa: E402  the ELF's segments

GP = 0x0066B0F0
GROUPS = [0x1FAF00, 0x1FC470, 0x1FE500, 0x317060, 0x318910, 0x30BEA0, 0x30D2F0, 0x30DE40, 0x3101B0, 0x313390, 0x32FE20,
          0x3310A0, 0x3A61F0, 0x3A7EA0, 0x3B8A20, 0x3BB520, 0x49AA20, 0x49D730, 0x4D0F90, 0x4D4380, 0x501690, 0x504430,
          0x5237E0, 0x525710, 0x527460, 0x599D80, 0x59BDF0]
FN_COLLECT, FN_STORE, FN_VARPTR, FN_TEXT, FN_COND, FN_NEXT = 0x1F77D0, 0x1F7D20, 0x1F8300, 0x1F7200, 0x3077F0, 0x1F7AA0
FN_PED, FN_VEH, FN_OBJ = 0x1FFBB0, 0x1FFB70, 0x1FFB30
PARAMS = 0x6FDFB0
MODELINFO = 0x7A8780
SCRIPT = 0x0C000000   # the fake CRunningScript
VARPTR = 0x0C100000   # what the fake GetPointerToScriptVariable returns
ENTITY = 0x0C200000   # what the fake pool lookups return
STACK = 0x0C800000
RET_SENTINEL = 0x0BADC0DE
M64 = (1 << 64) - 1


class Stop(Exception):
    pass


def sx32(v):
    v &= 0xFFFFFFFF
    return v - (1 << 32) if v & 0x80000000 else v


def sx16(v):
    return v - 0x10000 if v & 0x8000 else v


class Cpu:
    def __init__(self, segs):
        self.segs = segs
        self.mem = {}

    def rd8(self, a):
        a &= 0xFFFFFFFF
        if a in self.mem:
            return self.mem[a]
        for base, blob in self.segs:
            if base <= a < base + len(blob):
                return blob[a - base]
        return 0

    def rd(self, a, n):
        return int.from_bytes(bytes(self.rd8(a + i) for i in range(n)), "little")

    def wr(self, a, v, n):
        for i in range(n):
            self.mem[(a + i) & 0xFFFFFFFF] = (v >> (8 * i)) & 0xFF

    def run_handler(self, fn, op_id):
        self.mem = {}
        self.r = [0] * 32
        self.t = [None] * 32  # taint: index of the collected parameter a register holds (or ('m', k))
        self.hi = self.lo = 0
        self.r[28] = GP
        self.r[29] = STACK
        self.r[4] = SCRIPT
        self.r[5] = op_id
        self.r[31] = RET_SENTINEL
        self.events = []
        self.special = False
        self.cond = False
        self.nparams = 0
        self.steps = 0
        self.limit = 2000000
        self.depth = 0
        self.exec(fn)  # the group function itself: no per-call cut-off
        return self.r[2] & 0xFF

    # ---- calls ----
    def call(self, target):
        a0, a1 = self.r[4] & 0xFFFFFFFF, self.r[5] & 0xFFFFFFFF
        if target == FN_COLLECT:
            n = a1 if a1 < 40 else 0
            for k in range(n):
                self.events.append(["n", self.nparams + k])
            self.nparams += n
            self.ret(0)
            return
        if target == FN_NEXT:  # peeks at the next value (the instruction pointer is put back): not an operand of its own
            self.ret(0)
            return
        if target == FN_STORE:
            n = a1 if a1 < 40 else 0
            self.events += [["N", None] for _ in range(n)]
            self.ret(0)
            return
        if target == FN_VARPTR:
            self.events.append(["w", None])
            self.ret(VARPTR)
            return
        if target == FN_TEXT:
            self.events.append(["s", None])
            self.ret(0)
            return
        if target == FN_COND:
            self.cond = True
            self.ret(0)
            return
        if target in (FN_PED, FN_VEH, FN_OBJ):
            k = self.t[5]
            if isinstance(k, int):
                for e in self.events:
                    if e[0] == "n" and e[1] == k:
                        e[0] = {FN_PED: "c", FN_VEH: "v", FN_OBJ: "j"}[target]
            self.ret(ENTITY)
            return
        if self.depth >= 8:
            self.ret(0)
            return
        self.depth += 1
        saved_ra, saved_sp = self.r[31], self.r[29]
        self.r[31] = RET_SENTINEL
        saved_limit = self.limit
        self.limit = min(self.limit, self.steps + 20000)  # a callee that loops (pool searches over empty memory) is cut off
        try:
            self.exec(target)
        except Stop:
            if self.steps >= 2000000:
                raise
            self.ret(ENTITY)  # cut off: pretend it found something (the handler then takes its usual path)
        finally:
            self.depth -= 1
            self.limit = saved_limit
            self.r[31] = saved_ra
            self.r[29] = saved_sp

    def ret(self, v):
        self.r[2] = v
        self.t[2] = None

    # ---- the interpreter ----
    def setr(self, i, v, taint=None):
        if i:
            self.r[i] = v & M64
            self.t[i] = taint

    def exec(self, pc):
        while True:
            if pc == RET_SENTINEL:
                return
            self.steps += 1
            if self.steps > self.limit:
                raise Stop("too many steps")
            act = self.step(pc)
            if act is None:
                pc += 4
                continue
            kind = act[0]
            if kind == "branch":
                _, taken, tgt, likely = act
                if taken:
                    self.step(pc + 4)
                    pc = tgt
                else:
                    pc = pc + 8 if likely else pc + 4
                continue
            self.step(pc + 4)  # delay slot
            if kind == "jump":
                if act[1] == RET_SENTINEL:
                    return
                pc = act[1]
                continue
            # call
            _, tgt, link = act
            back = pc + 8
            self.r[link] = back
            self.call(tgt)
            if link == 31:
                self.r[31] = back
            pc = back

    def step(self, pc):
        r = self.r
        w = self.rd(pc, 4)
        npc = pc + 4
        op = w >> 26
        rs, rt, rd_, sa, fn = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
        imm = w & 0xFFFF
        simm = sx16(imm)
        br = None  # (taken, target, likely)
        jump = None
        ts, tt = self.t[rs], self.t[rt]
        if op == 0:
            if fn == 0: self.setr(rd_, sx32(r[rt] << sa), tt)
            elif fn == 2: self.setr(rd_, sx32((r[rt] & 0xFFFFFFFF) >> sa))
            elif fn == 3: self.setr(rd_, sx32(sx32(r[rt]) >> sa))
            elif fn == 4: self.setr(rd_, sx32(r[rt] << (r[rs] & 31)))
            elif fn == 6: self.setr(rd_, sx32((r[rt] & 0xFFFFFFFF) >> (r[rs] & 31)))
            elif fn == 7: self.setr(rd_, sx32(sx32(r[rt]) >> (r[rs] & 31)))
            elif fn == 8: jump = r[rs] & 0xFFFFFFFF
            elif fn == 9:
                jump = ("call", r[rs] & 0xFFFFFFFF, rd_)
            elif fn == 10:
                if r[rt] == 0: self.setr(rd_, r[rs], ts)
            elif fn == 11:
                if r[rt] != 0: self.setr(rd_, r[rs], ts)
            elif fn in (12, 13):
                raise Stop("syscall")
            elif fn == 16: self.setr(rd_, self.hi)
            elif fn == 18: self.setr(rd_, self.lo)
            elif fn == 17: self.hi = r[rs]
            elif fn == 19: self.lo = r[rs]
            elif fn in (24, 25):
                a, b = (sx32(r[rs]), sx32(r[rt])) if fn == 24 else (r[rs] & 0xFFFFFFFF, r[rt] & 0xFFFFFFFF)
                p = a * b
                self.lo, self.hi = sx32(p) & M64, sx32(p >> 32) & M64
                if rd_: self.setr(rd_, self.lo)
            elif fn in (26, 27):
                a, b = (sx32(r[rs]), sx32(r[rt])) if fn == 26 else (r[rs] & 0xFFFFFFFF, r[rt] & 0xFFFFFFFF)
                if b:
                    q = int(a / b)
                    self.lo, self.hi = sx32(q) & M64, sx32(a - q * b) & M64
            elif fn in (32, 33): self.setr(rd_, sx32(r[rs] + r[rt]), ts if ts is not None else tt)
            elif fn in (34, 35): self.setr(rd_, sx32(r[rs] - r[rt]), ts)
            elif fn == 36: self.setr(rd_, r[rs] & r[rt])
            elif fn == 37: self.setr(rd_, r[rs] | r[rt], ts if ts is not None else tt)
            elif fn == 38: self.setr(rd_, r[rs] ^ r[rt])
            elif fn == 39: self.setr(rd_, ~(r[rs] | r[rt]))
            elif fn == 42: self.setr(rd_, int(sx32(r[rs]) < sx32(r[rt])))
            elif fn == 43: self.setr(rd_, int((r[rs] & 0xFFFFFFFF) < (r[rt] & 0xFFFFFFFF)))
            elif fn in (44, 45): self.setr(rd_, r[rs] + r[rt], ts if ts is not None else tt)
            elif fn in (46, 47): self.setr(rd_, r[rs] - r[rt], ts)
            elif fn == 56: self.setr(rd_, r[rt] << sa, tt)
            elif fn == 58: self.setr(rd_, (r[rt] & M64) >> sa)
            elif fn == 59: self.setr(rd_, (sx64(r[rt]) >> sa))
            elif fn == 60: self.setr(rd_, r[rt] << (sa + 32))
            elif fn == 62: self.setr(rd_, (r[rt] & M64) >> (sa + 32))
            elif fn == 63: self.setr(rd_, sx64(r[rt]) >> (sa + 32))
            elif fn in (20, 22, 23):
                s_ = r[rs] & 63
                self.setr(rd_, r[rt] << s_ if fn == 20 else ((r[rt] & M64) >> s_ if fn == 22 else sx64(r[rt]) >> s_))
            # others (sync, mfsa, traps): nothing
        elif op == 1:
            v = sx64(r[rs])
            cond = {0: v < 0, 1: v >= 0, 2: v < 0, 3: v >= 0, 16: v < 0, 17: v >= 0, 18: v < 0, 19: v >= 0}.get(rt)
            if cond is not None:
                br = (cond, npc + (simm << 2), rt in (2, 3, 18, 19))
        elif op in (2, 3):
            tgt = (pc & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
            jump = ("call", tgt, 31) if op == 3 else tgt
        elif op in (4, 5, 20, 21):
            eq = (r[rs] & M64) == (r[rt] & M64)
            br = (eq if op in (4, 20) else not eq, npc + (simm << 2), op >= 20)
        elif op in (6, 7, 22, 23):
            v = sx64(r[rs])
            br = ((v <= 0) if op in (6, 22) else (v > 0), npc + (simm << 2), op >= 22)
        elif op in (8, 9): self.setr(rt, sx32(r[rs] + simm), ts)
        elif op in (24, 25): self.setr(rt, r[rs] + simm, ts)
        elif op == 10: self.setr(rt, int(sx32(r[rs]) < simm))
        elif op == 11: self.setr(rt, int((r[rs] & M64) < (simm & M64)))
        elif op == 12: self.setr(rt, r[rs] & imm)
        elif op == 13: self.setr(rt, r[rs] | imm, ts)
        elif op == 14: self.setr(rt, r[rs] ^ imm)
        elif op == 15: self.setr(rt, sx32(imm << 16))
        elif op == 28 and fn == 0x29 and sa == 0x12:  # MMI por (a 128-bit move)
            self.setr(rd_, r[rs] | r[rt], ts if ts is not None else tt)
        elif op == 17:  # COP1: bc1f / bc1t (condition false), the rest ignored
            if rs == 8:
                br = ((rt & 1) == 0, npc + (simm << 2), bool(rt & 2))
        elif op == 18:  # COP2 (VU0 macro): bc2 branches never taken
            if rs == 8:
                br = (False, npc + (simm << 2), bool(rt & 2))
        elif op in (32, 33, 35, 36, 37, 39, 55, 30, 34, 38, 26, 27):
            addr = (r[rs] + simm) & 0xFFFFFFFF
            if addr in (SCRIPT + 0x14, SCRIPT + 0x10) and op in (35, 39):
                self.special = True
            n = {32: 1, 36: 1, 33: 2, 37: 2, 35: 4, 39: 4, 55: 8, 30: 8, 34: 4, 38: 4, 26: 8, 27: 8}[op]
            v = self.rd(addr, n) if op not in (34, 38, 26, 27) else 0
            if op == 32: v = v - 256 if v & 0x80 else v
            elif op == 33: v = sx16(v)
            elif op == 35: v = sx32(v)
            taint = None
            if PARAMS <= addr < PARAMS + 0x80 and op in (35, 39) and (addr - PARAMS) % 4 == 0:
                taint = (addr - PARAMS) // 4
            elif ts is not None and isinstance(ts, int) and addr == MODELINFO:  # ms_modelInfoPtrs[param] (the value is 0 here)
                for e in self.events:
                    if e[0] == "n" and e[1] == ts:
                        e[0] = "m"
            self.setr(rt, v, taint)
        elif op in (40, 41, 43, 63, 31, 42, 46, 44, 45):
            addr = (r[rs] + simm) & 0xFFFFFFFF
            n = {40: 1, 41: 2, 43: 4, 63: 8, 31: 8}.get(op)
            if n:
                self.wr(addr, r[rt] & ((1 << (8 * n)) - 1), n)
        if jump is not None:
            if isinstance(jump, tuple):
                return ("call", jump[1], jump[2])
            return ("jump", jump)
        if br is not None:
            return ("branch", br[0], br[1], br[2])
        return None


def sx64(v):
    v &= M64
    return v - (1 << 64) if v & (1 << 63) else v


def analyse(segs, ids):
    cpu = Cpu(segs)
    out = {}
    for op_id in ids:
        g = op_id // 100
        if g >= len(GROUPS):
            continue
        try:
            ret = cpu.run_handler(GROUPS[g], op_id)
            err = None
        except Stop as e:
            ret, err = 0, str(e)
        except Exception as e:  # noqa: BLE001
            ret, err = 0, "error " + type(e).__name__
        kinds = "".join(e[0] for e in cpu.events)
        unhandled = ret == 0xFF and not cpu.events
        out[op_id] = {"kinds": kinds, "cond": cpu.cond, "special": cpu.special, "unhandled": unhandled, "err": err}
    return out


def table_from_inc(path):
    rx = re.compile(r'^\s*CLEO_OP\(0x([0-9A-Fa-f]{4}),\s*"([^"]*)",\s*"([^"]*)",\s*(\w+)\)')
    t = {}
    for line in open(path, encoding="utf-8"):
        m = rx.match(line)
        if m:
            t[int(m.group(1), 16)] = (m.group(2), m.group(3), m.group(4))
    return t


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    segs = elfio.elf_segments(sys.argv[1], zero_bss=True)
    res = analyse(segs, range(0, 0x0A4A))
    with open(sys.argv[2], "w") as f:
        f.write("# operand kinds of the game's script commands (tools/cleo_arity.py); id kinds [flags]\n")
        for i, r in sorted(res.items()):
            if r["unhandled"]:
                continue
            flags = [x for x in ("cond", "special") if r[x]] + (["error"] if r["err"] else [])
            f.write("%04X %s%s\n" % (i, r["kinds"] or "-", (" " + " ".join(flags)) if flags else ""))
    handled = sum(1 for r in res.values() if not r["unhandled"])
    print("%d commands handled, %d special, %d errors" % (handled, sum(r["special"] for r in res.values()),
                                                           sum(1 for r in res.values() if r["err"])))
    if "--check" in sys.argv:
        inc = table_from_inc(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "game", "sa_cleo_opcodes.inc"))
        bad = 0
        for i, (name, sig, cls) in sorted(inc.items()):
            if i > 0x0A49 or cls != "Game":
                continue
            r = res.get(i)
            got = r["kinds"] if r else "?"
            if len(got) != len(sig):
                bad += 1
                print("%04X %-40s table %-10s elf %s%s" % (i, name, sig, got, " special" if r and r["special"] else ""))
        print("%d arity differences" % bad)


if __name__ == "__main__":
    main()
