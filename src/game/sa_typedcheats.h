// [sa] TYPEDCHEATS: the PC game's cheat words typed on a keyboard (game.typed_cheats, SA_TYPED_CHEATS, docs/TRAINER.md "Typed cheat codes").
// A word runs the game's own button cheat, through the game's own code: its message, sound, count of cheats and mark on the save.
#pragma once

namespace gtasa::typedcheats
{
    void registerSettings();
    void install(); // the `cheatword` command
    void frame();   // main thread, once a host frame
    // The pad poll, for the map key: it is held as a letter of a word being typed (it does not open the map then).
    bool takesMapKey(int key, bool down);
}
