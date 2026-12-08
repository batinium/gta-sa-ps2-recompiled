// [sa] Trainer (Field Kit, F5) world tools: saved teleports, clear area, weather lock and the clock lock's persistence, the People
// page (nearest / aimed pedestrian), the ammo set and the screen-fade switch. The panel (sa_trainer_menu.inc) asks this module
// for rows; every action runs on the game thread through the trainer's job queue or as an SCM script command (sa_script.h).
// SA_TRAINER_WORLD=0 hides all of it (the pages and rows are not offered, the locks are not applied).
#pragma once

#include <functional>
#include <string>
#include <vector>

class PS2Runtime;

namespace gtasa::trainer::world
{
    // One row of a page, in the panel's own terms (the panel turns it into its row type).
    struct Row
    {
        enum Kind { Item, Sub, Toggle, Adjust, Info } kind = Item;
        std::string label, value;
        bool on = false;
        int page = -1, arg = 0; // Sub: the page (and its argument) Enter opens
        bool back = false;      // after Enter the panel goes back one level (the entry was deleted)
        std::function<void()> enter, left, right;
        std::string help; // the unified menu's description panel (sa_menu_tabs.cpp); "" = the registry's / the kind's generic text
        // [sa] a two-line row (the Mods tab): a dim second line, status marks at the end of that line, a state stripe on the left edge.
        // tone: 0 dim, 1 teal, 2 green, 3 amber, 4 red, 5 blue, 6 purple (sa_modmgr_view.h Tone); stripe -1 = none
        struct Mark
        {
            std::string text;
            int tone = 0;
        };
        std::string sub;
        std::vector<Mark> marks;
        int stripe = -1;
        // [sa] a Toggle row that also opens a page (a mod in F5 > Mods): Enter / a tap on the row / the chevron run `open`, the switch and
        // Left / Right run `enter` / `left` / `right`
        std::function<void()> open;
        // [sa] the label is a name from the player's files (a mod, a script, a place): shown whole, wrapped, the row grows
        bool longName = false;
        bool wholeSub = false; // [sa] the second line names mods: wrapped too, not cut
        int indent = 0; // [sa] a part of an open pack (F5 > Mods): the label and the second line start this many steps to the right
    };

    // pages this module owns
    enum Page { kSavedPlaces = 0, kSavedPlace, kPeople, kClearArea, kAmmoSet, kModPlaces, kModPlace, kModSpawn, kModGroup, kPageCount }; // [sa] the last four: sa_modplaces.h
    bool enabled();
    const char *pageTitle(int page);
    // The trainer's own files: the path the variable envName holds, else fileName next to sa.ini (saved_places.ini,
    // trainer.ini).
    std::string iniFolderFile(const char *envName, const char *fileName);
    void buildPage(int page, int arg, std::vector<Row> &rows);

    // rows the existing pages add (each appends to `rows`)
    void teleportTopRows(std::vector<Row> &rows);  // Teleport page: "Save this position", the saved places, "Edit saved places"
    void teleportMoreRows(std::vector<Row> &rows); // Teleport page, More: "Mod places"
    void worldRows(std::vector<Row> &rows);    // "Clear the area"
    void weatherRows(std::vector<Row> &rows);  // "Lock the weather"
    void miscRows(std::vector<Row> &rows);     // "Disable screen fading"

    // the trainer tells this module about its own changes
    void onWeatherPicked(int id);                   // a weather from the list (-1: normal cycle); while locked the lock follows it
    void onClockSet(int hour, int minute, bool freeze); // the clock was set / frozen (freeze false: running again)

    // What the module needs from the trainer (set by trainer::install).
    struct Hooks
    {
        std::function<void(float x, float y, float z, int interior, const std::string &label, std::function<void(const std::string &)> reply)> teleport;
        std::function<void(const std::string &)> toast;
        std::function<void(int hour, int minute, bool freeze)> setTime;
    };
    void install(PS2Runtime &runtime, Hooks hooks); // after the trainer's frame hook is installed
    void registerSettings();    // hidden sa.ini keys (trainer.*); with the other settings::add()s
    // `trainer VERB ...` commands of this module; false: not one of them
    bool command(const std::string &verb, const std::string &rest, const std::function<void(const std::string &)> &reply);
}
