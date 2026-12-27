// The game pack loader (src/android/pack_loader.cpp) on the host: opens the fake packs tests/pack/run.py built with
// dlopen and checks what it accepts, what it refuses (and says), and what it hands to the runtime. ps2xAttachGameTable
// and the runtime are stand-ins here.
#include "android/pack_loader.h"
#include "game/sa_overlays.h"
#include "util/str.h" // contains

#include "ps2_runtime.h"

#include <dlfcn.h>

#include <cstdio>
#include <cstdlib>
#include <string>

Ps2xGameTable g_ps2xGameTable;

// dup-ok: this Android pack-loader host fixture supplies the runtime attachment symbol in its own test executable.
void ps2xAttachGameTable(PS2Runtime::RecompiledFunction *table, uint32_t base, uint32_t end, uint32_t slotCount)
{
    g_ps2xGameTable = {table, base, end, slotCount};
}

static int g_failures = 0;

static void expect(bool ok, const char *what, const std::string &detail = {})
{
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok)
        ++g_failures;
}

using sa_util::contains; // part occurs in the text (src/util/str.h)

int main(int argc, char **argv)
{
    if (argc < 6)
    {
        std::fprintf(stderr, "usage: %s good wrong-abi wrong-sha1 not-a-pack missing\n", argv[0]);
        return 2;
    }
    std::string error;

    expect(!sa_android::loadGamePack(argv[5], error) && contains(error, "Pack missing: prepare it on your PC"),
           "a missing pack is refused with the prepare-it-on-your-PC message", error);
    error.clear();
    expect(!sa_android::loadGamePack(argv[4], error) && contains(error, "not a game pack"), "a library without the entry is refused", error);
    error.clear();
    expect(!sa_android::loadGamePack(argv[2], error) && contains(error, "another version of the app"),
           "a pack built for another runtime interface is refused", error);
    error.clear();
    expect(!sa_android::loadGamePack(argv[3], error) && contains(error, "not made from GTA: San Andreas"),
           "a pack from another executable is refused", error);
    expect(g_ps2xGameTable.table == nullptr, "nothing attached after the refusals");

    sa_overlays::setActiveId(7); // before the pack: kept until it is there
    error.clear();
    expect(sa_android::loadGamePack(argv[1], error), "the good pack loads", error);
    expect(g_ps2xGameTable.table != nullptr && g_ps2xGameTable.base == 0x100000u && g_ps2xGameTable.end == 0x100040u &&
               g_ps2xGameTable.slotCount == 16u,
           "its function table is attached to the runtime");
    if (g_ps2xGameTable.table && g_ps2xGameTable.table[5])
    {
        g_ps2xGameTable.table[0](nullptr, nullptr, nullptr);
        g_ps2xGameTable.table[5](nullptr, nullptr, nullptr);
    }
    void *self = dlopen(argv[1], RTLD_NOW | RTLD_NOLOAD);
    const int *calls = self ? static_cast<const int *>(dlsym(self, "g_fakeCalls")) : nullptr;
    const int *overlay = self ? static_cast<const int *>(dlsym(self, "g_fakeOverlay")) : nullptr;
    expect(calls && *calls == 2, "the table's functions are the pack's (called through the runtime's table)");
    expect(overlay && *overlay == 7, "an overlay chosen before the pack reached it");
    sa_overlays::install();
    expect(overlay && *overlay == 0, "sa_overlays::install reaches the pack's registry");
    sa_overlays::setActiveByName("mpeg");
    expect(overlay && *overlay == 1, "sa_overlays::setActiveByName reaches the pack's registry");
    expect(sa_android::loadGamePack(argv[2], error), "a second load keeps the pack already loaded");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
