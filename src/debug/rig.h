// The automation rig (docs/NATIVE_PORT_ROADMAP.md milestone 1): control-channel commands that look into and drive
// the running game - memory peek / poke / search / dump, traces and renderer switches (the VCS-era script, player and
// cruise commands were removed 2026-11-29). Needs the control channel (PS2X_CONTROL=1, tools/run.py --control).
//
// Commands that change the game run on the game thread at the next frame kick (a safe point between frames) and
// answer when done; reads answer at once from the main thread.
#pragma once

#include <cstdint>
#include <functional>

#include "ps2_guest_cc.h"

class PS2Runtime;
struct R5900Context;

namespace gtasa::rig
{
    // Main thread, before runtime.run(): registers the commands.
    void install(PS2Runtime &runtime);

    // Game thread, once per game frame (the frame-kick hook): runs queued jobs, holds the game while paused.
    // [sa] bugs3: in SA install() registers it as a trainer frame callback (sa_trainer.h: CCheat's pad poll); ctx is null there.
    PS2_GUEST_CC void onGameFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

    // Queue work for the game thread's next frame kick (in SA: the next game frame while the trainer is installed; the
    // commands that queue refuse when it is not).
    void runOnGameThread(std::function<void(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)> job);

    uint64_t gameFrames();
}
