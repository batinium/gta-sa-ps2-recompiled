// [sa] The operand list of every script command of the game, worked out from the game's own code at start-up (the
// same method as tools/cleo_arity.py): each command's handler is run in a small MIPS interpreter over the loaded program
// (group function, $a1 = command id) until it returns. The routines that read operands are not run but counted:
// CollectParameters(n) = n values (the peek at the next value, 0x1F7AA0, reads nothing), StoreParameters(n) = n outputs, GetPointerToScriptVariable = a variable that is read
// and written, ReadTextLabel = a text operand. Values taken from the collected parameters are followed into the pool
// lookups (ped / vehicle / object handles) and the model table (model ids). Handlers that read the instruction pointer
// themselves (lists of values, jumps) are marked special. Nothing is written to game memory: stores go to a private map.
// Addresses: SLUS_209.46 v1.03.
#include "game/sa_cleo_arity.h"

#include "game/sa_addr.h" // the game code addresses the interpreter runs
#include "game/sa_wideids.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace gtasa::cleo
{
    namespace
    {
        using ::gtasa::addr::kGp;
        // kGroups (the 27 command handler groups), kNext, kCollect, kStore, kVarPtr, kText, kCond, kPed / kVeh / kObj,
        // kParams: the ORIGINAL addresses of the game code the interpreter runs (src/game/sa_addr.h)
        using namespace ::gtasa::addr::byfile::cleo_arity;
        constexpr uint32_t
                                   // [sa] GATEFIX B5 (checked: NOT stale): the interpreter runs the game's own code as loaded from the ELF (live peek: 0x2CF9C8 = lui 0x7B),
                                   // which still addresses the ORIGINAL table; tools/relocate_tables.py rewrites only the generated C++. Do not use wideids::kModelInfoPtrs here.
                                   kModelInfo = ::gtasa::wideids::kOriginalModelInfoPtrs;
        constexpr uint32_t kScript = 0x1C000000, kVarPtrRet = 0x1C100000, kEntity = 0x1C200000, kStack = 0x1C800000, // [sa] above 256 MB of guest RAM (were 0x0C..., inside it), below 512 MB (survive a & 0x1FFFFFFF)
                                   kSentinel = 0x0BADC0DE;
        constexpr uint32_t kRamSize = PS2_RAM_SIZE; // [sa] the guest RAM size of this build (32 to 256 MB)
        static_assert(kRamSize <= kScript, "the interpreter's fake addresses must lie above guest RAM");

        struct Stop
        {
        };

        int64_t sx32(uint64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v)); }
        int64_t sx16(uint32_t v) { return static_cast<int16_t>(static_cast<uint16_t>(v)); }

        struct Event
        {
            char kind;
            int param; // index of a collected parameter (-1: none)
        };

        struct Cpu
        {
            const uint8_t *ram;
            std::unordered_map<uint32_t, uint8_t> mem;
            uint64_t r[32] = {}, hi = 0, lo = 0;
            int t[32]; // taint: the index of the collected parameter a register holds, -1 none
            std::vector<Event> ev;
            bool special = false, cond = false;
            bool nullPools = false, nullDeref = false; // second pass: pool lookups answer null; did the handler use it
            int nparams = 0, depth = 0;
            uint64_t steps = 0, limit = 0;

            uint8_t rd8(uint32_t a)
            {
                auto it = mem.find(a);
                if (it != mem.end())
                    return it->second;
                return a < kRamSize ? ram[a] : 0;
            }
            uint64_t rd(uint32_t a, int n)
            {
                uint64_t v = 0;
                for (int i = 0; i < n; ++i)
                    v |= static_cast<uint64_t>(rd8(a + i)) << (8 * i);
                return v;
            }
            void wr(uint32_t a, uint64_t v, int n)
            {
                for (int i = 0; i < n; ++i)
                    mem[a + i] = static_cast<uint8_t>(v >> (8 * i));
            }
            void set(int i, uint64_t v, int taint = -1)
            {
                if (i)
                {
                    r[i] = v;
                    t[i] = taint;
                }
            }
            void ret(uint32_t v)
            {
                r[2] = v;
                t[2] = -1;
            }

            void call(uint32_t target)
            {
                const uint32_t a1 = static_cast<uint32_t>(r[5]);
                switch (target)
                {
                case kCollect:
                {
                    const int n = a1 < 40 ? static_cast<int>(a1) : 0;
                    for (int k = 0; k < n; ++k)
                        ev.push_back({'n', nparams + k});
                    nparams += n;
                    return ret(0);
                }
                case kNext: // a peek at the next value: the instruction pointer is put back, so no operand of its own
                    return ret(0);
                case kStore:
                    for (uint32_t k = 0; k < (a1 < 40 ? a1 : 0); ++k)
                        ev.push_back({'N', -1});
                    return ret(0);
                case kVarPtr:
                    ev.push_back({'w', -1});
                    return ret(kVarPtrRet);
                case kText:
                    ev.push_back({'s', -1});
                    return ret(0);
                case kCond:
                    cond = true;
                    return ret(0);
                case kPed: case kVeh: case kObj:
                    if (t[5] >= 0)
                        for (Event &e : ev)
                            if (e.kind == 'n' && e.param == t[5])
                                e.kind = target == kPed ? 'c' : target == kVeh ? 'v' : 'j';
                    return ret(nullPools ? 0 : kEntity);
                default:
                    break;
                }
                if (depth >= 8)
                    return ret(0);
                ++depth;
                const uint64_t ra = r[31], sp = r[29], savedLimit = limit;
                r[31] = kSentinel;
                limit = std::min<uint64_t>(limit, steps + 20000); // a callee that loops over empty memory is cut off
                try
                {
                    exec(target);
                }
                catch (const Stop &)
                {
                    if (steps >= 2000000)
                    {
                        --depth;
                        limit = savedLimit;
                        throw;
                    }
                    ret(kEntity); // cut off: as if it found something (the handler takes its usual path)
                }
                --depth;
                limit = savedLimit;
                r[31] = ra;
                r[29] = sp;
            }

            enum Act { None, Branch, Jump, Call };
            struct Action
            {
                Act act = None;
                bool taken = false, likely = false;
                uint32_t target = 0;
                int link = 31;
            };

            void exec(uint32_t pc)
            {
                for (;;)
                {
                    if (pc == kSentinel)
                        return;
                    if (++steps > limit)
                        throw Stop{};
                    const Action a = step(pc);
                    if (a.act == None)
                    {
                        pc += 4;
                        continue;
                    }
                    if (a.act == Branch)
                    {
                        if (a.taken)
                        {
                            step(pc + 4);
                            pc = a.target;
                        }
                        else
                            pc += a.likely ? 8 : 4;
                        continue;
                    }
                    step(pc + 4); // delay slot
                    if (a.act == Jump)
                    {
                        if (a.target == kSentinel)
                            return;
                        pc = a.target;
                        continue;
                    }
                    const uint32_t back = pc + 8;
                    r[a.link] = back;
                    call(a.target);
                    if (a.link == 31)
                        r[31] = back;
                    pc = back;
                }
            }

            Action step(uint32_t pc)
            {
                Action A;
                const uint32_t w = static_cast<uint32_t>(rd(pc, 4));
                const uint32_t npc = pc + 4, op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31, rd_ = (w >> 11) & 31, sa = (w >> 6) & 31,
                               fn = w & 63, imm = w & 0xFFFF;
                const int64_t simm = sx16(imm);
                const int ts = t[rs], tt = t[rt];
                const uint64_t RS = r[rs], RT = r[rt];
                auto br = [&](bool taken, bool likely) {
                    A.act = Branch;
                    A.taken = taken;
                    A.likely = likely;
                    A.target = npc + static_cast<uint32_t>(simm << 2);
                };
                auto either = [&] { return ts >= 0 ? ts : tt; };
                switch (op)
                {
                case 0:
                    switch (fn)
                    {
                    case 0: set(rd_, static_cast<uint64_t>(sx32(RT << sa)), tt); break;
                    case 2: set(rd_, static_cast<uint64_t>(sx32(static_cast<uint32_t>(RT) >> sa))); break;
                    case 3: set(rd_, static_cast<uint64_t>(sx32(static_cast<uint64_t>(sx32(RT) >> sa)))); break;
                    case 4: set(rd_, static_cast<uint64_t>(sx32(RT << (RS & 31)))); break;
                    case 6: set(rd_, static_cast<uint64_t>(sx32(static_cast<uint32_t>(RT) >> (RS & 31)))); break;
                    case 7: set(rd_, static_cast<uint64_t>(sx32(static_cast<uint64_t>(sx32(RT) >> (RS & 31))))); break;
                    case 8: A.act = Jump; A.target = static_cast<uint32_t>(RS); break;
                    case 9: A.act = Call; A.target = static_cast<uint32_t>(RS); A.link = static_cast<int>(rd_); break;
                    case 10: if (RT == 0) set(rd_, RS, ts); break;
                    case 11: if (RT != 0) set(rd_, RS, ts); break;
                    case 12: case 13: throw Stop{};
                    case 16: set(rd_, hi); break;
                    case 17: hi = RS; break;
                    case 18: set(rd_, lo); break;
                    case 19: lo = RS; break;
                    case 24: case 25:
                    {
                        const int64_t p = fn == 24 ? sx32(RS) * sx32(RT)
                                                   : static_cast<int64_t>(static_cast<uint64_t>(static_cast<uint32_t>(RS)) * static_cast<uint32_t>(RT));
                        lo = static_cast<uint64_t>(sx32(static_cast<uint64_t>(p)));
                        hi = static_cast<uint64_t>(sx32(static_cast<uint64_t>(p) >> 32));
                        if (rd_)
                            set(rd_, lo);
                        break;
                    }
                    case 26: case 27:
                    {
                        if (static_cast<uint32_t>(RT) == 0)
                            break;
                        if (fn == 26)
                        {
                            const int64_t a = sx32(RS), b = sx32(RT);
                            lo = static_cast<uint64_t>(sx32(static_cast<uint64_t>(a / b)));
                            hi = static_cast<uint64_t>(sx32(static_cast<uint64_t>(a % b)));
                        }
                        else
                        {
                            const uint32_t a = static_cast<uint32_t>(RS), b = static_cast<uint32_t>(RT);
                            lo = static_cast<uint64_t>(sx32(a / b));
                            hi = static_cast<uint64_t>(sx32(a % b));
                        }
                        break;
                    }
                    case 32: case 33: set(rd_, static_cast<uint64_t>(sx32(RS + RT)), either()); break;
                    case 34: case 35: set(rd_, static_cast<uint64_t>(sx32(RS - RT)), ts); break;
                    case 36: set(rd_, RS & RT); break;
                    case 37: set(rd_, RS | RT, either()); break;
                    case 38: set(rd_, RS ^ RT); break;
                    case 39: set(rd_, ~(RS | RT)); break;
                    case 42: set(rd_, sx32(RS) < sx32(RT)); break;
                    case 43: set(rd_, static_cast<uint32_t>(RS) < static_cast<uint32_t>(RT)); break;
                    case 44: case 45: set(rd_, RS + RT, either()); break;
                    case 46: case 47: set(rd_, RS - RT, ts); break;
                    case 20: set(rd_, RT << (RS & 63)); break;
                    case 22: set(rd_, RT >> (RS & 63)); break;
                    case 23: set(rd_, static_cast<uint64_t>(static_cast<int64_t>(RT) >> (RS & 63))); break;
                    case 56: set(rd_, RT << sa, tt); break;
                    case 58: set(rd_, RT >> sa); break;
                    case 59: set(rd_, static_cast<uint64_t>(static_cast<int64_t>(RT) >> sa)); break;
                    case 60: set(rd_, RT << (sa + 32)); break;
                    case 62: set(rd_, RT >> (sa + 32)); break;
                    case 63: set(rd_, static_cast<uint64_t>(static_cast<int64_t>(RT) >> (sa + 32))); break;
                    default: break;
                    }
                    break;
                case 1:
                {
                    const int64_t v = static_cast<int64_t>(RS);
                    switch (rt)
                    {
                    case 0: case 16: br(v < 0, false); break;
                    case 1: case 17: br(v >= 0, false); break;
                    case 2: case 18: br(v < 0, true); break;
                    case 3: case 19: br(v >= 0, true); break;
                    default: break;
                    }
                    break;
                }
                case 2: case 3:
                    A.act = op == 3 ? Call : Jump;
                    A.target = (pc & 0xF0000000u) | ((w & 0x03FFFFFFu) << 2);
                    A.link = 31;
                    break;
                case 4: case 20: br(RS == RT, op == 20); break;
                case 5: case 21: br(RS != RT, op == 21); break;
                case 6: case 22: br(static_cast<int64_t>(RS) <= 0, op == 22); break;
                case 7: case 23: br(static_cast<int64_t>(RS) > 0, op == 23); break;
                case 8: case 9: set(rt, static_cast<uint64_t>(sx32(RS + static_cast<uint64_t>(simm))), ts); break;
                case 24: case 25: set(rt, RS + static_cast<uint64_t>(simm), ts); break;
                case 10: set(rt, sx32(RS) < simm); break;
                case 11: set(rt, RS < static_cast<uint64_t>(simm)); break;
                case 12: set(rt, RS & imm); break;
                case 13: set(rt, RS | imm, ts); break;
                case 14: set(rt, RS ^ imm); break;
                case 15: set(rt, static_cast<uint64_t>(sx32(static_cast<uint64_t>(imm) << 16))); break;
                case 17: case 18: // bc1f / bc1t: condition false; bc2: never taken
                    if (rs == 8)
                        br(op == 17 ? (rt & 1) == 0 : false, (rt & 2) != 0);
                    break;
                case 28:
                    if (fn == 0x29 && sa == 0x12) // por: a 128-bit move
                        set(rd_, RS | RT, either());
                    break;
                case 32: case 33: case 35: case 36: case 37: case 39: case 55: case 30:
                {
                    const uint32_t addr = static_cast<uint32_t>(RS + static_cast<uint64_t>(simm));
                    if (addr < 0x10000)
                        nullDeref = true;
                    if ((addr == kScript + 0x14 || addr == kScript + 0x10) && (op == 35 || op == 39))
                        special = true;
                    const int n = op == 32 || op == 36 ? 1 : op == 33 || op == 37 ? 2 : op == 35 || op == 39 ? 4 : 8;
                    uint64_t v = rd(addr, n);
                    if (op == 32) v = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(v)));
                    else if (op == 33) v = static_cast<uint64_t>(sx16(static_cast<uint32_t>(v)));
                    else if (op == 35) v = static_cast<uint64_t>(sx32(v));
                    int taint = -1;
                    if (addr >= kParams && addr < kParams + 0x80 && (op == 35 || op == 39) && (addr - kParams) % 4 == 0)
                        taint = static_cast<int>((addr - kParams) / 4);
                    else if (ts >= 0 && addr == kModelInfo)
                        for (Event &e : ev)
                            if (e.kind == 'n' && e.param == ts)
                                e.kind = 'm';
                    set(rt, v, taint);
                    break;
                }
                case 40: case 41: case 43: case 63: case 31:
                {
                    const uint32_t addr = static_cast<uint32_t>(RS + static_cast<uint64_t>(simm));
                    const int n = op == 40 ? 1 : op == 41 ? 2 : op == 43 ? 4 : 8;
                    if (addr < 0x10000)
                        nullDeref = true;
                    wr(addr, RT, n);
                    break;
                }
                default: // FPU / VU0 loads and stores, unaligned forms, cache: nothing to track
                    break;
                }
                return A;
            }

            CommandInfo run(uint32_t fn, uint16_t id, bool nullPass = false)
            {
                nullPools = nullPass;
                nullDeref = false;
                mem.clear();
                std::memset(r, 0, sizeof r);
                for (int &x : t)
                    x = -1;
                hi = lo = 0;
                r[28] = kGp;
                r[29] = kStack;
                r[4] = kScript;
                r[5] = id;
                r[31] = kSentinel;
                ev.clear();
                special = cond = false;
                nparams = depth = 0;
                steps = 0;
                limit = 2000000;
                CommandInfo ci;
                try
                {
                    exec(fn);
                }
                catch (const Stop &)
                {
                    ci.error = true;
                }
                for (const Event &e : ev)
                    ci.kinds += e.kind;
                ci.cond = cond;
                ci.special = special;
                ci.handled = !((r[2] & 0xFF) == 0xFF && ev.empty());
                return ci;
            }
        };
    } // namespace

    std::unordered_map<uint16_t, CommandInfo> analyseCommands(const uint8_t *ram)
    {
        std::unordered_map<uint16_t, CommandInfo> out;
        if (!ram)
            return out;
        // the build this was written for: the first group handler starts with addiu $sp, $sp, -0x60
        uint32_t first;
        std::memcpy(&first, ram + kGroups[0], 4);
        if (first != 0x27BDFFA0u)
            return out;
        Cpu cpu;
        cpu.ram = ram;
        for (uint32_t id = 0; id <= 0x0A49; ++id)
        {
            CommandInfo ci = cpu.run(kGroups[id / 100], static_cast<uint16_t>(id));
            if (ci.handled && ci.kinds.find_first_of("cvj") != std::string::npos && !ci.special && !ci.error)
            {
                // again with every pool lookup answering null (a stale handle): safe when nothing then reads through it
                const CommandInfo nullRun = cpu.run(kGroups[id / 100], static_cast<uint16_t>(id), true);
                ci.nullSafe = !cpu.nullDeref && !nullRun.error;
            }
            if (ci.handled)
                out[static_cast<uint16_t>(id)] = std::move(ci);
        }
        return out;
    }
}
