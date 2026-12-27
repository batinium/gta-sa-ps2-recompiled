// [sa] src/game/sa_fontfill.h: blank glyph cells of a mod's font sheet take the game's own. sa_fontwidth.h: widths of wider glyphs.
#include "game/sa_fontfill.h"
#include "game/sa_fontwidth.h"

#include <cstdio>

namespace ff = sa::fontfill;

int main()
{
    constexpr uint32_t W = 512, H = 512, kWhite = 0xFFFFFFFFu, kRed = 0xFF0000FFu;
    std::vector<uint32_t> disc(W * H, 0), mod(W * H, 0);
    const auto box = [](std::vector<uint32_t> &s, uint32_t col, uint32_t row, uint32_t w, uint32_t h, uint32_t colour) {
        const ff::Cell c(W, H, col, row);
        for (uint32_t y = c.y0; y < std::min(c.y0 + h, c.y1); ++y)
            for (uint32_t x = c.x0; x < c.x0 + w; ++x)
                s[size_t(y) * W + x] = colour;
    };
    const auto at = [](const std::vector<uint32_t> &s, uint32_t col, uint32_t row) { return s[size_t(ff::Cell(W, H, col, row).y0) * W + ff::Cell(W, H, col, row).x0]; };
    box(disc, 1, 0, 20, 20, kWhite), box(disc, 2, 0, 20, 20, kWhite), box(disc, 3, 0, 20, 20, kWhite);
    box(disc, ff::kStarCol, ff::kStarRow, 28, 30, kWhite);
    box(disc, 4, 12, 20, 20, kWhite); // the last, cut row
    box(mod, 2, 0, 10, 10, kRed);     // the mod's own glyph: kept
    box(mod, 3, 0, 2, 3, kRed);       // a few texels of a neighbour: blank
    box(mod, 5, 0, 10, 10, kRed);     // only in the mod: kept
    box(mod, ff::kStarCol, ff::kStarRow, 10, 30, kRed); // a bracket
    int bad = 0;
    const auto check = [&](bool ok, const char *what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what), bad += !ok; };
    std::vector<uint32_t> other = mod;
    const uint32_t n = ff::fillBlankCells(mod, disc, W, H, true);
    check(n == 4, "four cells taken (two blank, one bracket, one in the last row)");
    check(at(mod, 1, 0) == kWhite && at(mod, 3, 0) == kWhite && at(mod, 4, 12) == kWhite, "blank cells take the disc's glyph");
    check(at(mod, 2, 0) == kRed && at(mod, 5, 0) == kRed, "the mod's glyphs stay");
    check(at(mod, ff::kStarCol, ff::kStarRow) == kWhite, "a narrow ']' takes the disc's star");
    check(ff::fillBlankCells(other, disc, W, H, false) == 3 && at(other, ff::kStarCol, ff::kStarRow) == kRed, "the second sheet keeps its ']'");
    check(ff::fillBlankCells(mod, disc, W, H / 2, true) == 0, "sizes that do not match: nothing");

    // widths (sa_fontwidth.h): cell i is column i % 16, row i / 16 (character 0x20 + i)
    namespace fw = sa::fontwidth;
    std::vector<uint32_t> sheet(W * H, 0);
    uint8_t game[fw::kGlyphs], out[fw::kGlyphs];
    std::fill(game, game + fw::kGlyphs, uint8_t(20));
    box(sheet, 1, 2, 32, 30, kWhite);  // 'A': fills the whole cell
    box(sheet, 2, 2, 21, 30, kWhite);  // 'B': one past the game's width: the game's design
    box(sheet, 3, 2, 14, 30, kWhite);  // 'C': narrower: never narrowed
    box(sheet, 4, 2, 1, 2, kWhite);    // 'D': a few texels of a neighbour: blank
    const auto shifted = [&](uint32_t col, uint32_t row, uint32_t from, uint32_t to) { // ink from x = from to to inside the cell
        const ff::Cell c(W, H, col, row);
        for (uint32_t y = c.y0; y < c.y1; ++y)
            for (uint32_t x = c.x0 + from; x < c.x0 + to; ++x)
                sheet[size_t(y) * W + x] = kWhite;
    };
    shifted(5, 2, 2, 28); // 'E': two texels of room on the left, ink to 28
    shifted(6, 2, 0, 26), shifted(6, 2, 29, 32); // 'F': its glyph to 26, then the next letter reaching in at the edge
    check(fw::widenToSheet(sheet.data(), W, H, game, out) == 3, "three glyphs wider than the game's");
    check(out[38] == 29, "ink of the next letter at the cell's edge is not the glyph's (26 + 3)");
    check(out[33] == 35, "a glyph as wide as the cell: its ink plus a gap of 3 (35)");
    check(out[34] == 20 && out[35] == 20 && out[36] == 20, "near the game's width, narrower or blank: the game's width");
    check(out[37] == 29, "room on the left: one past the ink (29)");
    std::vector<uint32_t> half(256 * 256, 0); // a 256-wide sheet: the units stay those of 512 (a cell is 32)
    for (uint32_t y = ff::Cell(256, 256, 1, 2).y0; y < ff::Cell(256, 256, 1, 2).y1; ++y)
        for (uint32_t x = 16; x < 32; ++x)
            half[size_t(y) * 256 + x] = kWhite;
    check(fw::widenToSheet(half.data(), 256, 256, game, out) == 1 && out[33] == 35, "a smaller sheet: the same widths");
    check(fw::widenToSheet(nullptr, W, H, game, out) == 0 && out[33] == 20, "no sheet: the game's widths");
    return bad ? 1 : 0;
}
