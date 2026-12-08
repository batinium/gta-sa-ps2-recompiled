#pragma once
// [sa] Optional secondary function lookup for dynamically loaded code overlays (e.g. GTA: SA's .NM files at 0x88d880).

#include "ps2_runtime.h"

#include <cstdint>

namespace ps2_overlay
{
    using LookupFn = PS2Runtime::RecompiledFunction (*)(uint32_t address);

    void setLookup(LookupFn fn);
    // [sa] calls that resolve to `original` (a function of a loaded overlay) go to `replacement` instead, which may call
    // `original` itself. Overlay code is not in the dense function table, so replaceFunction cannot hook it.
    bool wrap(PS2Runtime::RecompiledFunction original, PS2Runtime::RecompiledFunction replacement);
}
