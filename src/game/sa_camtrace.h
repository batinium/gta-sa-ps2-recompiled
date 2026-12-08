// [sa] Camera trace (docs/REPORTING.md "Camera trace"): one CSV line per game frame with the camera the frame was drawn
// with, for reports of a shaking or jumping camera.
//
// SA_CAMTRACE=1: on from the start, written to SA_CAMTRACE_FILE or <captures folder>/camtrace-<YYYYmmdd-HHMMSS>.csv.
// SA_CAMTRACE=hook: hooked but idle until `camtrace start <file>`. Unset: nothing is hooked (no cost).
// Control channel: `camtrace` (state), `camtrace start <file>`, `camtrace stop`.
#pragma once

class PS2Runtime;

namespace gtasa::camtrace
{
    // Main thread, after the ELF is loaded (after the other camera hooks, so the trace sees their result).
    void install(PS2Runtime &runtime);
}
