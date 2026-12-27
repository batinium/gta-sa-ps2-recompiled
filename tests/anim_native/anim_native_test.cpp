// Runs the converted animation functions and the C++ versions in src/game/sa_ee_anim.h on the same made-up registers and memory and compares
// everything a caller can see (tools/anim_native_check.py builds this next to the converted code of the local build, which is never committed;
// it is included after the runtime's headers, tests/guest_fast/guest_fast_rig.h, the converted functions and sa_ee_anim.h).
//
//   piece quat:  0x10E8D0 against quatMatrix   - the whole context and all of memory
//   piece node:  0x105BA0 against animNode     - the context but the temporaries (f0 .. f19, $at, $v1, $a0 .. $t9, hi / lo, fcr31; the upper half of
//                $v0) and memory but the stack below $sp (the C++ version writes no frame); VU0 registers all
//   piece blend: 0x103080 against animBlend    - the same
//
// A case where the C++ version says "not done" must leave registers and memory as they were; those are counted as fallbacks.
#include "runtime/ps2_big_angle.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace anim_test
{
    constexpr uint32_t kRam = 0x8000u; // the made-up main memory: g_ps2FastReadLimit / WriteLimit are set to its end
    constexpr uint32_t kObjects = 0x1000u, kObjectsEnd = 0x4000u, kStackLow = 0x5000u;

    inline uint64_t g_state = 0x9E3779B97F4A7C15ull;
    inline uint64_t random64()
    {
        g_state ^= g_state << 13;
        g_state ^= g_state >> 7;
        return g_state ^= g_state << 17;
    }
    inline uint32_t below(uint32_t n) { return static_cast<uint32_t>(random64() % n); }
    inline float unit() { return static_cast<float>(random64() >> 40) / 16777216.0f; } // [0, 1)
    inline float uniform(float lo, float hi) { return lo + (hi - lo) * unit(); }

    // The kinds of case: normal numbers (as the game has them), numbers the PS2 treats differently, wild registers, objects that overlap
    enum Kind { kNormal, kSpecial, kWild, kAlias, kGame, kKinds }; // kGame: the layout the game has: blend blocks in the scratchpad, lists on the stack, nodes in either
    const char *const kKindNames[kKinds] = {"normal", "special numbers", "wild registers", "overlapping", "game layout"};

    inline float special()
    {
        const uint32_t sign = below(2) << 31, mantissa = static_cast<uint32_t>(random64()) & 0x7FFFFFu;
        switch (below(9))
        {
        case 0: return std::bit_cast<float>(sign);                                      // +-0
        case 1: return std::bit_cast<float>(sign | mantissa);                           // denormal (the PS2 has none)
        case 2: return std::bit_cast<float>(sign | (254u << 23) | mantissa);            // the largest numbers
        case 3: return std::bit_cast<float>(sign | (255u << 23) | mantissa);            // exponent 255: a number on the PS2
        case 4: return std::bit_cast<float>(sign | ((1u + below(4)) << 23) | mantissa); // the smallest numbers
        case 5: return std::bit_cast<float>(sign | (0x3F800000u + (below(3) - 1u)));    // about 1
        case 6: return std::bit_cast<float>(sign | 0x7FFFFFFFu);                        // the PS2's largest
        case 7: return std::bit_cast<float>(sign | ((127u + below(3) * 60u) << 23) | mantissa);
        default: return std::bit_cast<float>(static_cast<uint32_t>(random64()));
        }
    }
    inline float sample(Kind kind, float lo = -4.0f, float hi = 4.0f)
    {
        if (kind == kSpecial && below(100) < 18)
            return special();
        if (kind == kWild)
            return std::bit_cast<float>(static_cast<uint32_t>(random64()));
        return uniform(lo, hi);
    }

    constexpr uint32_t kSpr = 0x70000000u, kSprSize = 0x4000u; // the scratchpad, at its real address
    struct Memory
    {
        std::vector<uint8_t> bytes = std::vector<uint8_t>(kRam + 0x100u);
        std::vector<uint8_t> scratch = std::vector<uint8_t>(kSprSize);
        void fill()
        {
            for (std::vector<uint8_t> *v : {&bytes, &scratch})
            {
                uint64_t *p = reinterpret_cast<uint64_t *>(v->data());
                for (size_t i = 0; i < v->size() / 8; ++i)
                    p[i] = random64();
            }
        }
        uint8_t *at(uint32_t address) { return address - kSpr < kSprSize ? scratch.data() + (address - kSpr) : bytes.data() + address; }
        const uint8_t *at(uint32_t address) const { return address - kSpr < kSprSize ? scratch.data() + (address - kSpr) : bytes.data() + address; }
        template <typename T>
        void put(uint32_t address, T v) { std::memcpy(at(address), &v, sizeof(T)); }
        void putf(uint32_t address, float v) { put<float>(address, v); }
        template <typename T>
        T get(uint32_t address) const
        {
            T v;
            std::memcpy(&v, at(address), sizeof(T));
            return v;
        }
        void toRig() const { std::memcpy(rig::scratchpad, scratch.data(), kSprSize); } // the converted code reads the scratchpad from the rig
        void fromRig() { std::memcpy(scratch.data(), rig::scratchpad, kSprSize); }
    };

    struct Fixture
    {
        Memory ram;
        R5900Context ctx;
        uint32_t sp = 0;
    };

    inline void randomContext(R5900Context &c)
    {
        std::memset(static_cast<void *>(&c), 0, sizeof(c));
        for (int i = 1; i < 32; ++i)
        {
            const uint64_t quad[2] = {random64(), random64()};
            std::memcpy(&c.r[i], quad, sizeof(quad));
        }
        for (float &f : c.f)
            f = std::bit_cast<float>(static_cast<uint32_t>(random64()));
        for (auto &v : c.vu0_vf)
        {
            uint32_t lanes[4] = {static_cast<uint32_t>(random64()), static_cast<uint32_t>(random64()), static_cast<uint32_t>(random64()), static_cast<uint32_t>(random64())};
            std::memcpy(&v, lanes, sizeof(lanes));
        }
        c.vu0_acc = _mm_castsi128_ps(_mm_set_epi64x(static_cast<int64_t>(random64()), static_cast<int64_t>(random64())));
        c.hi = random64(), c.lo = random64();
        c.fcr31 = static_cast<uint32_t>(random64());
    }
    inline void setLow(R5900Context &c, int reg, uint32_t value) // as SET_GPR_U32: the low 64 bits, the upper half stays
    {
        const int64_t low = static_cast<int64_t>(static_cast<int32_t>(value));
        std::memcpy(&c.r[reg], &low, sizeof(low));
    }

    // ---- what is compared -----------------------------------------------------------------------------------------------------------------
    enum Strict { kAll, kCall, kCallF0 }; // kCallF0: as kCall, but f0 (the result of a function that returns a float) is compared and $v0 is not
    inline bool sameContext(const R5900Context &game, const R5900Context &ours, Strict strict, std::string &what)
    {
        R5900Context a = game, b = ours;
        if (strict != kAll)
        {
            for (int i : {1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25})
                std::memset(static_cast<void *>(&a.r[i]), 0, 16), std::memset(static_cast<void *>(&b.r[i]), 0, 16);
            const uint64_t lowA = static_cast<uint64_t>(_mm_cvtsi128_si64(a.r[2])), lowB = static_cast<uint64_t>(_mm_cvtsi128_si64(b.r[2]));
            a.r[2] = _mm_cvtsi64_si128(static_cast<int64_t>(lowA));
            b.r[2] = _mm_cvtsi64_si128(static_cast<int64_t>(lowB));
            if (strict == kCallF0) // a float function: $v0 is a temporary too
                a.r[2] = b.r[2] = _mm_setzero_si128();
            for (int i = strict == kCallF0 ? 1 : 0; i < 20; ++i)
                a.f[i] = b.f[i] = 0.0f;
            a.f_acc = b.f_acc = 0.0f;
            a.fcr31 = b.fcr31 = 0;
            a.hi = b.hi = a.lo = b.lo = a.hi1 = b.hi1 = a.lo1 = b.lo1 = 0;
        }
        a.in_delay_slot = b.in_delay_slot;
        a.branch_pc = b.branch_pc;
        if (std::memcmp(&a, &b, sizeof(a)) == 0)
            return true;
        const auto *x = reinterpret_cast<const uint8_t *>(&a), *y = reinterpret_cast<const uint8_t *>(&b);
        size_t at = 0;
        while (at < sizeof(a) && x[at] == y[at])
            ++at;
        what = "context byte " + std::to_string(at) + " (r[] ends at " + std::to_string(sizeof(a.r)) + ")";
        for (size_t k = at & ~size_t{15}; k < (at & ~size_t{15}) + 16 && k < sizeof(a); ++k)
            what += (k == (at & ~size_t{15}) ? " game " : "") + std::string(1, "0123456789abcdef"[x[k] >> 4]) + "0123456789abcdef"[x[k] & 15];
        what += " ours ";
        for (size_t k = at & ~size_t{15}; k < (at & ~size_t{15}) + 16 && k < sizeof(a); ++k)
            what += std::string(1, "0123456789abcdef"[y[k] >> 4]) + "0123456789abcdef"[y[k] & 15];
        return false;
    }
    inline bool sameMemory(const Memory &game, const Memory &ours, uint32_t sp, bool stackDead, std::string &what)
    {
        if (game.scratch != ours.scratch)
        {
            size_t i = 0;
            while (game.scratch[i] == ours.scratch[i])
                ++i;
            char text[80];
            std::snprintf(text, sizeof(text), "scratchpad 0x%x (game %02x, ours %02x)", kSpr + static_cast<uint32_t>(i), game.scratch[i], ours.scratch[i]);
            what = text;
            return false;
        }
        const uint32_t deadFrom = stackDead ? sp - 0x400u : kRam, deadTo = stackDead ? sp : kRam;
        for (uint32_t at = 0; at < kRam; at += 16)
        {
            if (std::memcmp(game.bytes.data() + at, ours.bytes.data() + at, 16) == 0)
                continue;
            for (uint32_t i = at; i < at + 16; ++i)
                if (game.bytes[i] != ours.bytes[i] && !(i >= deadFrom && i < deadTo))
                {
                    char text[64];
                    std::snprintf(text, sizeof(text), "memory 0x%x (game %02x, ours %02x)", i, game.bytes[i], ours.bytes[i]);
                    what = text;
                    return false;
                }
        }
        return true;
    }

    // ---- the runtime ----------------------------------------------------------------------------------------------------------------------
    inline PS2Runtime *g_runtime = nullptr;
    using Function = PS2Runtime::RecompiledFunction;

    struct Counters
    {
        uint64_t cases[kKinds] = {}, native[kKinds] = {}, fallback[kKinds] = {};
        uint64_t differed = 0, shown = 0;
        uint64_t slerps = 0, translations = 0, earlyOut = 0, rotationOnly = 0; // what the native runs did (node and blend)
    };

    // One case: native first (on a copy), the game's function only when the native did it
    inline bool runCase(const char *name, Function original, bool (*ours)(uint8_t *, R5900Context *, PS2Runtime *), const Fixture &start, Strict strict,
                        bool stackDead, Kind kind, Counters &counters, Memory &ramA, Memory &ramB, uint64_t index)
    {
        ramB = start.ram;
        R5900Context ctxB = start.ctx;
        ++counters.cases[kind];
        ramB.toRig();
        const bool done = ours(ramB.bytes.data(), &ctxB, g_runtime);
        ramB.fromRig();
        if (!done)
        {
            ++counters.fallback[kind];
            std::string what;
            if (std::memcmp(&ctxB, &start.ctx, sizeof(ctxB)) != 0 || !sameMemory(start.ram, ramB, 0, false, what))
            {
                if (counters.shown++ < 10)
                    std::printf("%s case %llu (%s): the native gave up but changed %s\n", name, static_cast<unsigned long long>(index), kKindNames[kind],
                                what.empty() ? "registers" : what.c_str());
                ++counters.differed;
                return false;
            }
            return true;
        }
        ++counters.native[kind];
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_castps_si128(ctxB.vu0_vf[1]), _mm_castps_si128(start.ctx.vu0_vf[1]))) != 0xFFFF)
            ++counters.slerps; // vf1 changed: the slerp's vector instructions ran
        ramA = start.ram;
        R5900Context ctxA = start.ctx;
        rig::callsLeft = 1000;
        rig::checkpointsLeft = 1 << 30; // no loop is cut short by a checkpoint
        rig::clock.chargeShift = 16;    // and the calls inside it cost nothing: the rig would stand in for the callee once the clock had to be fed
        rig::clock.cycle = rig::clock.fedCycle = 0u;
        rig::clock.sliceEnd = ~0ull >> 2;
        ramA.toRig();
        original(ramA.bytes.data(), &ctxA, g_runtime);
        ramA.fromRig();
        std::string what;
        const bool context = sameContext(ctxA, ctxB, strict, what);
        const R5900Context *const entry = &start.ctx;
        std::string whatMemory;
        const bool memory = sameMemory(ramA, ramB, GPR_U32(entry, 29), stackDead, whatMemory) && context;
        if (context)
            what = whatMemory;
        if (context && memory)
            return true;
        ++counters.differed;
        if (counters.shown++ < 10)
            std::printf("%s case %llu (%s) DIFFERS: %s\n", name, static_cast<unsigned long long>(index), kKindNames[kind], what.c_str());
        return false;
    }

    inline void report(const char *name, Counters &c)
    {
        uint64_t cases = 0, native = 0, fallback = 0;
        for (int k = 0; k < kKinds; ++k)
            cases += c.cases[k], native += c.native[k], fallback += c.fallback[k];
        std::printf("%s: %llu cases, %llu done by the native version and the same as the game's, %llu left to the game's code, %llu differed\n", name,
                    static_cast<unsigned long long>(cases), static_cast<unsigned long long>(native), static_cast<unsigned long long>(fallback),
                    static_cast<unsigned long long>(c.differed));
        if (c.cases[kGame] && c.native[kGame] * 10u < c.cases[kGame] * 7u) // the game's own layout must not be refused
        {
            std::printf("%s: only %llu of %llu cases in the game's layout (blend in the scratchpad, stack at the top of memory) were done natively\n", name,
                        static_cast<unsigned long long>(c.native[kGame]), static_cast<unsigned long long>(c.cases[kGame]));
            ++c.differed;
        }
        for (int k = 0; k < kKinds; ++k)
            std::printf("    %-16s %9llu cases %9llu native %9llu fallback\n", kKindNames[k], static_cast<unsigned long long>(c.cases[k]),
                        static_cast<unsigned long long>(c.native[k]), static_cast<unsigned long long>(c.fallback[k]));
    }
}

// ---- the runtime's three sine stubs: LibC.cpp's code, word for word (tools/anim_native_check.py compares the lines with the file) -------------
namespace ps2_stubs
{
    inline uint32_t getRegU32(R5900Context *ctx, int reg) { return GPR_U32(ctx, reg); }
    inline float *stubMemory(uint8_t *rdram, uint32_t address) { return address < g_ps2FastReadLimit ? reinterpret_cast<float *>(rdram + address) : nullptr; }

    void __kernel_sinf(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const float x = ctx->f[12];
        const float y = ctx->f[13];
        const int32_t iy = static_cast<int32_t>(getRegU32(ctx, 4));
        ctx->f[0] = ::sinf(x + (iy != 0 ? y : 0.0f));
    }

    void __kernel_cosf(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const float x = ctx->f[12];
        const float y = ctx->f[13];
        ctx->f[0] = ::cosf(x + y);
    }

    void __ieee754_rem_pio2f(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const float x = ctx->f[12];
        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kHalfPi = kPi * 0.5f;
        constexpr float kInvHalfPi = 2.0f / kPi;
        float rest = 0.0f;
        const bool big = ps2AngleIsBig(x);
        const int32_t bigTurns = big ? ps2ReduceBigAngle(x, rest) : 0;
        const int32_t n = big ? bigTurns : static_cast<int32_t>(std::nearbyintf(x * kInvHalfPi));
        const float y0 = big ? rest : x - (static_cast<float>(n) * kHalfPi);
        const float y1 = 0.0f;

        const uint32_t yOutAddr = getRegU32(ctx, 4);
        if (float *yOut0 = stubMemory(rdram, yOutAddr); yOut0)
        {
            *yOut0 = y0;
        }
        if (float *yOut1 = stubMemory(rdram, yOutAddr + 4); yOut1)
        {
            *yOut1 = y1;
        }

        setReturnS32(ctx, n);
    }
}

namespace anim_test
{
    constexpr float kPiF = 3.14159265358979323846f;

    inline void randomise(Fixture &f)
    {
        f.ram.fill();
        randomContext(f.ctx);
    }
    inline void storeQuat(Memory &ram, uint32_t at, const float q[4]) { for (int i = 0; i < 4; ++i) ram.putf(at + 4u * i, q[i]); }
    inline void unitQuat(float q[4], Kind kind)
    {
        float n = 0.0f;
        for (int i = 0; i < 4; ++i)
            n += (q[i] = uniform(-1.0f, 1.0f)) * q[i];
        n = n > 1e-6f ? std::sqrt(n) : 1.0f;
        for (int i = 0; i < 4; ++i)
            q[i] = kind == kSpecial && below(100) < 10 ? special() : q[i] / n;
    }

    // ---- 0x10E8D0 -------------------------------------------------------------------------------------------------------------------------
    inline void makeQuat(Fixture &f, Kind kind)
    {
        randomise(f);
        uint32_t a0 = kObjects + 4u * below((kObjectsEnd - kObjects) / 4u - 0x20u), a1 = kObjects + 4u * below((kObjectsEnd - kObjects) / 4u - 0x20u);
        if (below(100) < 70)
            a0 &= ~0xFu, a1 &= ~0xFu;
        if (kind == kAlias)
            a1 = a0 + 4u * below(33u) - 64u;
        float q[4];
        unitQuat(q, kind == kWild ? kNormal : kind);
        if (kind != kWild || below(2))
            storeQuat(f.ram, a1, q);
        for (int i = 0; i < 3; ++i)
            f.ram.putf(a1 + 0x10u + 4u * i, kind == kSpecial ? sample(kind, -100.0f, 100.0f) : uniform(-100.0f, 100.0f));
        if (kind == kSpecial)
            for (int i = 0; i < 4; ++i)
                if (below(100) < 20)
                    f.ram.putf(a1 + 4u * i, special());
        setLow(f.ctx, 4, a0);
        setLow(f.ctx, 5, a1);
        if (kind == kWild && below(2))
        {
            const uint64_t v = random64();
            std::memcpy(&f.ctx.r[4], &v, 8);
        }
        setLow(f.ctx, 31, 0x200000u + 4u * below(1000));
        f.ctx.pc = 0x10E8D0u;
    }

    // ---- one node (0x105BA0) --------------------------------------------------------------------------------------------------------------
    struct Node
    {
        uint32_t assoc, info, hier, keys, from, to;
        bool position, rotation, clock;
    };
    inline float angleValue(Kind kind)
    {
        if (kind == kSpecial && below(100) < 25)
            return special();
        switch (below(12))
        {
        case 0: return 0.0f;
        case 1: return std::bit_cast<float>(std::bit_cast<uint32_t>(0.0f) | 0x80000000u);
        case 2: return kPiF * 0.5f;
        case 3: return kPiF;
        case 4: return std::bit_cast<float>(0x3FC90FDBu + below(3) - 1u);
        case 5: case 6: case 7: return uniform(0.0f, kPiF * 0.5f);
        case 8: case 9: return uniform(kPiF * 0.5f, kPiF);
        case 10: return uniform(kPiF, 7.0f);
        default: return uniform(-2.0f, 3.0f);
        }
    }
    // slot 0 .. 7 of the made-up heap
    inline Node makeNode(Memory &ram, Kind kind, uint32_t slot, bool inSpr = false)
    {
        Node n{};
        n.assoc = (inSpr ? kSpr + 0x1000u : 0x1000u) + 0x40u * slot;
        n.info = (inSpr ? kSpr + 0x1200u : 0x1400u) + 0x40u * slot;
        n.hier = (inSpr ? kSpr + 0x1400u : 0x1800u) + 0x20u * slot;
        n.keys = (inSpr ? kSpr + 0x1600u : 0x2000u) + (inSpr ? 0x100u : 0x180u) * slot;
        n.position = below(100) < 60;
        n.rotation = below(100) < 85;
        n.clock = below(100) < 35;
        const uint32_t stride = n.position ? 32u : 20u, count = 6u;
        const uint32_t fromIndex = below(count), toIndex = below(100) < 15 ? fromIndex : below(count);
        n.from = n.keys + fromIndex * stride;
        n.to = n.keys + toIndex * stride;
        ram.put<uint32_t>(n.assoc + 0x10, n.hier);
        ram.put<uint32_t>(n.assoc + 0x14, n.info);
        ram.put<uint16_t>(n.assoc + 8, static_cast<uint16_t>(toIndex));
        ram.put<uint16_t>(n.assoc + 0xA, static_cast<uint16_t>(fromIndex));
        ram.putf(n.assoc + 0, angleValue(kind));
        ram.putf(n.assoc + 4, below(100) < 70 ? 1.0f : sample(kind, 0.0f, 2.0f));
        const float span = below(100) < 5 ? 0.0f : sample(kind, 0.05f, 3.0f);
        ram.putf(n.to + 0x10, span);
        ram.putf(n.assoc + 0xC, below(100) < 12 ? span : sample(kind, 0.0f, 3.0f)); // t = 0 when the time equals the span
        uint16_t flags = static_cast<uint16_t>(random64() & 0xFFEEu);
        flags = static_cast<uint16_t>(flags | (n.clock ? 1u : 0u) | (below(2) ? 0x10u : 0u));
        ram.put<uint16_t>(n.info + 0x2A, flags);
        ram.putf(n.info + 0x14, below(100) < 8 ? (below(2) ? 0.0f : sample(kind, -1.0f, 0.0f)) : sample(kind, 0.0f, 1.5f));
        ram.putf(n.info + 0x24, n.clock && below(100) < 90 ? uniform(0.0f, 0.3f) + (below(100) < 5 ? 100.0f : 0.0f) : sample(kind, -1.0f, 1.0f));
        if (n.clock && kind == kNormal)
            ram.putf(n.assoc + 0xC, uniform(1.0f, 50.0f)); // time to spare
        ram.put<uint16_t>(n.hier + 4, static_cast<uint16_t>((random64() & 0xFFFCu) | (n.position ? 2u : 0u) | (n.rotation ? 1u : 0u)));
        ram.put<uint32_t>(n.hier + 8, n.keys);
        float q[4];
        unitQuat(q, kind);
        storeQuat(ram, n.from, q);
        if (n.to != n.from)
        {
            const uint32_t how = below(10); // 0 nearly the same, 1 the same, 2 nearly opposite, 3 opposite, else unrelated
            float r[4];
            unitQuat(r, kind);
            for (int k = 0; k < 4; ++k)
                r[k] = how < 4 ? (how >= 2 ? -q[k] : q[k]) + ((how & 1u) == 0u ? 1e-4f * uniform(-1.0f, 1.0f) : 0.0f) : r[k];
            storeQuat(ram, n.to, r);
        }
        for (uint32_t i = 0; i < count; ++i)
            for (int k = 0; k < 3; ++k)
                ram.putf(n.keys + i * stride + 0x14u + 4u * k, sample(kind, -50.0f, 50.0f));
        if (n.to != n.from)
            ram.putf(n.to + 0x10, span); // (from's span word is not read)
        return n;
    }

    inline void makeNodeCase(Fixture &f, Kind kind)
    {
        randomise(f);
        const Kind inner = kind == kWild || kind == kGame ? kNormal : kind;
        const Node n = makeNode(f.ram, inner, below(8), kind == kGame && below(2));
        f.sp = kStackLow + 0x200u + 16u * below(32);
        if (kind == kGame)
            f.sp = kRam - 0x300u - 16u * below(16); // the stack at the top of memory
        uint32_t outPos = f.sp + 0x90u, outRot = f.sp + 0x60u;
        if (kind == kGame && below(100) < 30) // the caller's output in the scratchpad
            outPos = kSpr + 0x2000u + 4u * below(64), outRot = kSpr + 0x2400u + 16u * below(16);
        if (below(100) < 20)
            outPos = f.sp + 0x80u + 4u * below(16), outRot = f.sp + 0x40u + 16u * below(8);
        if (kind == kAlias)
        {
            const uint32_t over[] = {n.assoc, n.info, n.hier, n.from, n.to, n.keys};
            if (below(2))
                outPos = over[below(6)] + 4u * below(8);
            if (below(2))
                outRot = (over[below(6)] + 16u * below(3)) & ~0xFu;
            if (below(10) == 0)
                f.sp = ((n.assoc + 0x40u) & ~0xFu) + 0x100u; // the node inside the frames
        }
        uint32_t assoc = n.assoc;
        if (kind == kWild)
        {
            if (below(2))
                assoc = 0x1000u + 4u * below(0x1C00u), outPos = 4u * below(kRam / 4u), outRot = 16u * below(kRam / 16u);
            else
                assoc = static_cast<uint32_t>(random64()), outPos = static_cast<uint32_t>(random64()), outRot = static_cast<uint32_t>(random64());
        }
        if (below(200) == 0)
            f.sp += 8; // not 16-byte aligned
        setLow(f.ctx, 4, assoc);
        setLow(f.ctx, 5, outPos);
        setLow(f.ctx, 6, outRot);
        setLow(f.ctx, 29, f.sp);
        setLow(f.ctx, 31, 0x200000u + 4u * below(1000));
        f.ctx.f[12] = sample(kind == kWild ? kNormal : kind, 0.0f, 1.0f);
        if (below(100) < 60)
            f.ctx.f[12] = 1.0f - uniform(0.0f, 0.2f); // a weight as the loop passes it
        if (below(100) < 20)
            f.ctx.f[12] = below(2) ? 1.0f : 0.0f;
        f.ctx.pc = 0x105BA0u;
    }
}

namespace anim_test
{
    struct Entry
    {
        uint32_t address;
        Function fn;
    };
    // 0x53B178 by itself, as a native would be hooked (the test's own wrapper: the header has the sine only as a part of the node)
    inline bool sineNative(uint8_t *, R5900Context *ctx, PS2Runtime *)
    {
        float result;
        if (!gtasa::eenative::anim::guestSine(ctx->f[12], result))
            return false;
        ctx->f[0] = result;
        ctx->pc = GPR_U32(ctx, 31);
        return true;
    }
    inline Kind pickKind()
    {
        const uint32_t r = below(100);
        return r < 30 ? kNormal : r < 48 ? kSpecial : r < 56 ? kWild : r < 66 ? kAlias : kGame;
    }

    // ---- the blend (0x103080) ---------------------------------------------------------------------------------------------------------------
    inline bool blendNative(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        return gtasa::eenative::anim::animBlend(rdram, ctx, runtime, nullptr);
    }
    inline void makeBlendCase(Fixture &f, Kind kind)
    {
        randomise(f);
        const Kind inner = kind == kWild || kind == kGame ? kNormal : kind;
        const uint32_t slots = 1u + below(8);
        Node nodes[8];
        for (uint32_t i = 0; i < slots; ++i)
        {
            nodes[i] = makeNode(f.ram, inner, i, kind == kGame && below(3) == 0);
            if (below(100) < 25) // no hierarchy: left out of the sum
                f.ram.put<uint32_t>(nodes[i].assoc + 0x10, 0u);
            if (below(100) < 40 && !nodes[i].rotation) // the blend needs rotations to sum
                f.ram.put<uint16_t>(nodes[i].hier + 4, static_cast<uint16_t>(f.ram.get<uint16_t>(nodes[i].hier + 4) | 1u));
        }
        f.sp = kStackLow + 0x200u + 16u * below(32);
        uint32_t blend = 0x0C00u + 0x40u * below(4), output = 0x0D00u + 0x40u * below(4), list = 0x0E00u + 0x10u * below(8);
        const uint32_t gp = 0x0F00u;
        if (kind == kGame) // 0x102930: the blend is 0x70000010 + 24 * n in the scratchpad, its list at $sp + 192
        {
            f.sp = kRam - 0x400u - 16u * below(16);
            blend = kSpr + 0x10u + 24u * below(30);
            output = below(2) ? kSpr + 0x3000u + 0x20u * below(32) : 0x0D00u + 0x40u * below(4);
            list = f.sp + 192u;
        }
        const uint32_t count = below(100) < 5 ? 0u : 1u + below(slots < 6 ? 6u : 10u);
        f.ram.put<uint32_t>(list, static_cast<uint32_t>(random64()));
        for (uint32_t i = 0; i < count; ++i)
            f.ram.put<uint32_t>(list + 4u + 4u * i, nodes[below(slots)].assoc);
        f.ram.put<uint32_t>(list + 4u + 4u * count, 0u);
        uint8_t flags = static_cast<uint8_t>(random64());
        if (below(100) < 75)
            flags = static_cast<uint8_t>(flags & ~8u);
        f.ram.put<uint8_t>(blend, flags);
        for (int i = 0; i < 3; ++i)
            f.ram.putf(blend + 4u + 4u * i, kind == kSpecial ? special() : uniform(-10.0f, 10.0f));
        f.ram.put<uint32_t>(blend + 0x10, output);
        f.ram.put<uint32_t>(gp + 0xB0, 0x0F40u);
        f.ram.put<uint32_t>(0x0F40u + 0xC, below(2) ? 1u : 0u);
        uint32_t a0 = blend, a1 = list;
        if (kind == kAlias)
        {
            if (below(2))
                f.ram.put<uint32_t>(blend + 0x10, nodes[below(slots)].assoc + 4u * below(8));
            if (below(2))
                a1 = nodes[below(slots)].assoc + 4u * below(4);
            if (below(4) == 0)
                f.sp = ((list + 0x10u) & ~0xFu) + 0x100u;
        }
        if (kind == kWild)
        {
            if (below(2))
                a0 = static_cast<uint32_t>(random64()), a1 = static_cast<uint32_t>(random64());
            else
                a0 = 4u * below(kRam / 4u), a1 = 4u * below(kRam / 4u);
        }
        if (below(200) == 0)
            f.sp += 8;
        setLow(f.ctx, 4, a0);
        setLow(f.ctx, 5, a1);
        setLow(f.ctx, 28, gp);
        setLow(f.ctx, 29, f.sp);
        setLow(f.ctx, 31, 0x200000u + 4u * below(1000));
        f.ctx.pc = 0x103080u;
    }
    inline uint64_t runBlend(uint64_t cases, Function blend, Fixture &f, Memory &ramA, Memory &ramB)
    {
        Counters c;
        for (uint64_t i = 0; i < cases; ++i)
        {
            const Kind kind = pickKind();
            makeBlendCase(f, kind);
            runCase("blend", blend, &blendNative, f, kCall, true, kind, c, ramA, ramB, i);
        }
        report("anim blend 0x103080 / animBlend", c);
        std::printf("    of the native runs %llu took the slerp's vector path\n", static_cast<unsigned long long>(c.slerps));
        return c.differed;
    }

    struct Functions // the converted versions (first) and the second versions the game runs by default (fast: SA_FAST_FUNCS), by piece
    {
        Function quat, node, blend, sine;
        Function fastQuat, fastNode, fastBlend, fastSine, fastSlerp, fastAdvance;
    };
    inline int bench(Function *table, uint32_t base, const std::vector<Entry> &fastEntries, const Functions &fn);

    inline int run(int argc, char **argv, Function *table, uint32_t base, const std::vector<Entry> &entries, const std::vector<Entry> &fastEntries, const Functions &fn)
    {
        const Function quat = fn.quat, node = fn.node, blend = fn.blend, sine = fn.sine;
        uint64_t cases = 3000000u;
        std::string pieces = "quat,sin,node,blend";
        bool benchmark = false;
        for (int i = 1; i < argc; ++i)
        {
            const std::string a = argv[i];
            if (a == "--cases" && i + 1 < argc)
                cases = std::strtoull(argv[++i], nullptr, 10);
            else if (a == "--seed" && i + 1 < argc)
                g_state = (g_state ^ 0xD1B54A32D192ED03ull) + std::strtoull(argv[++i], nullptr, 10) * 0x9E3779B97F4A7C15ull;
            else if (a == "--pieces" && i + 1 < argc)
                pieces = argv[++i];
            else if (a == "--bench")
                benchmark = true;
        }
        alignas(64) static uint8_t raw[sizeof(PS2Runtime)]; // never constructed: the converted code reads two members of it
        g_runtime = reinterpret_cast<PS2Runtime *>(raw);
        rig::clock.pending = &rig::pending;
        rig::clock.deadline = &rig::deadline;
        rig::clockOfRuntime(*g_runtime) = &rig::clock;
        g_ps2ScratchpadHost = rig::scratchpad;
        g_ps2FastReadLimit = g_ps2FastWriteLimit = kRam - 16u;
        for (const Entry &e : entries)
            table[(e.address - base) >> 2] = e.fn;
        const auto has = [&](const char *name) { return pieces.find(name) != std::string::npos; };
        uint64_t differed = 0;
        Fixture f;
        Memory ramA, ramB;
        if (has("quat"))
        {
            Counters c;
            for (uint64_t i = 0; i < cases; ++i)
            {
                const Kind kind = pickKind();
                makeQuat(f, kind);
                runCase("quat", quat, &gtasa::eenative::anim::quatMatrix, f, kAll, false, kind, c, ramA, ramB, i);
            }
            report("quat matrix 0x10E8D0 / quatMatrix", c);
            differed += c.differed;
        }
        if (has("sin"))
        {
            Counters c;
            for (uint64_t i = 0; i < cases; ++i)
            {
                const Kind kind = pickKind();
                randomise(f);
                f.sp = kStackLow + 0x200u + 16u * below(32);
                setLow(f.ctx, 29, f.sp);
                setLow(f.ctx, 31, 0x200000u + 4u * below(1000));
                float x;
                switch (below(8))
                {
                case 0: x = uniform(-0.8f, 0.8f); break;
                case 1: x = uniform(-8.0f, 8.0f); break;
                case 2: x = uniform(-100000.0f, 100000.0f); break;
                case 3: x = std::bit_cast<float>(0x3F490FD8u + below(5) - 2u) * (below(2) ? 1.0f : -1.0f); break; // the edge of the direct range
                case 4: x = std::bit_cast<float>(0x4A800000u + below(5) - 2u) * (below(2) ? 1.0f : -1.0f); break; // the edge of the reduction
                case 5: x = uniform(-4194304.0f, 4194304.0f); break;
                case 6: x = kind == kNormal ? uniform(-3.2f, 3.2f) : special(); break;
                default: x = (below(2) ? 1.0f : -1.0f) * static_cast<float>(1 + below(2000)) * (kPiF * 0.5f) * (below(4) ? 1.0f : 1.0000001f); break; // the quadrant edges
                }
                f.ctx.f[12] = x;
                f.ctx.pc = 0x53B178u;
                runCase("sin", sine, &sineNative, f, kCallF0, true, kind, c, ramA, ramB, i);
            }
            report("sine 0x53B178 / guestSine", c);
            differed += c.differed;
        }
        if (has("node"))
        {
            Counters c;
            for (uint64_t i = 0; i < cases; ++i)
            {
                const Kind kind = pickKind();
                makeNodeCase(f, kind);
                runCase("node", node, &gtasa::eenative::anim::animNode, f, kCall, true, kind, c, ramA, ramB, i);
            }
            report("anim node 0x105BA0 / animNode", c);
            std::printf("    of the native runs %llu took the slerp's vector path\n", static_cast<unsigned long long>(c.slerps));
            differed += c.differed;
        }
#ifdef ANIM_HAVE_BLEND
        if (has("blend"))
            differed += runBlend(cases, blend, f, ramA, ramB);
#endif
        (void)blend;
        std::printf("anim_native_test: %s\n", differed ? "DIFFERENCES" : "all the same");
        if (benchmark && !differed && fn.fastNode)
            return bench(table, base, fastEntries, fn);
        return differed ? 1 : 0;
    }
}

namespace anim_test
{
    template <typename F>
    inline double timeIt(uint64_t calls, F &&body)
    {
        double best = 1e30;
        for (int round = 0; round < 5; ++round)
        {
            const auto began = std::chrono::steady_clock::now();
            for (uint64_t i = 0; i < calls; ++i)
                body(i);
            const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - began).count() / static_cast<double>(calls);
            best = std::min(best, ns);
        }
        return best;
    }

    inline int bench(Function *table, uint32_t base, const std::vector<Entry> &fastEntries, const Functions &fn)
    {
        constexpr uint64_t kCalls = 600000;
        std::printf("microbenchmark (ns per call, best of 5 rounds of %llu; the registers the caller sets are included in both):\n", static_cast<unsigned long long>(kCalls));
        // ---- quat: 64 matrices ----
        {
            Fixture f;
            f.ram.fill();
            randomContext(f.ctx);
            std::vector<uint32_t> at;
            for (int i = 0; i < 64; ++i)
            {
                const uint32_t a1 = 0x1000u + 0x40u * i, a0 = 0x2000u + 0x40u * i;
                float q[4];
                unitQuat(q, kNormal);
                storeQuat(f.ram, a1, q);
                for (int k = 0; k < 3; ++k)
                    f.ram.putf(a1 + 0x10u + 4u * k, uniform(-100.0f, 100.0f));
                at.push_back(a0 | (a1 << 16));
            }
            const auto call = [&](Function g, bool hook, uint64_t i) {
                rig::callsLeft = 1 << 30;
                rig::clock.cycle = rig::clock.fedCycle = 0u;
                rig::clock.sliceEnd = ~0ull >> 2;
                const uint32_t v = at[i & 63u];
                setLow(f.ctx, 4, v & 0xFFFFu);
                setLow(f.ctx, 5, v >> 16);
                setLow(f.ctx, 31, 0x200000u);
                f.ctx.pc = 0x10E8D0u;
                if (hook && gtasa::eenative::anim::quatMatrix(f.ram.bytes.data(), &f.ctx, g_runtime))
                    return;
                g(f.ram.bytes.data(), &f.ctx, g_runtime);
            };
            const double plain = timeIt(kCalls, [&](uint64_t i) { call(fn.quat, false, i); });
            const double fast = timeIt(kCalls, [&](uint64_t i) { call(fn.fastQuat, false, i); });
            const double ours = timeIt(kCalls, [&](uint64_t i) { call(fn.fastQuat, true, i); });
            std::printf("  quat matrix 0x10E8D0: converted %.1f ns, second version (the game's) %.1f ns, C++ %.1f ns (%.2fx of the game's)\n", plain, fast, ours, fast / ours);
        }
        // ---- node: 8 nodes, three weights each ----
        for (const Function entry : {fn.fastNode})
        {
            (void)entry;
            Fixture f;
            f.ram.fill();
            randomContext(f.ctx);
            Node nodes[8];
            for (uint32_t i = 0; i < 8; ++i)
            {
                nodes[i] = makeNode(f.ram, kNormal, i);
                f.ram.putf(nodes[i].info + 0x24, 0.0f); // the clock does not run down
                f.ram.putf(nodes[i].info + 0x14, 1.0f);
                f.ram.putf(nodes[i].assoc + 0xC, 40.0f);
                if (!nodes[i].rotation)
                    f.ram.put<uint16_t>(nodes[i].hier + 4, static_cast<uint16_t>(f.ram.bytes[nodes[i].hier + 4] | 1u));
            }
            f.sp = kStackLow + 0x200u;
            setLow(f.ctx, 29, f.sp);
            const auto call = [&](bool ours, uint64_t i, Function g) {
                rig::callsLeft = 1 << 30;
                rig::clock.cycle = rig::clock.fedCycle = 0u;
                rig::clock.sliceEnd = ~0ull >> 2;
                setLow(f.ctx, 4, nodes[i & 7u].assoc);
                setLow(f.ctx, 5, f.sp + 0x90u);
                setLow(f.ctx, 6, f.sp + 0x60u);
                setLow(f.ctx, 31, 0x200000u);
                f.ctx.f[12] = 0.5f + 0.1f * static_cast<float>((i >> 3) & 3u);
                f.ctx.pc = 0x105BA0u;
                if (ours && gtasa::eenative::anim::animNode(f.ram.bytes.data(), &f.ctx, g_runtime))
                    return;
                g(f.ram.bytes.data(), &f.ctx, g_runtime);
            };
            const auto run = [&](Function g, bool ours, const std::vector<Entry> &entries) {
                for (const Entry &e : entries)
                    table[(e.address - base) >> 2] = e.fn;
                return timeIt(kCalls, [&](uint64_t i) { call(ours, i, g); });
            };
            // the nodes taken by the native version
            uint32_t native = 0;
            for (uint32_t i = 0; i < 8; ++i)
            {
                Fixture t = f;
                setLow(t.ctx, 4, nodes[i].assoc);
                setLow(t.ctx, 5, f.sp + 0x90u);
                setLow(t.ctx, 6, f.sp + 0x60u);
                setLow(t.ctx, 31, 0x200000u);
                t.ctx.f[12] = 0.7f;
                native += gtasa::eenative::anim::animNode(t.ram.bytes.data(), &t.ctx, g_runtime);
            }
            std::vector<Entry> plainEntries, fastOnly;
            for (const Entry &e : fastEntries)
                fastOnly.push_back(e);
            const double fast = run(fn.fastNode, false, fastOnly);
            const double ours = run(fn.fastNode, true, fastOnly);
            std::printf("  anim node 0x105BA0 (%u of 8 nodes native, positions %s rotations): second versions (the game's) %.1f ns, C++ %.1f ns (%.2fx of the game's)\n", native,
                        "and", fast, ours, fast / ours);
            // ---- blend: 4 blends of 5 nodes each (a character's pose: the idle, a walk and the two arms ..) ----
            if (fn.fastBlend)
            {
                const uint32_t blends = 4, per = 5, list = 0x0E00u, object = kSpr + 0x10u, output = 0x0D00u, gp = 0x0F00u;
                f.ram.put<uint32_t>(gp + 0xB0, 0x0F40u);
                f.ram.put<uint32_t>(0x0F40u + 0xC, 0u);
                for (uint32_t b = 0; b < blends; ++b)
                {
                    f.ram.put<uint8_t>(object + 24u * b, 0u);
                    f.ram.put<uint32_t>(object + 24u * b + 0x10, output + 0x40u * b);
                    for (uint32_t k = 0; k < per; ++k)
                        f.ram.put<uint32_t>(list + 0x40u * b + 4u + 4u * k, nodes[(b + k) & 7u].assoc);
                    f.ram.put<uint32_t>(list + 0x40u * b + 4u + 4u * per, 0u);
                    f.ram.put<uint32_t>(list + 0x40u * b, 1u);
                }
                f.ram.toRig(); // (the blends live in the scratchpad, as the game's do)
                setLow(f.ctx, 28, gp);
                // the list's pointers are moved on by 0x18 each call: put them back for each call
                const auto reset = [&](uint32_t b) {
                    for (uint32_t k = 0; k < per; ++k)
                        f.ram.put<uint32_t>(list + 0x40u * b + 4u + 4u * k, nodes[(b + k) & 7u].assoc);
                };
                const auto callBlend = [&](bool ours, uint64_t i, Function g) {
                    rig::callsLeft = 1 << 30;
                    rig::clock.cycle = rig::clock.fedCycle = 0u;
                    rig::clock.sliceEnd = ~0ull >> 2;
                    const uint32_t b = static_cast<uint32_t>(i & 3u);
                    reset(b);
                    setLow(f.ctx, 4, object + 24u * b);
                    setLow(f.ctx, 5, list + 0x40u * b);
                    setLow(f.ctx, 28, gp);
                    setLow(f.ctx, 29, f.sp);
                    setLow(f.ctx, 31, 0x200000u);
                    f.ctx.pc = 0x103080u;
                    if (ours && gtasa::eenative::anim::animBlend(f.ram.bytes.data(), &f.ctx, g_runtime, nullptr))
                        return;
                    g(f.ram.bytes.data(), &f.ctx, g_runtime);
                };
                const auto runBlendBench = [&](bool ours) {
                    for (const Entry &e : fastOnly)
                        table[(e.address - base) >> 2] = e.fn;
                    return timeIt(kCalls / 4, [&](uint64_t i) { callBlend(ours, i, fn.fastBlend); });
                };
                // the resetting of the list is in both
                bool all = true;
                for (uint32_t b = 0; b < blends; ++b)
                {
                    Fixture t = f;
                    for (uint32_t k = 0; k < per; ++k)
                        t.ram.put<uint32_t>(list + 0x40u * b + 4u + 4u * k, nodes[(b + k) & 7u].assoc);
                    setLow(t.ctx, 4, object + 24u * b);
                    setLow(t.ctx, 5, list + 0x40u * b);
                    setLow(t.ctx, 29, f.sp);
                    all = all && gtasa::eenative::anim::animBlend(t.ram.bytes.data(), &t.ctx, g_runtime, nullptr);
                }
                const double game = runBlendBench(false), mine = runBlendBench(true);
                std::printf("  anim blend 0x103080 (4 blends of 5 nodes, %s native): second versions (the game's) %.1f ns, C++ %.1f ns (%.2fx of the game's)\n",
                            all ? "all" : "not all", game, mine, game / mine);
            }
        }
        return 0;
    }
}
