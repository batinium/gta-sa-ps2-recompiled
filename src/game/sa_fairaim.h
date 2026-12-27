// [sa] "Fair enemy aim on foot" (game.fair_aim, env SA_FAIR_AIM, default on; off = the original game): the game counts the player's last
// vehicle for the range of a shot at him (3x the range = a third of the spread) even after he got out, as long as that vehicle exists.
#pragma once

#include "ps2_runtime.h"

namespace gtasa::fairaim
{
    void registerSettings(); // F2 Gameplay > Aiming > Fair enemy aim on foot
    void install(PS2Runtime &runtime); // wraps CWeapon::TargetWeaponRangeMultiplier (0x13F140)
}
