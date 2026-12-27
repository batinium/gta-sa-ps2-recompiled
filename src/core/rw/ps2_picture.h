// The picture of a texture in a console (PS2) dictionary, for a drawer that wants plain RGBA (San Andreas' model drawer, the font sheets).
#pragma once

#include "core/rw/teximage.h"

namespace core::rw::teximage
{
    // Level 0 of `t` (listPs2Txd) as the game shows it, `d` / `size`: its dictionary. 4 / 8-bit through a 32-bit palette, or 32-bit; a
    // picture stored swizzled for the GS goes up as the 16 / 32-bit rectangle its upload names and is read back as indices.
    // Alpha 0..255. False: another layout.
    bool decodePs2(const uint8_t *d, size_t size, const Ps2Texture &t, Image &out);
}
