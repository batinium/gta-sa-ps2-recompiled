// A stand-in for the generated code of a game pack (tests/pack/run.py): a small function table and overlay registry
// with the generated code's names, compiled with the real src/android/pack_entry.cpp into a shared library. No disc
// code: the functions only record that they were called.
#include "ps2_runtime.h"

#include <atomic>

extern "C" int g_fakeCalls = 0;
extern "C" int g_fakeOverlay = -1;

static PS2_GUEST_CC void fakeFunction(uint8_t *, R5900Context *, PS2Runtime *)
{
    ++g_fakeCalls;
}

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0x100000u;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0x100040u;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 16u;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[16u] = {};

namespace
{
    struct Init
    {
        Init()
        {
            g_ps2RecompiledFunctionTable[0] = fakeFunction;
            g_ps2RecompiledFunctionTable[5] = fakeFunction;
        }
    } g_init;
}

// sa_overlay_registry.cpp's interface, under the name the pack build gives it (sa_overlays=sa_overlays_pack)
namespace sa_overlays_pack
{
    void install() { g_fakeOverlay = 0; }
    void setActiveId(int id) { g_fakeOverlay = id; }
    bool setActiveByName(const char *name) { g_fakeOverlay = name && name[0] == 'm' ? 1 : -2; return true; }
}
