// The native colour tree of the clothes builder (src/game/sa_clothes_colors.h) against the game's own machine code, which a small interpreter runs
// from the files of the player's disc. Built and fed by tools/clothes_colors_check.py. Two memories get the same pixels: in one the disc's code does
// everything, in the other ours adds and looks up and the disc's code does the rest, as in the game. Every answer and all of both memories must agree.
#include "game/sa_clothes_colors.h"
#include "game/sa_clothes_mix.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    constexpr uint32_t kRam = 32u << 20, kGp = 0x0066B0F0u, kStack = 0x01F00000u, kStop = 0x01F80000u, kIn = 0x01E00000u, kPalette = 0x70000000u;
    constexpr uint32_t kBegin = 0x894480u, kAdd = 0x8944E0u, kReduce = 0x8944D0u, kColours = 0x894510u, kFind = 0x894520u, kRoot = 0x8947A0u;
    const gtasa::clothescolors::Places kPlaces{0x894780u, kGp + 0x1A90u, kGp + 0x1A94u, kGp + 0x1A98u, kGp + 0x1A9Cu, 0x663000u, 0x88E9A0u, 0x88DE30u, 0x8947A0u, 0x8947CCu};

    uint32_t g_pc = 0;

    constexpr uint32_t kToRows = 0x355A60u, kToPixels = 0x356100u;
    // from where the two mixing functions have looked at their pictures to where they let go of them
    constexpr uint32_t kThreeFrom = 0x892F58u, kThreeTo = 0x89380Cu, kFourFrom = 0x8939A8u, kFourTo = 0x8943ECu;

    [[noreturn]] void broken(const char *what, uint32_t a, uint32_t b)
    {
        std::printf("at %08x: ", g_pc);
        std::printf("BROKEN %s %08x %08x\n", what, a, b);
        std::exit(2);
    }

    struct Machine
    {
        std::vector<uint8_t> ram = std::vector<uint8_t>(kRam), pad = std::vector<uint8_t>(0x4000);
        uint64_t r[32] = {}, hi = 0, lo = 0;
        uint64_t upper[32] = {}; // of a 128 bit register, for lq and sq
        float f[32] = {};
        bool condition = false, native = false;
        uint64_t steps = 0;

        uint8_t *at(uint32_t a, uint32_t n)
        {
            if ((a >> 28) == 7u && (a & 0x0FFFFFFFu) + n <= pad.size())
                return pad.data() + (a & 0x3FFFu);
            if (a > kRam - n)
                broken("address", a, n);
            return ram.data() + a;
        }
        template <class T>
        T rd(uint32_t a)
        {
            T v;
            std::memcpy(&v, at(a, sizeof v), sizeof v);
            return v;
        }
        template <class T>
        void wr(uint32_t a, T v) { std::memcpy(at(a, sizeof v), &v, sizeof v); }
        void word(int k, uint32_t v)
        {
            if (k)
                r[k] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v)));
        }
        void set(int k, uint64_t v)
        {
            if (k)
                r[k] = v;
        }

        // what restOfLoop() and changeOrder() ask of a console
        uint32_t reg(int k) const { return static_cast<uint32_t>(r[k]); }
        void setReg(int k, uint32_t v) { word(k, v); }
        float weight(int k) const { return f[22 - k]; }
        uint8_t *span(uint32_t a, uint32_t n) { return at(a, n); }
        static float mul(float a, float b) { return a * b; }
        static float add(float a, float b) { return a + b; }
        static int32_t whole(float a) { return static_cast<int32_t>(a); }
        uint64_t loops = 0, orders = 0;

        uint32_t call(uint32_t pc, uint32_t a0 = 0, uint32_t a1 = 0)
        {
            word(4, a0), word(5, a1), word(28, kGp), word(29, kStack), word(31, kStop);
            return go(pc, kStop);
        }
        uint32_t go(uint32_t pc, uint32_t stop)
        {
            uint32_t next = pc + 4u;
            while (pc != stop)
            {
                if (native && (pc == kToRows || pc == kToPixels) && gtasa::clothescolors::changeOrder(*this, reg(4), pc == kToRows))
                {
                    ++orders;
                    pc = reg(31), next = pc + 4u;
                    continue;
                }
                if (native && (pc == kAdd || pc == kFind))
                {
                    gtasa::clothescolors::Tree tree(ram.data(), kRam - 1u, pad.data(), kPlaces);
                    if (!tree.fits())
                        broken("the tables do not fit", 0, 0);
                    const uint32_t colour = static_cast<uint32_t>(r[4]);
                    uint32_t v = 0;
                    int done = 0;
                    for (const gtasa::clothescolors::Loop &loop : gtasa::clothescolors::kLoops)
                        if (loop.back == reg(31) && loop.adds == (pc == kAdd))
                            done = gtasa::clothescolors::restOfLoop(*this, tree, loop, v), loops += done > 0;
                    if (done < 0)
                        broken("a loop found no number", colour, 0);
                    if (done)
                        ;
                    else if (pc == kAdd)
                        v = tree.add(colour);
                    else if (!tree.find(colour, v))
                        broken("not found", colour, 0);
                    word(2, v);
                    pc = static_cast<uint32_t>(r[31]), next = pc + 4u;
                    continue;
                }
                const uint32_t now = g_pc = pc, after = next + 4u;
                pc = next, next = after;
                if (!one(now, pc, next))
                    pc = next, next = pc + 4u; // a "likely" branch not taken leaves its delay slot out
                ++steps;
            }
            return static_cast<uint32_t>(r[2]);
        }

        // one instruction. `slot` is the next one's address, `target` that of the one after it. False: leave the next one out
        bool one(uint32_t pc, uint32_t slot, uint32_t &target)
        {
            const uint32_t c = rd<uint32_t>(pc), op = c >> 26, fn = c & 63u;
            const int s = (c >> 21) & 31, t = (c >> 16) & 31, d = (c >> 11) & 31, sh = (c >> 6) & 31;
            const int32_t si = static_cast<int16_t>(c);
            const uint32_t ui = c & 0xFFFFu, ea = static_cast<uint32_t>(r[s]) + static_cast<uint32_t>(si);
            const auto w = [this](int k) { return static_cast<uint32_t>(r[k]); };
            const auto n = [this](int k) { return static_cast<int64_t>(r[k]); };
            const auto branch = [&](bool take, bool likely) {
                if (take)
                    target = slot + (static_cast<uint32_t>(si) << 2);
                return take || !likely;
            };
            const auto bits = [this](int k) {
                uint32_t v;
                std::memcpy(&v, &f[k], 4);
                return v;
            };
            const auto setBits = [this](int k, uint32_t v) { std::memcpy(&f[k], &v, 4); };
            const auto product = [&](uint64_t v) {
                lo = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v)));
                hi = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(v >> 32)));
                set(d, lo);
            };
            switch (op)
            {
            case 0:
                switch (fn)
                {
                case 0: return word(d, w(t) << sh), true;
                case 2: return word(d, w(t) >> sh), true;
                case 3: return word(d, static_cast<uint32_t>(static_cast<int32_t>(w(t)) >> sh)), true;
                case 4: return word(d, w(t) << (w(s) & 31u)), true;
                case 6: return word(d, w(t) >> (w(s) & 31u)), true;
                case 7: return word(d, static_cast<uint32_t>(static_cast<int32_t>(w(t)) >> (w(s) & 31u))), true;
                case 8: return target = w(s), true;
                case 9: return target = w(s), word(d, slot + 4u), true;
                case 10: return (r[t] == 0 ? set(d, r[s]) : void()), true;
                case 11: return (r[t] != 0 ? set(d, r[s]) : void()), true;
                case 15: return true; // sync
                case 16: return set(d, hi), true;
                case 18: return set(d, lo), true;
                case 24: return product(static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(w(s))) * static_cast<int32_t>(w(t)))), true;
                case 25: return product(static_cast<uint64_t>(w(s)) * w(t)), true;
                case 26:
                    if (!w(t))
                        broken("division by nothing", pc, 0);
                    lo = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(w(s)) / static_cast<int32_t>(w(t))));
                    hi = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(w(s)) % static_cast<int32_t>(w(t))));
                    return true;
                case 32: case 33: return word(d, w(s) + w(t)), true;
                case 34: case 35: return word(d, w(s) - w(t)), true;
                case 36: return set(d, r[s] & r[t]), true;
                case 37: return set(d, r[s] | r[t]), true;
                case 38: return set(d, r[s] ^ r[t]), true;
                case 39: return set(d, ~(r[s] | r[t])), true;
                case 42: return set(d, n(s) < n(t)), true;
                case 43: return set(d, r[s] < r[t]), true;
                case 45: upper[d] = d ? 0 : upper[d]; return set(d, r[s] + r[t]), true;
                case 47: return set(d, r[s] - r[t]), true;
                case 56: return set(d, r[t] << sh), true;
                case 58: return set(d, r[t] >> sh), true;
                case 60: return set(d, r[t] << (32 + sh)), true;
                case 62: return set(d, r[t] >> (32 + sh)), true;
                case 63: return set(d, static_cast<uint64_t>(n(t) >> (32 + sh))), true;
                }
                break;
            case 1:
                switch (t)
                {
                case 0: return branch(n(s) < 0, false);
                case 1: return branch(n(s) >= 0, false);
                case 2: return branch(n(s) < 0, true);
                case 3: return branch(n(s) >= 0, true);
                }
                break;
            case 2: return target = (slot & 0xF0000000u) | (c & 0x03FFFFFFu) << 2, true;
            case 3: return target = (slot & 0xF0000000u) | (c & 0x03FFFFFFu) << 2, word(31, slot + 4u), true;
            case 4: return branch(r[s] == r[t], false);
            case 5: return branch(r[s] != r[t], false);
            case 6: return branch(n(s) <= 0, false);
            case 7: return branch(n(s) > 0, false);
            case 20: return branch(r[s] == r[t], true);
            case 21: return branch(r[s] != r[t], true);
            case 22: return branch(n(s) <= 0, true);
            case 23: return branch(n(s) > 0, true);
            case 8: case 9: return word(t, w(s) + static_cast<uint32_t>(si)), true;
            case 10: return set(t, n(s) < si), true;
            case 11: return set(t, r[s] < static_cast<uint64_t>(static_cast<int64_t>(si))), true;
            case 12: return set(t, r[s] & ui), true;
            case 13: return set(t, r[s] | ui), true;
            case 14: return set(t, r[s] ^ ui), true;
            case 15: return word(t, ui << 16), true;
            case 17:
                if (s == 0)
                    return word(t, bits(d)), true;
                if (s == 4)
                    return setBits(d, w(t)), true;
                if (s == 8)
                    return branch((t & 1) ? condition : !condition, (t & 2) != 0);
                if (s == 20 && fn == 32)
                    return f[sh] = static_cast<float>(static_cast<int32_t>(bits(d))), true;
                if (s == 16)
                    switch (fn)
                    {
                    case 0: return f[sh] = f[d] + f[t], true;
                    case 1: return f[sh] = f[d] - f[t], true;
                    case 2: return f[sh] = f[d] * f[t], true;
                    case 3: return f[sh] = f[d] / f[t], true;
                    case 6: return f[sh] = f[d], true;
                    case 36: return setBits(sh, static_cast<uint32_t>(static_cast<int32_t>(f[d]))), true;
                    case 52: return condition = f[d] < f[t], true;
                    case 54: return condition = f[d] <= f[t], true;
                    }
                break;
            case 25: return set(t, r[s] + static_cast<uint64_t>(static_cast<int64_t>(si))), true;
            case 28:
                if (fn == 24) // mult1: a product beside hi and lo
                    return set(d, static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(w(s) * w(t))))), true;
                break;
            case 30: return set(t, rd<uint64_t>(ea & ~15u)), upper[t] = t ? rd<uint64_t>((ea & ~15u) + 8u) : 0u, true;
            case 31: return wr<uint64_t>(ea & ~15u, r[t]), wr<uint64_t>((ea & ~15u) + 8u, upper[t]), true;
            case 32: return set(t, static_cast<uint64_t>(static_cast<int64_t>(rd<int8_t>(ea)))), true;
            case 33: return set(t, static_cast<uint64_t>(static_cast<int64_t>(rd<int16_t>(ea)))), true;
            case 35: return word(t, rd<uint32_t>(ea)), true;
            case 36: return set(t, rd<uint8_t>(ea)), true;
            case 37: return set(t, rd<uint16_t>(ea)), true;
            case 39: return set(t, rd<uint32_t>(ea)), true;
            case 55: return set(t, rd<uint64_t>(ea)), true;
            case 40: return wr<uint8_t>(ea, static_cast<uint8_t>(w(t))), true;
            case 41: return wr<uint16_t>(ea, static_cast<uint16_t>(w(t))), true;
            case 43: return wr<uint32_t>(ea, w(t)), true;
            case 63: return wr<uint64_t>(ea, r[t]), true;
            case 49: return setBits(t, rd<uint32_t>(ea)), true;
            case 57: return wr<uint32_t>(ea, bits(t)), true;
            }
            broken("an instruction the interpreter does not know", pc, c);
        }
    };

    std::vector<uint8_t> discFile(const std::string &path)
    {
        std::vector<uint8_t> out;
        FILE *f = std::fopen(path.c_str(), "rb");
        if (!f)
            broken(path.c_str(), 0, 0);
        std::fseek(f, 0, SEEK_END);
        out.resize(static_cast<size_t>(std::ftell(f)));
        std::fseek(f, 0, SEEK_SET);
        if (!out.empty() && std::fread(out.data(), 1, out.size(), f) != out.size())
            broken("cannot read", 0, 0);
        std::fclose(f);
        return out;
    }

    // the memories agree, the stack that nobody uses any more aside
    bool machinesAgree(const Machine &a, const Machine &b, uint32_t &where)
    {
        constexpr uint32_t kFrom = kStack - 0x4000u;
        if (std::memcmp(a.pad.data(), b.pad.data(), a.pad.size()) == 0 && std::memcmp(a.ram.data(), b.ram.data(), kFrom) == 0 &&
            std::memcmp(a.ram.data() + kStack, b.ram.data() + kStack, kRam - kStack) == 0)
            return true;
        for (where = 0; where < kRam && (a.ram[where] == b.ram[where] || (where >= kFrom && where < kStack)); ++where)
            ;
        if (where == kRam)
            for (where = 0; where < 0x4000u && a.pad[where] == b.pad[where]; ++where)
                ;
        return false;
    }

    // the two functions that mix three pictures, the second with a tattoo over them, between their looks at the pictures. mixes: {name[32], u32 line,
    // height, colours to keep, tattoo; f32 weights[3]; four palettes of 1024 bytes; four pictures of line * height indices}
    uint64_t mixesDiffer(Machine a, const std::string &path, uint64_t &many)
    {
        constexpr uint32_t kRaster = 0x01D00000u, kColours = 0x01D10000u, kPictures = 0x01A00000u, kApart = 0x20000u;
        const std::vector<uint8_t> mixes = discFile(path);
        Machine b = a;
        b.native = true;
        uint64_t wrong = 0;
        constexpr size_t kHead = 32u + 16u + 12u;
        for (size_t p = 0; p + kHead <= mixes.size(); ++many)
        {
            const std::string name(reinterpret_cast<const char *>(&mixes[p]), strnlen(reinterpret_cast<const char *>(&mixes[p]), 32));
            uint32_t n[4];
            float weights[3];
            std::memcpy(n, &mixes[p + 32u], sizeof n), std::memcpy(weights, &mixes[p + 48u], sizeof weights);
            const uint32_t size = n[0] * n[1];
            p += kHead;
            if (size > kApart || p + 4096u + 4u * static_cast<size_t>(size) > mixes.size())
                broken("the mixes end early", size, 0);
            for (Machine *m : {&a, &b})
            {
                m->call(kBegin, 0x100u);
                std::memcpy(m->ram.data() + kColours, &mixes[p], 4096u);
                for (uint32_t k = 0; k < 4u; ++k)
                    std::memcpy(m->ram.data() + kPictures + kApart * k, &mixes[p + 4096u + k * static_cast<size_t>(size)], size);
                m->wr<uint32_t>(kRaster + 16u, n[1]), m->wr<uint32_t>(kRaster + 24u, n[0]);
                const uint32_t base = kPictures, second = base + kApart, third = second + kApart, tattoo = third + kApart;
                m->word(28, kGp), m->word(29, kStack), m->word(21, kRaster);
                for (int k = 0; k < 3; ++k)
                    m->f[22 - k] = weights[k];
                m->wr<uint32_t>(kStack + 188u, kColours + 1024u), m->wr<uint32_t>(kStack + 184u, kColours + 2048u);
                if (n[3])
                {
                    m->word(23, base), m->word(18, base), m->word(19, second), m->word(22, third), m->word(30, tattoo);
                    m->wr<uint32_t>(kStack + 224u, second), m->wr<uint32_t>(kStack + 208u, third), m->wr<uint32_t>(kStack + 192u, tattoo);
                    m->wr<uint32_t>(kStack + 180u, kColours), m->wr<uint32_t>(kStack + 176u, kColours + 3072u), m->wr<uint32_t>(kStack + 296u, n[2]);
                    m->go(kFourFrom, kFourTo);
                }
                else
                {
                    m->word(17, base), m->word(16, base), m->word(19, second), m->word(22, second), m->word(18, third), m->word(23, third), m->word(30, kColours);
                    m->wr<uint32_t>(kStack + 232u, n[2]);
                    m->go(kThreeFrom, kThreeTo);
                }
            }
            p += 4096u + 4u * static_cast<size_t>(size);
            uint32_t where = 0;
            bool same = machinesAgree(a, b, where);
            for (const int k : {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30})
                same = same && a.r[k] == b.r[k];
            if (!same)
            {
                if (++wrong <= 5)
                    std::printf("DIFFERENT mix of %s%s: at %08x\n", name.c_str(), n[3] ? " with a tattoo" : "", where);
                for (int k = 0; k < 32; ++k)
                    b.r[k] = a.r[k];
                b.ram = a.ram, b.pad = a.pad;
            }
        }
        if (b.loops != 2u * many)
            broken("loops of ours", static_cast<uint32_t>(b.loops), static_cast<uint32_t>(many));
        return wrong;
    }

    // the order of 8 bit pixels, out of the console's and into it
    uint64_t ordersDiffer(Machine a, uint64_t &many)
    {
        constexpr uint32_t kRaster = 0x01D00000u, kPixels = 0x01A00000u;
        Machine b = a;
        b.native = true;
        uint64_t wrong = 0;
        uint32_t dice = 1;
        const auto roll = [&dice] { return dice = dice * 1664525u + 1013904223u, dice >> 8; };
        for (uint32_t width = 16u; width <= 512u; width += width < 64u ? 16u : width)
            for (uint32_t height = 4u; height <= 256u; height += height < 16u ? 4u : height)
                for (const uint32_t line : {width, 2u * width})
                    for (const uint32_t what : {kToRows, kToPixels})
                    {
                        std::vector<uint8_t> pixels(line * height + 64u);
                        for (uint8_t &one : pixels)
                            one = static_cast<uint8_t>(roll());
                        for (Machine *m : {&a, &b})
                        {
                            std::memcpy(m->ram.data() + kPixels, pixels.data(), pixels.size());
                            m->wr<uint32_t>(kRaster + 4u, kPixels), m->wr<uint32_t>(kRaster + 12u, width), m->wr<uint32_t>(kRaster + 16u, height), m->wr<uint32_t>(kRaster + 24u, line);
                            m->call(what, kRaster);
                        }
                        uint32_t where = 0;
                        ++many;
                        if (!machinesAgree(a, b, where) && ++wrong <= 5)
                            std::printf("DIFFERENT order: %u x %u, line %u, at %08x\n", width, height, line, where);
                    }
        if (b.orders != many)
            broken("orders of ours", static_cast<uint32_t>(b.orders), static_cast<uint32_t>(many));
        return wrong;
    }
}

// check MEMORY_IMAGE PIXELS EVERY MIXES: the 32 MB with the disc's code in place; pixels: {name[32], u32 how many, that many times r g b a}; all memory is
// compared after so many pixels, and after every step of the game's
int main(int argc, char **argv)
{
    if (argc < 5)
        return 2;
    Machine a;
    const std::vector<uint8_t> image = discFile(argv[1]), pixels = discFile(argv[2]);
    if (image.size() != kRam)
        broken("the memory image", static_cast<uint32_t>(image.size()), 0);
    a.ram = image;
    a.call(0x894700u), a.call(0x88E710u, kRoot); // the two objects' constructors
    Machine b = a;
    b.native = true;
    const uint32_t every = static_cast<uint32_t>(std::max(1, std::atoi(argv[3])));
    uint64_t textures = 0, added = 0, looked = 0, compared = 0, folds = 0, wrong = 0;
    double game = 0, ours = 0;
    const auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    for (size_t p = 0; p + 36u <= pixels.size();)
    {
        const std::string name(reinterpret_cast<const char *>(&pixels[p]), strnlen(reinterpret_cast<const char *>(&pixels[p]), 32));
        uint32_t many;
        std::memcpy(&many, &pixels[p + 32u], 4);
        p += 36u;
        if (p + 4u * static_cast<size_t>(many) > pixels.size())
            broken("the pixels end early", many, 0);
        const auto bad = [&](const char *what, uint32_t k, uint32_t x, uint32_t y) {
            std::printf("DIFFERENT %s: %s, pixel %u: the game's %08x, ours %08x\n", name.c_str(), what, k, x, y);
            ++wrong;
        };
        const auto memory = [&](const char *what, uint32_t k) {
            uint32_t where = 0;
            ++compared;
            if (!machinesAgree(a, b, where))
                return bad(what, k, where, where), false;
            return true;
        };
        a.call(kBegin, 0x100u), b.call(kBegin, 0x100u);
        bool fine = memory("the start", 0);
        // the pixels in pieces: a piece is timed for each, then compared
        std::vector<uint32_t> answers(every);
        for (int pass = 0; pass < 2 && fine; ++pass)
        {
            const uint32_t step = pass == 0 ? kAdd : kFind;
            for (uint32_t from = 0; from < many && fine; from += every)
            {
                const uint32_t to = std::min(many, from + every);
                const uint64_t taken = a.rd<uint32_t>(kRoot + 0x28u);
                const double t0 = now();
                for (uint32_t k = from; k < to; ++k)
                {
                    std::memcpy(a.ram.data() + kIn, &pixels[p + 4u * k], 4);
                    answers[k - from] = a.call(step, kIn);
                }
                const double t1 = now();
                for (uint32_t k = from; k < to && fine; ++k)
                {
                    std::memcpy(b.ram.data() + kIn, &pixels[p + 4u * k], 4);
                    if (const uint32_t v = b.call(step, kIn); v != answers[k - from])
                        bad(pass ? "the number of a colour" : "is the colour new", k, answers[k - from], v), fine = false;
                }
                game += t1 - t0, ours += now() - t1;
                (pass ? looked : added) += to - from;
                folds += taken != a.rd<uint32_t>(kRoot + 0x28u);
                fine = fine && memory(pass ? "memory while looking up" : "memory while adding", to);
            }
            if (pass == 0 && fine)
            {
                static constexpr uint32_t kWanted[] = {0x6Cu, 0xFFu, 0x3Cu}; // colours to keep: the builder asks for 0x6C
                const uint32_t room = 0x100u - kWanted[textures % 3u];
                a.call(kReduce, room), b.call(kReduce, room);
                a.call(kColours, kPalette), b.call(kColours, kPalette);
                fine = memory("the palette", many);
            }
        }
        if (!fine) // go on from the game's own state
            b.ram = a.ram, b.pad = a.pad;
        ++textures;
        p += 4u * static_cast<size_t>(many);
        if (wrong > 20)
            break;
    }
    std::printf("%llu pictures, %llu pixels added, %llu looked up, all memory compared %llu times, the room changed in %llu pieces: %llu different; the interpreter took %.1f s, with ours %.1f s\n",
                static_cast<unsigned long long>(textures), static_cast<unsigned long long>(added), static_cast<unsigned long long>(looked), static_cast<unsigned long long>(compared),
                static_cast<unsigned long long>(folds), static_cast<unsigned long long>(wrong), game, ours);
    uint64_t mixes = 0, orders = 0;
    const uint64_t wrongMixes = mixesDiffer(a, argv[4], mixes), wrongOrders = ordersDiffer(a, orders);
    std::printf("%llu mixed pictures, all memory and registers compared: %llu different; the order of the pixels, %llu sizes: %llu different\n", static_cast<unsigned long long>(mixes),
                static_cast<unsigned long long>(wrongMixes), static_cast<unsigned long long>(orders), static_cast<unsigned long long>(wrongOrders));
#ifdef CLOTHES_COLORS_BREAK // each of the three mistakes has to be seen
    return wrong && wrongMixes && wrongOrders ? 1 : 0;
#else
    return wrong || wrongMixes || wrongOrders || !textures || !mixes ? 1 : 0;
#endif
}
