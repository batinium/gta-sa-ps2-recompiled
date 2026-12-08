// [sa] missingfile: a file that is not on the disc image makes the game's RenderWare CD file open fail (logged once) instead
// of retrying for ever (the PS2's "put the disc back" loop: search, "Cannot find %s on CD", DelayThread 1 s, again).
// Mods, CLEO / scm scripts and ini lines that name a missing .txd / .dff / .ifp / .ide / .dat ... hung the game for good.
#pragma once

class PS2Runtime;

namespace gtasa::cdfile
{
    // Main thread, after the ELF is loaded. SA_CD_MISSING_CHECK=0: the game's own loop (old).
    void install(PS2Runtime &runtime);
}
