// [sa] Texture files for texture mods (docs/MODS.md "Textures"): the loose images a mod may ship in place of a named texture
// (PNG, TGA, DDS) and the layout of the console game's own texture dictionaries (PS2 .txd), so the textures the game uploads
// can be recognised by their bytes.
// No game code, no runtime: the unit test (tools/tests/teximage_test.cpp) builds it alone (with a zlib inflate).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sa::teximage
{
    struct Image
    {
        uint32_t width = 0, height = 0;
        std::vector<uint32_t> rgba; // R G B A bytes (little-endian word: A << 24 | B << 16 | G << 8 | R), alpha 0..255
        bool hasAlpha = false;      // any texel with alpha < 255
    };

    // PNG (8 / 16 bit, 1 / 2 / 4 / 8 bit grey and palette, not interlaced), TGA (true colour / grey / colour-mapped, plain or
    // RLE, 8 / 16 / 24 / 32 bit), DDS (DXT1 / 3 / 5, BC1-3 in a DX10 header, 32 / 24 bit RGB(A) by its masks; level 0).
    // The format is told by the content (TGA, which has no signature, by `nameHint`'s extension). Up to 8192 x 8192.
    bool decode(const uint8_t *data, size_t size, const std::string &nameHint, Image &out, std::string &err);
    // The size and format from the header only ("PNG", "TGA", "DDS"); false + err when it is not a readable image.
    bool probe(const uint8_t *data, size_t size, const std::string &nameHint, uint32_t &width, uint32_t &height, std::string &format,
               std::string &err);

    // A w x h copy of an image (box filter when smaller, bilinear when larger).
    void resample(const Image &in, uint32_t width, uint32_t height, Image &out);

    // One texture of a console (PS2) texture dictionary, as the game uploads it: the GIF image payloads of its level-0 pixels
    // and of its palette, as stored (the game sends them unchanged), offsets into the dictionary's bytes.
    struct Ps2Texture
    {
        std::string name, mask; // lowercase
        uint32_t width = 0, height = 0, depth = 0, psm = 0, rasterFormat = 0;
        size_t pixelOffset = 0, pixelBytes = 0; // level 0 (0 bytes: not found)
        size_t clutOffset = 0, clutBytes = 0;   // 0 bytes: no palette
        uint32_t mipLevels = 1;                 // IMAGE payloads of the pixel data (levels)
    };
    // The textures of a PS2 dictionary (platform 'PS2\0'); false: not a PS2 dictionary. Textures it cannot read are left out.
    bool listPs2Txd(const uint8_t *data, size_t size, std::vector<Ps2Texture> &out);
}
