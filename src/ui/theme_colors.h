// The F2/F5 overlay accents. RGB values are independent of the renderer so their contrast can be checked offline.
#pragma once

#include <cstddef>
#include <string_view>

namespace ui::theme
{
    struct TitleAccent
    {
        std::string_view id;
        unsigned accent, highlight, onAccent;
    };

    inline constexpr unsigned kOverlayPanelRgb = 0x120E16;
    inline constexpr unsigned kOverlayControlRgb = 0x2A2231;
    inline constexpr TitleAccent kTitleAccents[] = {
        {"sa",      0xFF8A2A, 0xFFB45C, 0x1E0F04},
        {"bully",   0xF6C454, 0xFFE19A, 0x1E1504},
        {"vcs",     0xB69CFF, 0x75DBF0, 0x160D23},
        {"lcs",     0xFF7065, 0xFFAA85, 0x260B0A},
        {"piglet",  0xFF83C1, 0xFFB5D9, 0x240D1B},
    };

    // Unknown titles retain San Andreas' original sunset colours.
    inline constexpr std::size_t titleAccentIndex(std::string_view id)
    {
        for (std::size_t i = 0; i < sizeof(kTitleAccents) / sizeof(kTitleAccents[0]); ++i)
            if (kTitleAccents[i].id == id)
                return i;
        return 0;
    }
}
