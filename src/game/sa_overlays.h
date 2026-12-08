#pragma once
// [sa] Runtime dispatcher for GTA: San Andreas's 8 .NM overlays (generated-sa/overlays/sa_overlay_registry.cpp).

#include "ps2_runtime.h"

#include <cstdint>
#include <string>

namespace sa_overlays
{
    void install();
    void setActiveId(int id);
    bool setActiveByName(const char *name);
    // [sa] the name the game last loaded an overlay under ("init.nm"), "" when none is loaded (the hot reload puts it back after a call)
    std::string activeName();
    // [sa] the recompiled function of CUTSCENE.NM at `address` (nullptr when the build has no overlays; implemented in
    // sa_overrides.cpp, the one file built with them); for ps2_overlay::wrap
    PS2Runtime::RecompiledFunction cutsceneFunction(uint32_t address);
}
