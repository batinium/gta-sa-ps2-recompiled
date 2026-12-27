// [sa] What a mod changes, in plain words: the loader's report of one mod (sa_mods.h ModReport) sorted into kinds (vehicles, peds,
// weapons, maps, textures, sounds, animations, Lua scripts, CLEO scripts, data files, text), each thing with the game asset it
// replaces (or "adds a new model") and the other mods that touch the same asset (who wins). The F5 > Mods list shows the counts
// per row, the mod's page lists the things. Pure C++ on the report (no ImGui, no files, no game): tests/modmgr_detail,
// tools/modmgr_detail_check.py. The model names (Cadrona, vehicle 527) come from a resolver the caller passes.
#pragma once

#include "game/sa_mods.h"

#include <functional>
#include <string>
#include <vector>

namespace gtasa::modmgr::detail
{
    enum class Kind
    {
        Vehicle,
        Ped,
        Weapon,
        Map,
        Texture,
        Sound,
        Animation,
        Lua,
        Cleo,
        Data,
        Text,
        Other,
        PcPlugin, // .asi / .dll / .exe / PC CLEO data: not used here, never a defect (listed last, not counted in the summary)
        Count
    };
    constexpr int kKindCount = static_cast<int>(Kind::Count);
    const char *kindLabel(Kind k);       // "Vehicles", "Lua scripts"
    const char *kindNoun(Kind k, int n); // "vehicle" / "vehicles", "Lua script" / "Lua scripts" (n picks the form)

    // A game model by its file name: kind "vehicle" / "weapon" / "ped", the game's name and model id.
    struct Named
    {
        std::string kind, name;
        int id = -1;
    };
    using Resolver = std::function<bool(const std::string &leaf, Named &out)>;

    enum class State { Applied, Loses, NotUsed, Off }; // Loses: another mod with a higher priority wins this asset
    struct Item
    {
        Kind kind = Kind::Other;
        std::string name;     // "Cadrona", "handling.cfg", "myscript.cs"
        std::string what;     // "model, textures", "merged", "CLEO script": one short phrase
        std::string files;    // the mod's files behind it: "cadrona.dff, cadrona.txd"
        std::string replaces; // "replaces the game's cadrona.dff (vehicle 527)", "replaces disc file DATA/HANDLING.CFG", "adds a new model"
        std::string note;     // why it is not used / what to know ("" = nothing)
        State state = State::Applied;
        std::vector<std::string> rivals; // other mods that change the same asset
        bool wins = false;               // this mod wins that asset against `rivals`
        bool merged = false;
    };
    struct Group
    {
        Kind kind = Kind::Other;
        std::vector<Item> items;
    };
    struct ConflictLine
    {
        std::string target;              // the asset, as the loader names it
        std::string winner;              // the mod that wins
        std::vector<std::string> others; // the other mods in it (not this one)
        bool wins = false, merged = false;
        std::string note;
        mods::ModDisc::Conflict::By by = mods::ModDisc::Conflict::By::Order; // what decided
    };
    struct ModDetail
    {
        std::vector<Group> groups; // only kinds with something in them, in Kind order (PC plug-ins last)
        std::vector<ConflictLine> conflicts;
        int wins = 0, loses = 0;
        int notUsed = 0; // things the loader left out (not counting PC plug-ins)
        int pcOnly = 0;  // PC plug-in files
        std::string summary; // "3 vehicles, 1 ped, 2 Lua scripts"; "" when the mod changes nothing
    };
    ModDetail buildDetail(const mods::ModDisc::ModReport &mod, const std::vector<mods::ModDisc::Conflict> &conflicts, const Resolver &resolve);

    // "3 vehicles, 1 ped, 2 Lua scripts": the first `maxKinds` kinds, then "+2 more kinds" ("" when the mod changes nothing);
    // kindCounts: the same as numbers, for a screen that says it in another language
    constexpr int kSummaryKinds = 4;
    struct KindCount
    {
        Kind kind;
        int n;
    };
    std::vector<KindCount> kindCounts(const ModDetail &d, int maxKinds, int &hidden);
    std::string summaryOf(const ModDetail &d, int maxKinds = kSummaryKinds);
    // Where an asset comes from, in words, from the loader's target ("gta3.img/cadrona.dff", "DATA/HANDLING.CFG",
    // "MODELS/MODADD.IMG/x.dff", "host model drawer"); `modelNote` is "vehicle 527" and the like ("" = none).
    std::string replacesText(const std::string &target, const std::string &modelNote);
    // One thing as the lists show it: "Cadrona  -  model, textures" and its second line: "replaces the game's cadrona.dff (vehicle 527).
    // Same asset in: BetterCars (wins). Not used: too big." Both screens (the hub's mod page, the card page) use them.
    std::string itemLineText(const Item &it);
    std::string itemMoreText(const Item &it);
    const char *stateText(State s); // "in use", "loses to another mod", "not used", "mod is off"
}
