// [sa] See sa_trainer_lists.h.
#include "game/sa_trainer_lists.h"

#include "game/sa_newids.h"
#include "game/sa_newweapons.h"

#include <deque>
#include <mutex>
#include <string>
#include <utility>

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <cstring>

namespace gtasa::trainer::lists
{
    namespace
    {
        constexpr const char *kModVehicles = "Mod vehicles"; // [sa] a mod's new vehicles (sa_newids.h)
        struct V
        {
            int id;
            const char *name;
        };
        const V kVehicles[] = {
            {400, "Landstalker"}, {401, "Bravura"}, {402, "Buffalo"}, {403, "Linerunner"}, {404, "Perennial"}, {405, "Sentinel"},
            {406, "Dumper"}, {407, "Fire Truck"}, {408, "Trashmaster"}, {409, "Stretch"}, {410, "Manana"}, {411, "Infernus"},
            {412, "Voodoo"}, {413, "Pony"}, {414, "Mule"}, {415, "Cheetah"}, {416, "Ambulance"}, {417, "Leviathan"},
            {418, "Moonbeam"}, {419, "Esperanto"}, {420, "Taxi"}, {421, "Washington"}, {422, "Bobcat"}, {423, "Mr. Whoopee"},
            {424, "BF Injection"}, {425, "Hunter"}, {426, "Premier"}, {427, "Enforcer"}, {428, "Securicar"}, {429, "Banshee"},
            {430, "Predator"}, {431, "Bus"}, {432, "Rhino"}, {433, "Barracks"}, {434, "Hotknife"}, {435, "Articulated Trailer 1"},
            {436, "Previon"}, {437, "Coach"}, {438, "Cabbie"}, {439, "Stallion"}, {440, "Rumpo"}, {441, "RC Bandit"},
            {442, "Romero"}, {443, "Packer"}, {444, "Monster"}, {445, "Admiral"}, {446, "Squalo"}, {447, "Seasparrow"},
            {448, "Pizzaboy"}, {449, "Tram"}, {450, "Articulated Trailer 2"}, {451, "Turismo"}, {452, "Speeder"}, {453, "Reefer"},
            {454, "Tropic"}, {455, "Flatbed"}, {456, "Yankee"}, {457, "Caddy"}, {458, "Solair"}, {459, "Berkley's RC Van"},
            {460, "Skimmer"}, {461, "PCJ-600"}, {462, "Faggio"}, {463, "Freeway"}, {464, "RC Baron"}, {465, "RC Raider"},
            {466, "Glendale"}, {467, "Oceanic"}, {468, "Sanchez"}, {469, "Sparrow"}, {470, "Patriot"}, {471, "Quad"},
            {472, "Coastguard"}, {473, "Dinghy"}, {474, "Hermes"}, {475, "Sabre"}, {476, "Rustler"}, {477, "ZR-350"},
            {478, "Walton"}, {479, "Regina"}, {480, "Comet"}, {481, "BMX"}, {482, "Burrito"}, {483, "Camper"},
            {484, "Marquis"}, {485, "Baggage"}, {486, "Dozer"}, {487, "Maverick"}, {488, "News Chopper"}, {489, "Rancher"},
            {490, "FBI Rancher"}, {491, "Virgo"}, {492, "Greenwood"}, {493, "Jetmax"}, {494, "Hotring Racer"}, {495, "Sandking"},
            {496, "Blista Compact"}, {497, "Police Maverick"}, {498, "Boxville"}, {499, "Benson"}, {500, "Mesa"}, {501, "RC Goblin"},
            {502, "Hotring Racer 2"}, {503, "Hotring Racer 3"}, {504, "Bloodring Banger"}, {505, "Rancher (lure)"}, {506, "Super GT"},
            {507, "Elegant"}, {508, "Journey"}, {509, "Bike"}, {510, "Mountain Bike"}, {511, "Beagle"}, {512, "Cropduster"},
            {513, "Stuntplane"}, {514, "Tanker"}, {515, "Roadtrain"}, {516, "Nebula"}, {517, "Majestic"}, {518, "Buccaneer"},
            {519, "Shamal"}, {520, "Hydra"}, {521, "FCR-900"}, {522, "NRG-500"}, {523, "HPV1000"}, {524, "Cement Truck"},
            {525, "Tow Truck"}, {526, "Fortune"}, {527, "Cadrona"}, {528, "FBI Truck"}, {529, "Willard"}, {530, "Forklift"},
            {531, "Tractor"}, {532, "Combine Harvester"}, {533, "Feltzer"}, {534, "Remington"}, {535, "Slamvan"}, {536, "Blade"},
            {537, "Freight (train)"}, {538, "Brownstreak (train)"}, {539, "Vortex"}, {540, "Vincent"}, {541, "Bullet"}, {542, "Clover"},
            {543, "Sadler"}, {544, "Fire Truck (ladder)"}, {545, "Hustler"}, {546, "Intruder"}, {547, "Primo"}, {548, "Cargobob"},
            {549, "Tampa"}, {550, "Sunrise"}, {551, "Merit"}, {552, "Utility Van"}, {553, "Nevada"}, {554, "Yosemite"},
            {555, "Windsor"}, {556, "Monster 2"}, {557, "Monster 3"}, {558, "Uranus"}, {559, "Jester"}, {560, "Sultan"},
            {561, "Stratum"}, {562, "Elegy"}, {563, "Raindance"}, {564, "RC Tiger"}, {565, "Flash"}, {566, "Tahoma"},
            {567, "Savanna"}, {568, "Bandito"}, {569, "Freight flat trailer"}, {570, "Streak trailer"}, {571, "Kart"}, {572, "Mower"},
            {573, "Dune"}, {574, "Sweeper"}, {575, "Broadway"}, {576, "Tornado"}, {577, "AT-400"}, {578, "DFT-30"},
            {579, "Huntley"}, {580, "Stafford"}, {581, "BF-400"}, {582, "Newsvan"}, {583, "Tug"}, {584, "Petrol Trailer"},
            {585, "Emperor"}, {586, "Wayfarer"}, {587, "Euros"}, {588, "Hotdog"}, {589, "Club"}, {590, "Freight box trailer"},
            {591, "Articulated Trailer 3"}, {592, "Andromada"}, {593, "Dodo"}, {594, "RC Cam"}, {595, "Launch"}, {596, "Police Car (LS)"},
            {597, "Police Car (SF)"}, {598, "Police Car (LV)"}, {599, "Police Ranger"}, {600, "Picador"}, {601, "S.W.A.T."}, {602, "Alpha"},
            {603, "Phoenix"}, {604, "Glendale (damaged)"}, {605, "Sadler (damaged)"}, {606, "Baggage Trailer"}, {607, "Baggage Trailer 2"},
            {608, "Tug Stairs Trailer"}, {609, "Boxville (black)"}, {610, "Farm Trailer"}, {611, "Utility Trailer"},
        };

        // The categories as players know them (the order here is the order of the chips in the menu).
        struct Cat
        {
            const char *name;
            std::vector<int> ids;
        };
        const std::vector<Cat> &vehicleCats()
        {
            static const std::vector<Cat> c = {
                {"Sports cars", {402, 411, 415, 429, 451, 477, 480, 494, 502, 503, 506, 541, 558, 559, 560, 561, 562, 565, 587, 602, 603}},
                {"Lowriders", {412, 475, 518, 534, 535, 536, 567, 575, 576}},
                {"Muscle / Classic", {419, 434, 439, 474, 491, 504, 526, 533, 542, 545, 549, 555, 566}},
                {"Sedans", {405, 409, 421, 426, 445, 466, 467, 492, 507, 516, 529, 540, 546, 547, 550, 551, 580, 585, 604}},
                {"Compact", {401, 410, 436, 496, 517, 527, 589}},
                {"Wagons / Vans", {404, 413, 418, 440, 458, 459, 479, 482, 483, 498, 508, 552, 582, 609}},
                {"SUVs / Off-road", {400, 422, 424, 470, 478, 489, 495, 500, 505, 543, 554, 568, 573, 579, 600, 605}},
                {"Trucks / Heavy", {403, 406, 414, 443, 455, 456, 486, 499, 514, 515, 524, 578}},
                {"Buses", {431, 437}},
                {"Emergency", {407, 416, 427, 428, 432, 433, 490, 528, 544, 596, 597, 598, 599, 601}},
                {"Service", {408, 420, 438, 457, 485, 525, 530, 531, 532, 572, 574, 583}},
                {"Bikes", {448, 461, 462, 463, 468, 471, 481, 509, 510, 521, 522, 523, 581, 586}},
                {"Boats", {430, 446, 452, 453, 454, 472, 473, 484, 493, 595}},
                {"Planes", {460, 476, 511, 512, 513, 519, 520, 553, 577, 592, 593}},
                {"Helicopters", {417, 425, 447, 469, 487, 488, 497, 548, 563}},
                {"RC vehicles", {441, 464, 465, 501, 564, 594}},
                {"Trains / Trams", {449, 537, 538, 569, 570, 590}},
                {"Trailers", {435, 450, 584, 591, 606, 607, 608, 610, 611}},
                {"Special / Novelty", {423, 442, 444, 539, 556, 557, 571, 588}},
            };
            return c;
        }
        const char *vehicleCategory(int id)
        {
            for (const Cat &c : vehicleCats())
                for (int v : c.ids)
                    if (v == id)
                        return c.name;
            return "Special / Novelty";
        }
        bool nameLess(const Item &a, const Item &b)
        {
            const char *x = a.name, *y = b.name;
            for (; *x && *y; ++x, ++y)
            {
                const int cx = std::tolower(static_cast<unsigned char>(*x)), cy = std::tolower(static_cast<unsigned char>(*y));
                if (cx != cy)
                    return cx < cy;
            }
            if (*x != *y)
                return *x == 0;
            return a.id < b.id;
        }
        void sortByName(std::vector<Item> &v) { std::stable_sort(v.begin(), v.end(), nameLess); }
    }

    const std::vector<Item> &vehicles()
    {
        // [sa] + the mods' new vehicles (sa_newids.h), named by their model; rebuilt when that list changes (earlier lists stay
        // alive: callers keep references)
        static std::mutex m;
        static std::deque<std::vector<Item>> built;
        static std::deque<std::string> names;
        static std::vector<std::pair<int, std::string>> builtFor;
        std::vector<std::pair<int, std::string>> now;
        for (const gtasa::newids::NewModel &nm : gtasa::newids::models())
            if (nm.kind == "vehicle" && nm.ideId >= 0)
                now.emplace_back(nm.ideId, nm.name);
        std::lock_guard<std::mutex> lock(m);
        if (built.empty() || now != builtFor)
        {
            std::vector<Item> out;
            for (const V &e : kVehicles)
                out.push_back({e.id, e.name, vehicleCategory(e.id), ""});
            for (const auto &[id, name] : now)
            {
                names.push_back(name);
                out.push_back({id, names.back().c_str(), kModVehicles, "a mod's new vehicle"});
            }
            sortByName(out);
            built.push_back(std::move(out));
            builtFor = std::move(now);
        }
        return built.back();
    }

    namespace
    {
        const char *weaponCategory(int id)
        {
            if (id >= 1 && id <= 9)
                return "Melee";
            if (id >= 10 && id <= 15)
                return "Novelty";
            if (id >= 16 && id <= 18)
                return "Thrown";
            if (id >= 22 && id <= 24)
                return "Handguns";
            if (id >= 25 && id <= 27)
                return "Shotguns";
            if (id == 28 || id == 29 || id == 32)
                return "Submachine guns";
            if (id == 30 || id == 31)
                return "Assault rifles";
            if (id == 33 || id == 34)
                return "Rifles";
            if (id >= 35 && id <= 38)
                return "Heavy";
            return "Equipment";
        }
    }

    const std::vector<Item> &vehicleCategories()
    {
        static const std::vector<Item> v = [] {
            std::vector<Item> out;
            int i = 0;
            for (const Cat &c : vehicleCats())
                out.push_back({i++, c.name, "", ""});
            out.push_back({i++, kModVehicles, "", ""}); // [sa] new vehicles of the mods
            return out;
        }();
        return v;
    }
    const std::vector<Item> &weaponCategories()
    {
        // dup-ok: a data table (id, name rows), not copied code
        static const std::vector<Item> v = {{0, "Melee", "", ""}, {1, "Novelty", "", ""}, {2, "Thrown", "", ""}, {3, "Handguns", "", ""},
                                            {4, "Shotguns", "", ""}, {5, "Submachine guns", "", ""}, {6, "Assault rifles", "", ""},
                                            {7, "Rifles", "", ""}, {8, "Heavy", "", ""}, {9, "Equipment", "", ""}, {10, "Mod weapons", "", ""}};
        return v;
    }
    const std::vector<Item> &pedCategories()
    {
        // dup-ok: a data table (id, name rows), not copied code
        static const std::vector<Item> v = {{0, "Gangs", "", ""}, {1, "Mafia & criminals", "", ""}, {2, "Police & military", "", ""},
                                            {3, "Medics & fire", "", ""}, {4, "Workers & service", "", ""}, {5, "Civilian men", "", ""},
                                            {6, "Civilian women", "", ""}, {7, "Prostitutes", "", ""}, {8, "Special / Novelty", "", ""}};
        return v;
    }

    const std::vector<Item> &weapons()
    {
        // dup-ok: a data table (id, name rows), not copied code
        static const std::vector<Item> base = {
            {1, "Brass Knuckles", "", ""}, {2, "Golf Club", "", ""}, {3, "Nightstick", "", ""}, {4, "Knife", "", ""},
            {5, "Baseball Bat", "", ""}, {6, "Shovel", "", ""}, {7, "Pool Cue", "", ""}, {8, "Katana", "", ""},
            {9, "Chainsaw", "", ""}, {10, "Purple Dildo", "", ""}, {11, "Dildo", "", ""}, {12, "Vibrator", "", ""},
            {14, "Flowers", "", ""}, {15, "Cane", "", ""}, {16, "Grenade", "", ""}, {17, "Tear Gas", "", ""},
            {18, "Molotov Cocktail", "", ""}, {22, "9mm Pistol", "", ""}, {23, "Silenced 9mm", "", ""}, {24, "Desert Eagle", "", ""},
            {25, "Shotgun", "", ""}, {26, "Sawn-off Shotgun", "", ""}, {27, "Combat Shotgun", "", ""}, {28, "Micro SMG", "", ""},
            {29, "MP5", "", ""}, {30, "AK-47", "", ""}, {31, "M4", "", ""}, {32, "Tec-9", "", ""},
            {33, "Country Rifle", "", ""}, {34, "Sniper Rifle", "", ""}, {35, "RPG", "", ""}, {36, "Heat-seeking RPG", "", ""},
            {37, "Flamethrower", "", ""}, {38, "Minigun", "", ""}, {39, "Satchel Charge", "", ""}, {40, "Detonator", "", ""},
            {41, "Spray Can", "", ""}, {42, "Fire Extinguisher", "", ""}, {43, "Camera", "", ""}, {44, "Night Vision", "", ""},
            {45, "Thermal Goggles", "", ""}, {46, "Parachute", "", ""},
        };
        // [sa] + the mods' new weapons (sa_newweapons.h), rebuilt when that list changes (as vehicles() above)
        static std::mutex m;
        static std::deque<std::vector<Item>> built;
        static std::deque<std::string> names;
        static std::vector<std::string> builtFor;
        std::vector<std::string> now;
        for (const gtasa::newweapons::Type &t : gtasa::newweapons::types())
            now.push_back(t.name);
        std::lock_guard<std::mutex> lock(m);
        if (built.empty() || now != builtFor)
        {
            std::vector<Item> out = base;
            for (Item &it : out)
                it.cat = weaponCategory(it.id);
            for (size_t i = 0; i < now.size(); ++i)
            {
                names.push_back(now[i]);
                out.push_back({gtasa::newweapons::kFirstTrainerId + static_cast<int>(i), names.back().c_str(), "Mod weapons", "a mod's new weapon"});
            }
            sortByName(out);
            built.push_back(std::move(out));
            builtFor = std::move(now);
        }
        return built.back();
    }

    const std::vector<Item> &weather()
    {
        // dup-ok: a data table (id, name rows), not copied code
        static const std::vector<Item> base = {
            {0, "Extra sunny (LA)", "", ""}, {1, "Sunny (LA)", "", ""}, {2, "Extra sunny, smog (LA)", "", ""},
            {3, "Sunny, smog (LA)", "", ""}, {4, "Cloudy (LA)", "", ""}, {5, "Sunny (SF)", "", ""},
            {6, "Extra sunny (SF)", "", ""}, {7, "Cloudy (SF)", "", ""}, {8, "Rainy (SF)", "", ""}, {9, "Foggy (SF)", "", ""},
            {10, "Sunny (Vegas)", "", ""}, {11, "Extra sunny (Vegas)", "", ""}, {12, "Cloudy (Vegas)", "", ""},
            {13, "Extra sunny (countryside)", "", ""}, {14, "Sunny (countryside)", "", ""}, {15, "Cloudy (countryside)", "", ""},
            {16, "Rainy (countryside)", "", ""}, {17, "Extra sunny (desert)", "", ""}, {18, "Sunny (desert)", "", ""},
            {19, "Sandstorm (desert)", "", ""},
        };
        static const std::vector<Item> v = [] {
            std::vector<Item> out = base;
            sortByName(out);
            return out;
        }();
        return v;
    }

    const std::vector<Item> &cheats()
    {
        static const std::vector<Item> v = {
            {3, "HESOYAM: health, armour, $250,000", "player", ""}, {0, "Weapon set 1 (thug's tools)", "weapons", ""},
            {1, "Weapon set 2 (professional tools)", "weapons", ""}, {2, "Weapon set 3 (nutter tools)", "weapons", ""},
            {4, "Wanted level +2", "wanted", ""}, {5, "Clear the wanted level", "wanted", ""},
            {6, "Sunny weather", "weather", ""}, {7, "Extra sunny weather", "weather", ""}, {8, "Cloudy weather", "weather", ""},
            {9, "Rainy weather", "weather", ""}, {10, "Foggy weather", "weather", ""},
        };
        return v;
    }

    namespace
    {
        struct P
        {
            int id;
            const char *name, *type;
        };
        const P kPeds[] = {
#include "game/sa_trainer_peds.inc"
        };
        // Sub-group label of a gang / mafia ped (by the model-name prefix of PEDS.IDE), "" otherwise
        const char *pedSub(const char *type, const char *name)
        {
            if (!std::strcmp(type, "GANG1")) return "Ballas";
            if (!std::strcmp(type, "GANG2")) return "Grove Street";
            if (!std::strcmp(type, "GANG3")) return "Vagos";
            if (!std::strcmp(type, "GANG4")) return "San Fierro Rifa";
            if (!std::strcmp(type, "GANG5")) return "Da Nang Boys";
            if (!std::strcmp(type, "GANG6")) return "Mafia (Las Venturas)";
            if (!std::strcmp(type, "GANG7")) return "Triads";
            if (!std::strcmp(type, "GANG8")) return "Varrios Los Aztecas";
            if (!std::strncmp(name, "maff", 4) || !std::strcmp(name, "mafboss")) return "Mafia";
            if (!std::strcmp(type, "COP")) return "";
            return "";
        }
        bool oneOf(int id, std::initializer_list<int> ids)
        {
            for (int v : ids)
                if (v == id)
                    return true;
            return false;
        }
        // categories: see pedCategories()
        const char *pedCategory(const P &e)
        {
            const char *t = e.type;
            if (e.id == 0)
                return "Special / Novelty";
            if (!std::strncmp(t, "GANG", 4))
                return "Gangs";
            if (!std::strcmp(t, "COP"))
                return "Police & military";
            if (!std::strcmp(t, "MEDIC") || !std::strcmp(t, "FIREMAN"))
                return "Medics & fire";
            if (!std::strcmp(t, "PROSTITUTE"))
                return "Prostitutes";
            if (!std::strcmp(t, "CRIMINAL"))
                return "Mafia & criminals";
            // girlfriends, Elvis, boxers, bikers, hecklers, vendors: the game's odd ones out
            if (oneOf(e.id, {80, 81, 82, 83, 84, 190, 191, 192, 193, 194, 195, 247, 248, 254, 258, 259, 264, 249, 209, 210}))
                return "Special / Novelty";
            // people at work (construction, mechanic, pilot, security, bouncers, waiters, barbers, clerks ...)
            if (oneOf(e.id, {27, 50, 61, 70, 71, 76, 153, 155, 163, 164, 165, 166, 167, 176, 177, 179, 189, 205, 211, 214,
                              217, 252, 253, 255, 260, 261, 156}))
                return "Workers & service";
            return !std::strcmp(t, "CIVFEMALE") ? "Civilian women" : "Civilian men";
        }
    }

    const std::vector<Item> &peds()
    {
        static const std::vector<Item> v = [] {
            std::vector<Item> out;
            for (const P &e : kPeds)
            {
                if (e.id >= 290 && e.id <= 299) // special slots: story characters loaded by name (not supported here)
                    continue;
                out.push_back({e.id, e.id == 0 ? "CJ (player model)" : e.name, pedCategory(e), pedSub(e.type, e.name)});
            }
            sortByName(out);
            return out;
        }();
        return v;
    }

    int pedType(int model)
    {
        // ePedType: 4 CIVMALE, 5 CIVFEMALE, 6 COP, 7.. GANG1-10, 17 DEALER, 18 MEDIC, 19 FIREMAN, 20 CRIMINAL, 21 BUM, 22 PROSTITUTE
        static const struct
        {
            const char *name;
            int v;
        } t[] = {{"PLAYER1", 0}, {"CIVMALE", 4}, {"CIVFEMALE", 5}, {"COP", 6}, {"GANG1", 7}, {"GANG2", 8}, {"GANG3", 9}, {"GANG4", 10},
                 {"GANG5", 11}, {"GANG6", 12}, {"GANG7", 13}, {"GANG8", 14}, {"GANG9", 15}, {"GANG10", 16}, {"DEALER", 17},
                 {"MEDIC", 18}, {"FIREMAN", 19}, {"CRIMINAL", 20}, {"BUM", 21}, {"PROSTITUTE", 22}};
        for (const P &e : kPeds)
            if (e.id == model)
                for (const auto &x : t)
                    if (!std::strcmp(x.name, e.type))
                        return x.v;
        return 4;
    }

    const char *nameOf(const std::vector<Item> &list, int id, const char *fallback)
    {
        for (const Item &it : list)
            if (it.id == id)
                return it.name;
        return fallback;
    }
}
