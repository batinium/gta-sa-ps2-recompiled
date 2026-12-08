// [android] The game pack's interface (docs/ANDROID.md "The game pack").
//
// The Android app is split in two:
//   - the APK's libmain.so: SDL3, the PS2Recomp runtime, the renderer, the platform layer, our game code (src/game,
//     which reaches the game only through guest addresses), the touch controls. Nothing in it comes from a disc.
//   - the game pack, libsa_game.so: the code recompiled from the player's own disc (generated-sa/ee, the VU1
//     microprograms, the .NM overlays). Built on the player's computer (tools/android.py pack, or the launcher's
//     "Prepare Android pack"), imported by the app into its private folder and opened with dlopen at start.
//
// The pack links against libmain.so (DT_NEEDED): its code calls the runtime directly. The runtime reaches the pack only
// through the one exported function below, sa_pack_info(), which describes the pack; the loader (pack_loader.cpp)
// checks it and hands its function table to the runtime (ps2xAttachGameTable).
//
// kFormat changes when this struct changes. The ABI id (SA_PACK_ABI) is a hash of the runtime's headers and this file,
// made by CMake for both libraries (CMakeLists.txt): a pack built from another version of the source is refused with
// a message instead of crashing on a changed struct.
#pragma once

#include "ps2_guest_cc.h"

#include <cstdint>
#include <cstring>
#include <string>

struct R5900Context;
class PS2Runtime;

namespace sa_pack
{
    constexpr uint32_t kMagic = 0x4B504153u; // "SAPK"
    constexpr uint32_t kFormat = 1u;
    constexpr const char *kEntrySymbol = "sa_pack_info";
    constexpr const char *kLibraryName = "libsa_game.so";

    using GuestFunction = void(PS2_GUEST_CC *)(uint8_t *, R5900Context *, PS2Runtime *); // PS2Runtime::RecompiledFunction

    struct Info
    {
        uint32_t magic;  // kMagic
        uint32_t format; // kFormat
        uint32_t size;   // sizeof(Info) as the pack saw it
        const char *abi;     // SA_PACK_ABI of the runtime the pack was built against
        const char *game;    // "sa"
        const char *elfSha1; // sha1 of the executable (SLUS_209.46) it was recompiled from
        const char *source;  // the source version it was built from (VERSION, commit): for the log
        // the recompiled EE code: a dense table of guest addresses, filled by the pack's own static initialiser
        GuestFunction *table;
        uint32_t tableBase, tableEnd, tableSlots;
        // the .NM code overlays (generated-sa/overlays/sa_overlay_registry.cpp), null when the pack has none
        void (*overlaysInstall)();
        void (*overlaysSetActiveId)(int);
        bool (*overlaysSetActiveByName)(const char *);
        // CUTSCENE.NM's recompiled function at a guest address (for ps2_overlay::wrap hooks), null when the pack has none
        void *(*overlayCutsceneFunction)(uint32_t);
    };

    using InfoFn = const Info *(*)();

    // Is `info` a pack this runtime can run? Empty when yes, else what is wrong (for the player).
    inline std::string check(const Info *info, const char *runtimeAbi, const char *expectedGame, const char *expectedElfSha1)
    {
        if (!info || info->magic != kMagic)
            return "this file is not a game pack";
        if (info->format != kFormat || info->size != sizeof(Info))
            return "the pack has another format (" + std::to_string(info->format) + ", this app reads " +
                   std::to_string(kFormat) + "): prepare it again with the same version as this app";
        if (!info->abi || std::strcmp(info->abi, runtimeAbi) != 0)
            return std::string("the pack was prepared for another version of the app (pack ") + (info->abi ? info->abi : "?") +
                   ", app " + runtimeAbi + "): prepare it again from the same version of the source as this app";
        if (!info->game || std::strcmp(info->game, expectedGame) != 0)
            return std::string("the pack is for another game (") + (info->game ? info->game : "?") + ")";
        if (!info->elfSha1 || std::strcmp(info->elfSha1, expectedElfSha1) != 0)
            return std::string("the pack was not made from GTA: San Andreas (USA, v1.03): its executable is ") +
                   (info->elfSha1 ? info->elfSha1 : "unknown");
        if (!info->table || info->tableSlots == 0u || info->tableEnd <= info->tableBase ||
            (info->tableEnd - info->tableBase) / 4u + 1u < info->tableSlots)
            return "the pack's function table is empty or damaged";
        return {};
    }
}
