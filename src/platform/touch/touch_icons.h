// [shared] TOUCHICONS: DiscTailor action icons for the on-screen buttons (icons/*.svg, see icons/CREDITS.md).
// Plain C++: finds a job's SVG (the player's own file first, then the built-in one) and draws it into an alpha bitmap.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace touch::icons
{
    // a control's job ("H-BRAKE") as its file name ("h_brake")
    std::string iconName(std::string_view label);
    // every built-in icon's name, in file name order
    const std::vector<std::string> &builtinNames();
    // <packDir>/<name>.svg where there is one that draws, else the built-in icon, into alpha (size x size).
    // false: no such icon.
    bool load(const std::string &name, const std::string &packDir, int size, std::vector<uint8_t> &alpha);
    // fills every <path d="..."> of the SVG (non-zero rule, anti-aliased), its viewBox fitted to size x size.
    // Shapes other than paths, transforms and colours are ignored. false: nothing drawn.
    bool rasterizeSvg(std::string_view svg, int size, std::vector<uint8_t> &alpha);
}
