// Synthetic exports with the same names the iOS pack loader looks up.
#include "ps2_runtime.h"

namespace
{
    int calls = 0;
    void probeFunction() { ++calls; }
}

extern "C"
{
    extern const char recomp_game_stamp[] = "recomp-game-pack format=1 abi=1 headers=abc123 game=probe";
    PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[] = {probeFunction};
    extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x1000;
    extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x1004;
    extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 1;
    int probeCalls() { return calls; }
}
