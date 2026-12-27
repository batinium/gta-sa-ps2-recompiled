// [sa] The stand-in for the plug-in of "Urbanize" (Junior_Djjr, MixMods): "Urbanize (Junior_Djjr).asi" is a Windows library and never runs
// here, and without it none of the mod's 180 scripts does anything. What the library does for them is written down in the mod's own files:
// CLEO/Urbanize/*.dat (which script belongs to which place, object or kind of person, with comments) and the author's page for modders ("Urbanize
// Test API.sc", the functions with their arguments). This file reads those lists and does the same job with this game's own data:
//   - starts the script of a place when the camera comes near, of an object or a person when one turns up near the player;
//   - answers the functions (a model for a person of this style and sex, a car, an object; places that were shot up stay empty a while).
// It is the one mod this build knows by its files: no general command can replace a library of the mod's own. Nothing of the library itself is used
// or was looked into. SA_CLEO_URBANIZE=0: off (the root script says that its library is missing). Docs: docs/CLEO.md "Urbanize".
#pragma once

#include "game/sa_cleo_memshim.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace gtasa::cleo::urbanize
{
    constexpr const char *kLibrary = "urbanize (junior_djjr).asi"; // what the scripts ask for, in lower case
    constexpr uint32_t kNoChar = 7, kNone = ~0u;                   // "no such person": model 7, as the mod's scripts test it

    bool standIn();
    // a script in a folder below the one that holds Urbanize.dat: it waits for its place, the game start does not run it
    bool isPart(const std::filesystem::path &script, const std::filesystem::path &modDir);

    struct Place
    {
        std::string section, script; // "LS", "LSHSP"
        float at[3] = {}, radius = 0;
        int area = 0;                // the interior; 0 outside
        std::vector<uint32_t> args;
    };
    struct Trigger // a script for an object of this model / for people of these kinds
    {
        std::string script, model;
        uint32_t any = 0, all = 0; // PED: the kinds, the conditions
        int chance = 100;
    };
    struct Zone
    {
        float at[3] = {}, radius = 0;
        int mode = 0; // 0 objects, 1 places, 2 both
    };
    struct Lists
    {
        std::vector<Place> places;
        std::vector<Trigger> objects, people, nodes; // nodes: street scenes (NODE), any = the zone kinds, all = the conditions
        std::vector<Zone> zones;
        std::map<int, std::vector<std::string>> peds, vehicles, props; // style -> model names
    };
    void readLists(const std::string &text, Lists &out);                                  // one Urbanize.dat
    void readModels(const std::string &text, std::map<int, std::vector<std::string>> &out); // one _Models/*.dat

    struct Start
    {
        std::filesystem::path script;
        std::string key;              // one at a time per key
        std::vector<uint32_t> locals; // its variables 0, 1, ...
    };
    struct Now
    {
        memshim::Guest guest;
        float camera[3] = {};
        int area = 0;
        uint32_t ms = 0;       // the game's clock
        uint32_t root = 0;     // the pointer of the root script
        bool rain = false;
        int hour = 12;         // the game's clock
        uint32_t zone = kNone; // the kind of zone the player is in, as popcycle.dat numbers them (0 business ... 19 runway)
    };
    bool nodeFits(const Trigger &t, const Now &now); // a street scene may start here and now (its chance aside)
    class Director
    {
    public:
        bool open(const std::filesystem::path &modDir); // false: the lists are not there
        std::vector<Start> poll(const Now &now, size_t room); // at most `room` scripts to start now
        // never: this script file asks for something this build does not have; else the place rests for `restMs` (nothing: it may come back at once)
        void ended(const std::string &key, bool never, uint32_t now = 0, uint32_t restMs = 0);
        void done(const std::string &key) { m_done.insert(key); } // the scene is over: it comes back when the camera left the place and returns
        bool has(const std::string &function) const;
        using TextAt = std::function<bool(uint32_t, std::string &)>;
        uint32_t call(const std::string &function, std::vector<uint32_t> args, const memshim::Guest &g, uint32_t ms, const TextAt &textAt); // args as the script gives them (last first)
        const Lists &lists() const { return m_lists; }
        size_t running() const { return m_live.size(); }
        size_t failedFiles() const { return m_failed.size(); }

    private:
        uint32_t random();
        uint32_t idOf(const memshim::Guest &g, const std::string &name);
        uint32_t charModel(const memshim::Guest &g, int style, int stat, int sex);
        uint32_t vehicleModel(const memshim::Guest &g, int style);
        bool shut(const float at[3], int mode) const;
        std::filesystem::path file(const std::string &section, const std::string &script) const;

        std::filesystem::path m_dir; // .../CLEO/Urbanize
        Lists m_lists;
        std::map<std::string, uint32_t> m_ids;
        std::map<uint32_t, std::vector<size_t>> m_byModel; // model -> the object triggers
        std::map<uint32_t, int> m_chance;                  // model -> set by a script
        std::set<uint32_t> m_seenObjects, m_seenPeople;
        std::set<std::string> m_live, m_failed, m_done;
        std::map<std::string, std::string> m_fileOf; // key -> the script file
        std::map<std::string, uint32_t> m_rest;      // key -> not before
        std::vector<std::pair<Zone, uint32_t>> m_messed; // a place that was shot up, until when
        uint32_t m_rng = 2463534242u;
        uint32_t m_nodeAt = 0; // [sa] the last look for a street scene's spot
    };
}
