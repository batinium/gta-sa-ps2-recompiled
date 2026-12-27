// [sa] The health bar of the ped under the crosshair in free aim (controls.aim_health_bar, env SA_AIM_HEALTHBAR).
//
// The game shows a target's state only for a lock-on target (ped +0x75C: the green lock-on marker, whose colour follows the
// target's health). With free aim (controls.auto_lock Off) the search is refused (sa_controls.cpp), there is never a lock, so
// the host draws a bar over the ped the crosshair points at. The same target finder and a reusable "ped -> facts" function
// (describePed) are exposed for the F3 debug overlay; the control command `aimbar state` reports them in a hidden run.
#pragma once

#include <cstdint>
#include <string>

namespace gtasa::aimbar
{
    // What is known about a ped (the F3 overlay shows these; vehicles and objects will get their own describe functions).
    struct PedInfo
    {
        bool valid = false;
        uint32_t ped = 0;        // guest address of the CPed
        int model = -1;          // model id (CPed +0x22)
        std::string name;        // the model's name: the disc's (IDE) name, or the mod's file name ("" = unknown)
        std::string source;      // "disc", "replaced by <mod>" (a mod changed the disc's model) or "<mod>" (a new model of a mod)
        float health = 0.0f, maxHealth = 100.0f, armour = 0.0f;
        int pedType = -1;        // ePedType the model's IDE line gives (trainer list), -1 = unknown (mod peds)
        float distance = 0.0f;   // from the player, metres
        bool dead = false;
    };
    // Facts of the CPed at guest address `ped` (false: not a live ped of the ped pool). Any thread (reads guest RAM).
    bool describePed(uint32_t ped, PedInfo &out);
    // The ped the crosshair points at while aiming on foot with a firearm: the nearest ped to the aim ray inside a small cone
    // that scales with distance, alive, within the weapon's range. `sx`, `sy`: its head's place on the picture, 0..1 (false:
    // nothing / behind the camera). Needs no setting and no aim button: the caller decides when to ask.
    // For a group command, use the live camera and allow empty hands at short range.
    bool findTarget(PedInfo &out, float &sx, float &sy, bool interaction = false);

    // Main thread: the `aimbar` control command.
    void install();
    // Main thread, once per host frame inside the Dear ImGui frame (after the menus' own drawing): updates and draws the bar.
    // `menuOpen`: a menu holds the input (nothing drawn then).
    void frame(bool menuOpen);
}
