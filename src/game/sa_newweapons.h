// [sa] New weapons of mods (docs/MODS_IDS.md "New weapons"). The game's 49 weapon types are fixed, so a weapon.dat line with a name of its own
// is a variant of the disc weapon it is most like (same slot, fire type, animation group): the player holds that type, with the
// variant's own record (model, damage, range, clip, reload, flags, skill levels) wherever the game asks for the data of the
// weapon in the player's hands. Everybody else with the disc weapon keeps the disc's record. A save holds the type, and the variant's
// name tag in a field the game's loader does not read: without the mod the player has the disc weapon again.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class PS2Runtime;

namespace gtasa::newweapons
{
    constexpr size_t kMaxTypes = 128;   // variants of all mods
    constexpr size_t kMaxName = 23;     // characters
    constexpr int kFirstTrainerId = 1000; // the trainer's weapon list: 1000 + place in types()
    struct Type
    {
        std::string name; // as weapon.dat has it
        std::string base; // the disc weapon it is a variant of
        std::string mod;
    };
    bool typesOn(); // SA_NEWIDS_WEAPON_TYPES=0: a weapon.dat line with a name the game does not have is refused
    // what the merged weapon.dat holds; any thread, before the game reads the file. `swaps`: disc weapons with another model (disc's id, new id)
    void publishTypes(std::vector<Type> types, std::vector<std::pair<int, int>> swaps);
    int heldModelOf(int type); // game thread: the model weapon.dat gives a disc weapon, 0: none
    std::vector<Type> types();
    // game thread: the game's weapon type and the model of types()[index]; false: not read yet, or no such weapon
    bool typeAt(int index, int &type, int &model);
    void giveNext(int index); // the next CPed::GiveWeapon for the player with that type gives the variant
    std::string typesText();   // `newids weapons`

    void install(PS2Runtime &runtime);
    void cardCodeLoaded(PS2Runtime &runtime, const char *name); // the memory card code: the tags in a save
}
