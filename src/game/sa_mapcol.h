// [sa] Collision for map mods' placements (docs/MODS_MAPS.md "Collision of placed disc models").
//
// The game streams collision by area: the disc's gta3.img holds ~200 collision files, each a "collision slot" (CColStore) with a
// rectangle of the world. The rectangles come from the disc's own placements (a precomputed table read once while the level loads)
// and a slot is requested only when the player is inside its rectangle. A map mod that places disc models somewhere else (the lost
// island: desert rocks and jetties off the Santa Maria beach) gets visuals (the models' meshes stream with the IPL) but its models'
// collision lives in slots whose rectangles are far away: never loaded, the player walks through it. While the player is near
// placements of an enabled mod, the slots of the models placed there get one more reference (the game keeps and requests a slot with
// references), and give it back when the player has left. SA_MAPCOL=0: the old behaviour.
#pragma once

class PS2Runtime;

namespace gtasa::mapcol
{
    bool enabled(); // SA_MAPCOL=0: off
    void install(PS2Runtime &runtime);
}
