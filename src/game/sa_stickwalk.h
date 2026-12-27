// [sa] STICKWALK: "Stick response on foot" (controls.foot_stick, env SA_FOOT_STICK, docs/CONTROLS.md "Walking slowly"): PS2, or Easier walking,
// for a gamepad's left stick and the touch stick, both players. Only the game's step that makes CJ walk and run sees the other values:
// swimming, aiming, vehicles, the jetpack, menus and scripts read the stick as before.
#pragma once

class PS2Runtime;

namespace gtasa::stickwalk
{
    void registerSettings(const char *page);
    void install(PS2Runtime &runtime);
    // The pad poll: player 1's stick as he holds it (-1..1; 0, 0: keys move CJ, or nothing does); `touch`: it is the touch stick.
    void noteStick(float x, float y, bool touch = false);
    bool easier(); // any thread
}
