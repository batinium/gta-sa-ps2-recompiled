// [sa] The clothes builder's pixel loops (CLOTHES.NM): the thin, the fat and the muscular picture of a body part, and a tattoo over them, become one
// with a palette of its own. Four loops: each mixes a pixel and gives it to the colour tree (sa_clothes_colors.h), or asks the tree for its number. The
// game's loops stay; when one of them calls the tree for the first time, all that is left of it is done here and its counters are set to the last pixel,
// so the game ends the loop itself. And the order of a texture's 8 bit pixels in the console's memory (0x355A60 out of it, 0x356100 into it), which the
// library changes at every look at such a texture. Every byte is as the game leaves it: tools/clothes_colors_check.py runs both.
// Own disassembly 2026-12-23: loops at 0x892F70, 0x8932B8 (in 0x892E70), 0x8939C8, 0x893DA8 (in 0x893890).
#pragma once

#include "game/sa_addr.h"
#include "game/sa_clothes_colors.h"

#include <algorithm>
#include <array>

namespace gtasa::clothescolors
{
    // the four loops by the address their call of the tree comes back to; the registers with the places in the four pictures (base, two more, tattoo),
    // 0: that word of the stack; the registers' numbers as the console counts them
    struct Loop
    {
        uint32_t back;
        bool adds;
        int counter, base, second, third, tattoo; // registers, or (below 0) minus the word's place on the stack; tattoo 0: none
        uint32_t colour;                          // on the stack: the mixed pixel
        int basePalette;                          // register, or minus the place on the stack; the second's is at 188, the third's at 184, the tattoo's at 176
    };
    constexpr int kSizes = 21, kStackRegister = 29; // s5: the base raster, its height at 0x10 and the bytes of a line at 0x18
    constexpr Loop kLoops[] = {
        {gtasa::addr::look::kMixThreeAdded, true, 20, 17, 19, 18, 0, 236u, 30},
        {gtasa::addr::look::kMixThreeFound, false, 17, 16, 22, 23, 0, 236u, 30},
        {gtasa::addr::look::kMixTattooAdded, true, 20, 23, 19, 22, 30, 300u, -180},
        {gtasa::addr::look::kMixTattooFound, false, 16, 18, -224, -208, -192, 300u, -180},
    };

#ifdef CLOTHES_COLORS_BREAK // (the check's own check)
    constexpr int kTattooShift = 6;
    constexpr uint32_t kOrderSlip = 1;
#else
    constexpr int kTattooShift = 7;
    constexpr uint32_t kOrderSlip = 0;
#endif

    // Machine: uint32_t reg(int), void setReg(int, uint32_t), float weight(int 0 to 2) (f22, f21, f20), uint8_t *span(address, bytes) or null, and the
    // console's static float mul(a, b), add(a, b), int32_t whole(a).
    // 1: `answer` is that of the pixel the counters stand on now; 0: nothing done; -1: the tree has no answer for that pixel, the game has to ask
    template <class Machine>
    int restOfLoop(Machine &m, Tree &tree, const Loop &l, uint32_t &answer)
    {
        const uint32_t sp = m.reg(kStackRegister);
        uint8_t *stack = m.span(sp, 304u), *sizes = m.span(m.reg(kSizes), 28u);
        const uint8_t *table = m.span(gtasa::addr::look::kPaletteOrderTable, 16u);
        if (!stack || !sizes || !table)
            return 0;
        const auto word = [](const uint8_t *at) { uint32_t v; return std::memcpy(&v, at, 4), v; };
        const auto value = [&](int from) { return from > 0 ? m.reg(from) : word(stack + -from); };
        const uint32_t many = word(sizes + 24) * word(sizes + 16), at = m.reg(l.counter);
        if (many > 1u << 20 || at >= many)
            return 0;
        const uint32_t left = many - at;
        uint8_t *base = m.span(value(l.base), left);
        const uint8_t *second = m.span(value(l.second), left), *third = m.span(value(l.third), left), *tattoo = l.tattoo ? m.span(value(l.tattoo), left) : nullptr;
        const uint8_t *colours[4] = {m.span(value(l.basePalette), 1024u), m.span(word(stack + 188), 1024u), m.span(word(stack + 184), 1024u), l.tattoo ? m.span(word(stack + 176), 1024u) : nullptr};
        if (!base || !second || !third || !colours[0] || !colours[1] || !colours[2] || (l.tattoo && (!tattoo || !colours[3])))
            return 0;
        uint16_t entry[256];
        float part[3][256];
        for (uint32_t k = 0; k < 256u; ++k)
        {
            entry[k] = static_cast<uint16_t>(4u * (((k & 0xE7u) | word(table + 4u * (k >> 3 & 3u))) & 255u));
            for (int w = 0; w < 3; ++w)
                part[w][k] = Machine::mul(static_cast<float>(static_cast<int32_t>(k)), m.weight(w));
        }
        uint8_t *colour = stack + l.colour;
        const auto mix = [&](uint32_t k) {
            const uint8_t *a = colours[0] + entry[base[k]], *b = colours[1] + entry[second[k]], *c = colours[2] + entry[third[k]];
            uint8_t out[4] = {0, 0, 0, a[3]};
            for (int ch = 0; ch < 3; ++ch)
                out[ch] = static_cast<uint8_t>(Machine::whole(Machine::add(Machine::add(part[0][a[ch]], part[1][b[ch]]), part[2][c[ch]])));
            if (tattoo)
            {
                const uint8_t *over = colours[3] + entry[tattoo[k]];
                for (int ch = 0; ch < 3; ++ch)
                    out[ch] = static_cast<uint8_t>(out[ch] + ((over[3] * (over[ch] - out[ch])) >> kTattooShift));
            }
            std::memcpy(colour, out, 4);
        };
        uint32_t k = 0;
        bool found = true;
        for (;; ++k)
        {
            if (k) // the first one is there
                mix(k);
            if (l.adds)
                answer = tree.add(sp + l.colour);
            else
                found = tree.find(sp + l.colour, answer);
            if (!found || k + 1u == left)
                break;
            if (!l.adds)
                base[k] = static_cast<uint8_t>(answer); // (the last one the game writes)
        }
        m.setReg(l.counter, at + k);
        for (const int from : {l.base, l.second, l.third, l.tattoo})
            if (from > 0)
                m.setReg(from, m.reg(from) + k);
            else if (from < 0)
            {
                const uint32_t v = word(stack + -from) + k;
                std::memcpy(stack + -from, &v, 4);
            }
        return found ? 1 : -1;
    }

    // 0x355A60 (toRows) and 0x356100 of the raster at `raster`: its pixels at 4, width at 0xC, height at 0x10, bytes of a line at 0x18.
    // Four lines at a time; 64 pixels, 16 wide, lie in two pieces of 32 bytes two lines apart. False: nothing done, the game's own has to
    template <class Machine>
    bool changeOrder(Machine &m, uint32_t raster, bool toRows)
    {
        const uint8_t *r = m.span(raster, 0x1Cu);
        if (!r)
            return false;
        const auto word = [r](uint32_t at) { uint32_t v; return std::memcpy(&v, r + at, 4), v; };
        const uint32_t pixels = word(4u), width = word(0xCu), height = word(0x10u), line = word(0x18u);
        if ((pixels | width | line) & 15u || height & 3u || width < 16u || width > 1024u || height < 4u || height > 1024u || line < width || line > 4096u)
            return false;
        uint8_t *all = m.span(pixels, line * height);
        if (!all || (r < all + line * height && r + 0x1C > all))
            return false;
        static const auto places = [] { // where each of the 64 lies in the four lines of 16, for lines 0 to 3 and 4 to 7 of eight
            std::array<std::array<uint16_t, 64>, 2> t{};
            for (uint32_t odd = 0; odd < 2u; ++odd)
                for (uint32_t k = 0; k < 64u; ++k)
                {
                    const uint32_t bits = (k & 2u) << 2 | (k & 4u) >> 2 | (k & 8u) >> 2 | (k & 16u) >> 2 | (k & 32u) >> 1;
                    const uint32_t p = bits ^ ((k & 1u) << 5 | ((k ^ odd ^ kOrderSlip) & 1u) << 2);
                    t[odd][k] = static_cast<uint16_t>((p >> 4) * 1024u + (p & 15u));
                }
            return t;
        }();
        alignas(16) uint8_t rows[4096], piece[64];
        for (uint32_t y = 0; y < height; y += 4u)
        {
            uint8_t *lines = all + y * line;
            const auto &place = places[y >> 2 & 1u];
            if (!toRows)
                for (uint32_t row = 0; row < 4u; ++row)
                    std::memcpy(rows + 1024u * row, lines + row * line, width);
            for (uint32_t x = 0; x < width; x += 16u)
            {
                uint8_t *upper = lines + 2u * x, *lower = upper + 2u * line;
                if (toRows)
                {
                    std::memcpy(piece, upper, 32), std::memcpy(piece + 32, lower, 32);
                    for (uint32_t k = 0; k < 64u; ++k)
                        rows[x + place[k]] = piece[k];
                }
                else
                {
                    for (uint32_t k = 0; k < 64u; ++k)
                        piece[k] = rows[x + place[k]];
                    std::memcpy(upper, piece, 32), std::memcpy(lower, piece + 32, 32);
                }
            }
            if (toRows)
                for (uint32_t row = 0; row < 4u; ++row)
                    std::memcpy(lines + row * line, rows + 1024u * row, width);
        }
        return true;
    }
}
