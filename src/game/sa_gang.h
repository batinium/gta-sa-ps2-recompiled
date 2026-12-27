// [sa] GANGKEYS: the gang commands (D-pad up / down, keys controls.k_group_forward and k_group_back; docs/CONTROLS.md "Your gang").
//
// The game: aim at a member of the Grove Street Families and press D-pad up: he joins. Up without a target: the group follows; down: it waits;
// either held for a second: it leaves. Two things kept that from working here:
// - Free aim has no lock-on target. For the game's group call, lend the Grove member under the crosshair, with or without a firearm.
//   SA_GANG_RECRUIT=0 restores firearm-only targeting; SA_GANG_AIM=0 disables lending.
// - "Held" counts frames: at 150 fps a tap of 0.2 s disbanded the group. Counted as at 30 fps. SA_GANG_HOLD=0: as is.
// Test command: `gang` -> what the two did.
#pragma once

#include <cstdint>

class PS2Runtime;

namespace gtasa::gang
{
    void install(PS2Runtime &runtime);
    bool ownsTarget(uint32_t player, uint32_t target);
}
