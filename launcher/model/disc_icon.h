// The window / Dock / taskbar icon made from the player's own disc, at run time (docs/ICON.md). The game's save icon
// (DATA/ICONS/SAICON.ICN, a PS2 .ico) holds a 128 x 128 picture; it is read from the disc in memory, flipped upright and
// enlarged with a Lanczos filter. Nothing is written to disk and nothing of the disc is kept in the repository.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace discicon
{
    constexpr size_t kIcnSize = 65800; // a SAICON.ICN: header, 3D model, then the 128 x 128 ABGR1555 texture
    constexpr int kOutSize = 256;

    // The picture of a .ico file's bytes as kOutSize x kOutSize pixels, 0xAARRGGBB (alpha 255). False when the bytes
    // are not a SAICON.ICN.
    bool fromIcn(const std::vector<uint8_t> &icn, std::vector<uint32_t> &argb);

    // The same, read from the disc image at `iso`. False when there is no readable disc or no icon on it.
    bool fromDisc(const std::filesystem::path &iso, std::vector<uint32_t> &argb);
}
