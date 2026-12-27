// Headless host for the real iOS pack loader, using only synthetic exports.
#include "ios/game_pack.h"
#include "ps2_runtime.h"

#include <cstdio>
#include <string>

namespace
{
    PS2Runtime::RecompiledFunction *attached = nullptr;
    uint32_t attachedBase = 0, attachedEnd = 0, attachedSlots = 0;

    bool check(bool ok, const char *what)
    {
        std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
        return ok;
    }
}

// dup-ok: the host fixture must provide the runtime's fixed attachment symbol without linking game code.
void ps2xAttachGameTable(PS2Runtime::RecompiledFunction *table, uint32_t base, uint32_t end, uint32_t slots)
{
    attached = table;
    attachedBase = base;
    attachedEnd = end;
    attachedSlots = slots;
}

int main()
{
    bool ok = true;
    std::string error;
    ok &= check(!sa_ios::hasPack("missing") && !sa_ios::loadPack("missing", error) && !error.empty(), "missing framework is refused");
    ok &= check(sa_ios::hasPack("probe"), "framework executable is resolved");
    error.clear();
    const bool loaded = sa_ios::loadPack("probe", error);
    if (!loaded)
        std::fprintf(stderr, "load: %s\n", error.c_str());
    ok &= check(loaded, "framework stamp and symbols load");
    ok &= check(attached && attachedBase == 0x1000 && attachedEnd == 0x1004 && attachedSlots == 1, "table is attached");
    if (attached && attachedSlots == 1)
    {
        attached[0]();
        auto calls = reinterpret_cast<int (*)()>(sa_ios::packSymbol("probeCalls"));
        ok &= check(calls && calls() == 1, "attached function and exported symbol work");
    }
    error.clear();
    ok &= check(!sa_ios::validatePack("other", error) && !error.empty(), "a different game cannot reuse the cached handle");
    return ok ? 0 : 1;
}
