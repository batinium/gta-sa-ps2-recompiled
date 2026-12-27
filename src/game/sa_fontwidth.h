// [sa] FONTWIDTH: letter widths for a mod's font sheet that comes without its own width table (fonts.dat). The game draws each
// letter as wide as its width table says and steps on by the same width; a sheet whose letters are wider than the game's (a
// display font that fills the whole cell) then lost its right side and the letters ran into each other (Dark Knight Begins'
// zone names). The width of each glyph is read from the sheet's alpha: the ink's right edge plus a gap, never narrower than the
// game's own width. Same grid as sa_fontfill.h (16 columns, rows 5/64 of the height). Width units: texels of a 512-wide sheet
// (a cell is 32). No game code (tests/fontfill).
#pragma once

#include "game/sa_fontfill.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sa::fontwidth
{
    constexpr uint32_t kGlyphs = 208;  // proportional values per font: characters 0x20 on, the whole sheet (13 rows of 16)
    constexpr uint32_t kCellUnits = 32; // a cell's width in the table's units
    constexpr uint8_t kMost = 40;       // never wider than this (the game's widest, the wanted star, is 35)

    // The right end of a cell's own glyph: ink that touches the cell's right edge, after a gap of 2 or more empty columns and no
    // wider than 2/5 of the cell, is the next letter reaching into this cell (a sheet whose letters do not sit on the grid) and
    // is not counted. `lo` .. `hi`: the inked columns.
    inline uint32_t glyphEnd(const uint32_t *rgba, uint32_t width, const fontfill::Cell &c, uint32_t lo, uint32_t hi)
    {
        const auto inked = [&](uint32_t x) {
            for (uint32_t y = c.y0; y < c.y1; ++y)
                if ((rgba[size_t(y) * width + x] >> 24) >= 64u)
                    return true;
            return false;
        };
        if (hi != c.x1 || hi <= lo)
            return hi;
        uint32_t x = hi;
        while (x > lo && inked(x - 1))
            --x; // x: where the run at the edge starts
        const uint32_t run = hi - x;
        uint32_t gap = 0;
        while (x > lo && !inked(x - 1))
            --x, ++gap;
        return x > lo && gap >= 2 && run * 5u <= (c.x1 - c.x0) * 2u ? x : hi;
    }

    // `rgba`: the mod's sheet as the mod has it (before blank cells take the game's glyphs), alpha 0..255. `game`: the game's
    // widths of that font, `out` gets them with the mod's wider glyphs widened. A cell with ink on under 1 % of it is blank (a
    // neighbour's glyph reaching into it) and keeps the game's width. Returns how many widths grew.
    inline uint32_t widenToSheet(const uint32_t *rgba, uint32_t width, uint32_t height, const uint8_t *game, uint8_t *out)
    {
        std::copy(game, game + kGlyphs, out);
        if (!rgba || width < 64 || height < 64)
            return 0;
        uint32_t grown = 0;
        for (uint32_t i = 0; i < kGlyphs; ++i)
        {
            const fontfill::Cell c(width, height, i % fontfill::kCols, i / fontfill::kCols);
            if (!c.area())
                continue;
            uint32_t n = 0, lo = c.x1, hi = c.x0;
            for (uint32_t y = c.y0; y < c.y1; ++y)
                for (uint32_t x = c.x0; x < c.x1; ++x)
                    if ((rgba[size_t(y) * width + x] >> 24) >= 64u)
                        ++n, lo = std::min(lo, x), hi = std::max(hi, x + 1);
            if (n * 100u < c.area())
                continue;
            hi = glyphEnd(rgba, width, c, lo, hi);
            const uint32_t cw = c.x1 - c.x0;
            const uint32_t left = (lo - c.x0) * kCellUnits / cw, right = ((hi - c.x0) * kCellUnits + cw - 1) / cw;
            // the game's own letters: about a texel of room on the left, the width one past the ink (a round letter reaches a
            // texel or two past it). A glyph within 2 of the game's width is the game's design and keeps it; a wider one gets
            // the ink plus a gap of at least 3 between letters
            if (right <= uint32_t(game[i]) + 2u)
                continue;
            const uint32_t want = std::min<uint32_t>(kMost, right + (left >= 2 ? 1u : 3u - left));
            if (want > game[i])
                out[i] = uint8_t(want), ++grown;
        }
        return grown;
    }
}
