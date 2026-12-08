// [sa] Jitter recorder): an always-on ring of the last ~1000 game
// frames (camera, CTimer step, frame / phase times, player) written after each CCamera::Process, joined at F9 with the
// present timeline (rhi/present_log.h) into jitter_history.csv: one row per presented host frame of the last ~5 s, with the
// camera the picture showed and the angular change from the row before. For "the camera hitched a moment ago" reports: the
// F9 comes after the hitch, the ring has it. PS2X_JITTER_REC=0: off (nothing hooked, no file).
// Control command: `jitter` (state), `jitter dump <file>` (the CSV now).
#pragma once

#include <memory>
#include <string>

class PS2Runtime;

namespace gtasa::jitterrec
{
    // Main thread, after the ELF is loaded (after camtrace::install).
    void install(PS2Runtime &runtime);
    bool enabled();

    // What build() needs, copied at one moment (the press): the game frame ring and the last presents. Cheap (two memcpy-like
    // copies, no formatting), any thread. null = off / nothing recorded.
    struct Snapshot;
    struct SnapshotDeleter
    {
        void operator()(Snapshot *) const;
    };
    using SnapshotPtr = std::unique_ptr<Snapshot, SnapshotDeleter>;
    SnapshotPtr snapshot(size_t maxRows = 600);

    // Builds jitter_history.csv's text (leading `#` lines = the summary) from the last `maxRows` presents; `summary` gets the
    // same numbers as a short text block for state.txt. pressNs: the press time (steady_clock ns, 0 = none) for the
    // rel_press_ms column. Any thread. Returns false (both empty) when off or nothing was recorded.
    bool build(Snapshot &snap, std::string &csv, std::string &summary, long long pressNs);
}
