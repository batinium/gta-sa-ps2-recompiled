// [sa] The unified menu's entry registry (ui/unified_nav.h): one data table of what every page entry is called, which tab it lives
// on, what it does and what kind of control it is. The pages (trainer rows, Mods, CLEO) look their description up here by tab +
// title, so the right-hand panel reads the same everywhere; an entry without a row here still gets its control's generic help.
// docs/TRAINER.md lists the final map.
#include "game/sa_menu_tabs.h"

#include "ui/unified_nav.h"

namespace gtasa::menu
{
    using ui::unified::Entry;
    using ui::unified::Widget;

    void registerEntries()
    {
        static bool done = false;
        if (done)
            return;
        done = true;
        const Widget P = Widget::Page, A = Widget::Action, T = Widget::Toggle, V = Widget::Value, L = Widget::List, I = Widget::Info;
        ui::unified::addEntries({
            // ---- Player ----
            {"player.god", "player", "God mode", "CJ takes no damage while it is on.", T, nullptr},
            {"player.inf_armour", "player", "Infinite armour", "Armour never goes down.", T, nullptr},
            {"player.regen", "player", "Health and armour regen", "Health and armour fill back up by themselves.", T, nullptr},
            {"player.noclip", "player", "No-clip", "Fly through the world: movement keys fly, Shift is faster, no collisions. Turn it off to land.", T, nullptr},
            {"player.refill", "player", "Refill health and armour", "Sets health and armour to full once.", A, nullptr},
            {"player.health", "player", "Health", "Left / Right choose the amount, Enter sets it.", V, nullptr},
            {"player.armour", "player", "Armour", "Left / Right choose the amount, Enter sets it.", V, nullptr},
            {"player.money_amount", "player", "Money amount", "The amount the three money actions below use.", V, nullptr},
            {"player.money_give", "player", "Give money", "Adds the amount to your money.", A, nullptr},
            {"player.money_take", "player", "Take money", "Takes the amount away.", A, nullptr},
            {"player.money_set", "player", "Set money to the amount", "Sets your money to exactly the amount.", A, nullptr},
            {"player.never_wanted", "player", "Never wanted", "The police never get interested while it is on.", T, nullptr},
            {"player.wanted_now", "player", "Wanted level now", "", I, nullptr},
            {"player.wanted_set", "player", "Set the wanted level", "Left / Right choose 0 to 6 stars, Enter sets it.", V, nullptr},
            {"player.wanted_clear", "player", "Clear the wanted level", "Removes all stars.", A, nullptr},
            {"player.unstick", "player", "Unstick (clear tasks)", "Cancels what CJ is doing: use it when he is stuck in an animation.", A, nullptr},
            {"player.eject", "player", "Eject from the vehicle", "Gets CJ out of the car at once.", A, nullptr},
            {"player.stop", "player", "Instant stop", "Brakes your vehicle to a standstill.", A, nullptr},
            {"player.speedup", "player", "Instant speed-up", "Gives your vehicle a burst of speed forwards.", A, nullptr},
            {"player.nearest_drive", "player", "Nearest vehicle: drive it", "Puts you in the driver's seat of the closest vehicle.", A, nullptr},
            {"player.nearest_pass", "player", "Nearest vehicle: as passenger", "Puts you in a passenger seat of the closest vehicle.", A, nullptr},
            // ---- Vehicle ----
            {"veh.spawn", "vehicle", "Spawn a vehicle", "Pick a vehicle from the list; categories with Left / Right or Tab, search by scrolling.", P, nullptr},
            {"veh.drive_in", "vehicle", "Sit in the driver's seat", "On: a spawned vehicle puts you in the driver's seat. Off: it appears beside you.", T, nullptr},
            {"veh.model_id", "vehicle", "Model id", "Spawns the vehicle with this model number (400 to 611). Left / Right change it, Enter spawns.", V, nullptr},
            {"veh.tuning", "vehicle", "Tuning garage", "A mod shop for the car you sit in: parts, paint, wheels, with an orbit camera. Needs a car.", P, nullptr},
            {"veh.tools", "vehicle", "Vehicle tools", "Repair, flip upright, nitro and other things for the car you sit in.", P, nullptr},
            // ---- Weapons ----
            {"wep.ammo", "weapons", "Ammo", "How much ammunition a weapon from the list comes with. Left / Right change it.", V, nullptr},
            {"wep.ammo_set", "weapons", "Ammo set (your weapons)", "Sets the ammunition of each weapon you carry.", P, nullptr},
            // ---- World / Time / Weather ----
            {"world.weather", "world", "Weather", "Pick the weather now. The game changes it again later unless you lock it.", P, nullptr},
            {"world.peds", "world", "Pedestrians", "Spawn a pedestrian by name or model id.", P, nullptr},
            {"world.people", "world", "People (nearest / aimed)", "Do things to the pedestrian closest to you or the one you aim at: heal, freeze, kill, follow me.", P, nullptr},
            {"world.camera", "world", "Camera, cheats and debug", "Free camera, the game's original cheats, the status readout and the screen-fade switch.", P, nullptr},
            {"world.clock_now", "world", "Clock now", "", I, nullptr},
            {"world.hour", "world", "Hour", "Left / Right choose the hour for Apply the time.", V, nullptr},
            {"world.minute", "world", "Minute", "Left / Right choose the minute (steps of 5) for Apply the time.", V, nullptr},
            {"world.freeze_clock", "world", "Freeze the clock", "With Apply the time: the clock stops at that time of day.", T, nullptr},
            {"world.apply_time", "world", "Apply the time", "Sets the clock to the hour and minute above.", A, nullptr},
            {"world.clock_run", "world", "Let the clock run again", "Ends a frozen clock.", A, nullptr},
            {"world.clear_area", "world", "Clear the area", "Removes pedestrians and vehicles around you.", P, nullptr},
            {"world.weather_normal", "world", "Normal weather cycle", "Gives the weather back to the game.", A, nullptr},
            {"world.weather_lock", "world", "Lock the weather", "Keeps the weather you picked from changing.", T, nullptr},
            {"world.free_camera", "world", "Free camera", "Detaches the camera: keys fly it, I J K L and the mouse look around. CJ stands still.", T, nullptr},
            {"world.cheats", "world", "Original cheats", "The cheat codes of the PS2 game, one entry each.", P, nullptr},
            {"world.status", "world", "Status", "Position, heading, health, money, speed, clock.", P, nullptr},
            {"world.fading", "world", "Disable screen fading", "Screen fades (cutscenes, teleports) are skipped.", T, nullptr},
            // ---- Teleport ----
            {"tp.here", "teleport", "You are at", "Your position on the map (x, y, height). Save this position keeps it.", I, nullptr},
            {"tp.save", "teleport", "Save this position", "Saves where you stand as a new place, listed just below.", A, nullptr},
            {"tp.marker", "teleport", "Teleport to the map marker", "Moves you to the marker you set on the pause menu map.", A, nullptr},
            {"tp.all", "teleport", "All places", "Every place of every region in one list, sorted by name.", P, nullptr},
            {"tp.saved", "teleport", "Edit saved places", "Every saved place: go there, replace it with where you stand now, or delete it.", P, nullptr},
            {"tp.remember", "teleport", "Mark this spot", "Keeps one quick spot until the game closes. Return to the marked spot goes back to it.", A, nullptr},
            {"tp.back", "teleport", "Return to the marked spot", "Moves you back to the spot you marked.", A, nullptr},
            // ---- Two players ----
            {"coop.pads", "coop", "Pads", "", I, nullptr},
            {"coop.p2", "coop", "Player 2", "", I, nullptr},
            {"coop.start", "coop", "Start co-op now (player 2 beside CJ)", "Creates player 2 next to CJ. The second controller plays them.", A, nullptr},
            {"coop.end", "coop", "End co-op", "Removes player 2 again.", A, nullptr},
            {"coop.mode", "coop", "Controller mode", "Auto, Shared (both pads drive one player), Two players, or Swapped. The same setting as F2 > Controls > Gamepad.", V, nullptr},
            // ---- Experimental ----
            {"exp.missions", "experimental", "Missions (replay mode)", "Starts a mission from the story again. Risky: it can change your progress; a backup is made first.", P, nullptr},
            // ---- Mods ----
            {"mods.count", "mods", "Installed mods", "", I, nullptr},
            {"mods.reload", "mods", "Reload the mods folder", "Rescans the mods folder without restarting.", A, nullptr},
            {"mods.install", "mods", "Install a mod...", "Installs the mods waiting in the mods folder.", A, nullptr},
            {"mods.folder", "mods", "Open the mods folder", "Shows the folder in your file browser.", A, nullptr},
            {"mods.conflicts", "mods", "Conflicts", "Files that more than one enabled mod changes, and who wins.", P, nullptr},
            {"mods.order", "mods", "Load order", "Move a mod earlier or later: the last one loaded wins a conflict.", P, nullptr},
            {"mods.keys", "mods", "Mod keys", "The keys the enabled mods' scripts react to; red where one is also a key of the game.", P, nullptr}, // [sa] SA_MODKEYS
            {"mods.cards", "mods", "Mod Bay (card view)", "The full-page Mod Bay with pictures and details.", A, nullptr},
            // ---- CLEO ----
            {"cleo.count", "cleo", "Scripts", "", I, nullptr},
            {"cleo.reload", "cleo", "Reload all scripts", "Stops every script and starts the mods' scripts again from their files.", A, nullptr},
            {"cleo.stop_all", "cleo", "Stop all running scripts", "Stops every running script thread.", A, nullptr},
            // ---- Tools ----
            {"tools.report", "tools", "Report a problem", "The report page: capture, what happened, a zip to send, the plugin health and the run log.", A, nullptr},
            {"tools.capture", "tools", "Capture now", "Keeps the last 12 frames and the next 24 with the state of the game in a folder (captures/).", A, nullptr},
            {"tools.screenshot", "tools", "Screenshot", "Saves the picture as shown, without this menu, to the screenshots folder.", A, nullptr},
            {"tools.record", "tools", "Record video", "Starts the video of the window and the sound; the same row stops it.", A, nullptr},
            {"tools.record_stop", "tools", "Stop recording", "Ends the video and closes the file.", A, nullptr},
            {"tools.debug", "tools", "Debug overlay", "Cycles the debug overlay: performance, target, info, boxes, off.", A, nullptr},
            {"tools.perf", "tools", "Performance log", "Starts and stops the performance log (a CSV of frame times).", A, nullptr},
            {"tools.mode", "tools", "Tool keys", "Chord: Ctrl+Shift plus the key. Plain F-keys: the key alone. Off: this menu only.", V, nullptr},
            {"tools.chord", "tools", "Tool keys chord", "The modifier keys held with a tool's key in Chord mode.", V, nullptr},
            {"tools.padchord", "tools", "Pad menu chord", "How a controller opens this menu: hold Select, press Start.", V, nullptr},
            {"tools.keys", "tools", "Keys", "The keys of the tools and menus and the keys mods claim, with the mod that owns each.", P, nullptr},
            {"tools.keymap", "tools", "Keyboard map", "A picture of the keyboard: every key tinted by its owner, and which are free.", A, nullptr},
            // ---- Settings ----
            {"set.f2", "settings", "All settings (F2)", "The full settings menu: graphics, controls, sound, mods, expert options.", A, nullptr},
            {"set.controls", "settings", "Controls (keys, mouse, pad)", "Rebind keys, mouse buttons and the pad's buttons on one page: the keyboard picture, the action list and the pad's button remap. The same settings as F2 > Controls.", A, nullptr},
            {"set.toasts", "settings", "Toast messages", "The little messages at the screen's edge that say what an action did. Off hides them.", T, nullptr},
            {"set.beep", "settings", "Trainer beep", "Plays the game's menu sound with each message. The same setting as F2 > Audio.", T, nullptr},
            {"set.opacity", "settings", "Panel opacity", "How see-through the menu panels are.", V, nullptr},
            {"set.size", "settings", "Menu size", "How big every menu is.", V, nullptr},
            {"set.close", "settings", "Close the menu", "Closes the menu. F5, Insert or the X do the same.", A, nullptr},
        });
        (void)L;
    }
}
