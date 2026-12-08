#pragma once
// [gta-recomp] Calling a recompiled game function by its address from hooks: ps2GameFunction<address>(rdram, ctx, runtime)
// resolves the original recompiled function once (even after replaceFunction swapped a hook in).

#include "ps2_runtime.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

template <uint32_t Address>
PS2_GUEST_CC void ps2GameFunction(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    static const PS2Runtime::RecompiledFunction fn = [] {
        const PS2Runtime::RecompiledFunction found = ps2OriginalFunction(Address);
        if (!found)
        {
            std::fprintf(stderr, "[game] no recompiled function at 0x%08x\n", static_cast<unsigned>(Address));
            std::abort();
        }
        return found;
    }();
    fn(rdram, ctx, runtime);
}
