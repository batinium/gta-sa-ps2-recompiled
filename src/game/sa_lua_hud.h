// [sa] Lua HUD drawing: the one store (sa_lua_hud_model.h) the Lua host fills on the game thread and drawHud() paints on
// the Dear ImGui thread. Docs: docs/MODS.md "Drawing".
#pragma once

#include "game/sa_lua_hud_model.h"

namespace gtasa::luahud
{
    Model &scriptHudModel();
    // Game thread, once per frame: the frame number submissions are compared with.
    void setFrame(uint32_t frame);
}
