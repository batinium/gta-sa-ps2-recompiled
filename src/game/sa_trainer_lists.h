// [sa] The trainer's pick lists: names and ids only (public game facts: vehicle / weapon / weather names, the model ids
// of the vehicles and peds, the original cheats' table slots). See sa_trainer.h.
#pragma once

#include <vector>

namespace gtasa::trainer::lists
{
    struct Item
    {
        int id;
        const char *name;
        const char *cat;  // group shown after the name ("" = none)
        const char *note; // tooltip ("" = none)
    };
    const std::vector<Item> &vehicles(); // model ids 400-611, sorted by name, cat = category
    const std::vector<Item> &weapons();  // eWeaponType
    const std::vector<Item> &weather();  // weather ids 0-19
    const std::vector<Item> &cheats();   // CCheat table slots that were tested
    const std::vector<Item> &peds();     // ped model ids (the 290-299 special slots left out)
    // The category chips of each list, in menu order (Item::id = index, name = the label; every item's `cat` is one of them).
    const std::vector<Item> &vehicleCategories();
    const std::vector<Item> &pedCategories();
    const std::vector<Item> &weaponCategories();
    int pedType(int model);              // the ePedType the game wants for AddPed (from the IDE default type)
    // [sa] the name of the item with this id in `list` (the first one), `fallback` when none has it
    const char *nameOf(const std::vector<Item> &list, int id, const char *fallback);
}
