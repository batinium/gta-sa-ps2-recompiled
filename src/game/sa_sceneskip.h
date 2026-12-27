// [sa] Every scene of a mission can be got over with (sa_sceneskip.cpp): the ones the game skips on Cross as before, the others run
// faster until they end. "Fast forward in scenes" (game.scene_skip, SA_SCENE_SKIP=0: only what the game skips itself).
#pragma once

#include "game/sa_sceneskip_core.h"

namespace gtasa::sceneskip
{
    void registerSettings(); // F2 Gameplay > Missions
    void install();          // the `sceneskip` command
    void padPolled(bool cross); // the pad's report as the game gets it
    void frame();            // game thread, at the start of a game frame
    void draw();             // main thread, inside the Dear ImGui frame: the hint, and the sign while a scene runs fast
    Kind sceneKind();             // any thread
    bool fast();             // any thread
}
