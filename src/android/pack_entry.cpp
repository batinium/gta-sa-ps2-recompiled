// [android] The game pack's one entry point (pack_abi.h): compiled into libsa_game.so with the recompiled code, never
// into the APK. SA_PACK_ABI, SA_PACK_ELF_SHA1 and SA_PACK_SOURCE come from CMake / tools/android.py pack.
#include "android/pack_abi.h"

#include "ps2_runtime.h"

#include <type_traits>

#ifndef SA_PACK_ABI
#error "SA_PACK_ABI: the runtime interface id (CMakeLists.txt)"
#endif
#ifndef SA_PACK_ELF_SHA1
#define SA_PACK_ELF_SHA1 ""
#endif
#ifndef SA_PACK_SOURCE
#define SA_PACK_SOURCE "unknown"
#endif

static_assert(std::is_same_v<sa_pack::GuestFunction, PS2Runtime::RecompiledFunction>, "pack_abi.h: the guest function type");

#if defined(SA_PACK_HAVE_OVERLAYS)
// generated-sa/overlays/sa_overlay_registry.cpp, compiled into the pack with its namespace renamed (CMakeLists.txt): the
// runtime has sa_overlays:: functions of its own (pack_loader.cpp), which forward here
namespace sa_overlays_pack
{
    void install();
    void setActiveId(int id);
    bool setActiveByName(const char *name);
}
PS2Runtime::RecompiledFunction saOverlayLookup_cutscene(uint32_t address); // generated-sa/overlays/ovl_cutscene.cpp
static void *cutsceneFn(uint32_t address) { return reinterpret_cast<void *>(saOverlayLookup_cutscene(address)); }
#endif

extern "C" __attribute__((visibility("default"))) const sa_pack::Info *sa_pack_info()
{
    static const sa_pack::Info info = {
        sa_pack::kMagic,
        sa_pack::kFormat,
        sizeof(sa_pack::Info),
        SA_PACK_ABI,
        "sa",
        SA_PACK_ELF_SHA1,
        SA_PACK_SOURCE,
        g_ps2RecompiledFunctionTable,
        g_ps2RecompiledFunctionTableBase,
        g_ps2RecompiledFunctionTableEnd,
        g_ps2RecompiledFunctionTableSlotCount,
#if defined(SA_PACK_HAVE_OVERLAYS)
        &sa_overlays_pack::install,
        &sa_overlays_pack::setActiveId,
        &sa_overlays_pack::setActiveByName,
        &cutsceneFn,
#else
        nullptr,
        nullptr,
        nullptr,
        nullptr,
#endif
    };
    return &info;
}
