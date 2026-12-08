// Debug aid: sampling profiler for the recompiled game.
//
// SA_PROFILE=<seconds between reports> samples the "GameThread" host thread's
// instruction pointer ~2000x per second and maps it back to the guest function
// whose recompiled body contains it (nearest lower host function pointer in the
// generated function table). Prints the hottest guest functions every report.
// Works without debug symbols. Windows (SuspendThread) and Linux (a SIGPROF per sample).
#pragma once

class PS2Runtime;

namespace gtasa
{
    void startProfiler(PS2Runtime &runtime);
    // SA_PROFILE_SPIKES=<ms> (with SA_PROFILE): the game thread calls this once a frame (at the frame kick); a frame
    // longer than <ms> gets its own report - the samples taken during it, by guest function / host symbol ("[spike]")
    void profilerFrame();
}
