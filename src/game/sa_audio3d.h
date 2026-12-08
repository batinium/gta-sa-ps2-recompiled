// [sa] 3D sound report (sa_audio3d.cpp, docs/AUDIO.md): what the game's sound manager gives each playing sound - its
// position, the listener, the distance, the distance attenuation and the final volume - for reports of sounds that
// are too loud or come from the wrong place.
#pragma once

class PS2Runtime;

namespace gtasa::audio3d
{
    // Main thread, after the ELF is loaded: the `audio3d` control command (also part of the F9 bug capture's state.txt).
    // The sound manager's Service is wrapped only while a snapshot is wanted or the trace is on (SA_AUDIO_TRACE=1, or
    // `audio3d trace on`); otherwise nothing of the game is touched.
    void install(PS2Runtime &runtime);
}
