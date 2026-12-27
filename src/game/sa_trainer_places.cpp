// [sa] See sa_trainer_places.h.
#include "game/sa_trainer_places.h"
#include "game/sa_guest.h"
#include "ui/gametext.h" // TR_NOOP: names shown by the trainer

#include <cmath>
#include <string_view>

namespace gtasa::trainer::places
{
    const Place &drivingSchoolInterior()
    {
        static const Place p{"Schools", TR_NOOP("Driving School (inside)"), -2029.8f, -119.6f, 1035.2f, false, 3};
        return p;
    }
    std::vector<Place> schoolPlaces()
    {
        std::vector<Place> out{drivingSchoolInterior()};
        bool seen[4] = {false, false, false, false};
        namespace n = addr::net;
        for (uint32_t i = 0; i < n::kTraceCount; ++i)
        {
            const uint32_t t = addr::kRadarTrace + i * n::kTraceSize;
            const uint8_t *ram = trainer::guestRam();
            if (!ram || !sa_guest::inRam(t, n::kTraceSize) || !(ram[t + n::kTraceFlags] & n::kTraceInUse))
                continue;
            const float x = sa_guest::rdf(t + n::kTracePos), y = sa_guest::rdf(t + n::kTracePos + 4),
                        z = sa_guest::rdf(t + n::kTracePos + 8);
            const School school = schoolOfTrace(ram[t + n::kTraceSprite], x, y);
            const size_t k = static_cast<size_t>(school);
            if (!k || seen[k] || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
                std::fabs(x) > 4096.0f || std::fabs(y) > 4096.0f || z < -100.0f || z > 1200.0f)
                continue;
            seen[k] = true;
            const char *label = school == School::Driving ? TR_NOOP("Driving School (map marker)")
                              : school == School::Bike ? TR_NOOP("Bike School (map marker)") : TR_NOOP("Boat School (map marker)");
            out.push_back({"Schools", label, x, y, z, true});
        }
        for (const Place &p : all())
            if (std::string_view(p.name) == "Verdant Meadows hangar")
                out.push_back({"Schools", TR_NOOP("Flying School (near the hangar)"), p.x, p.y, p.z, true, p.interior});
        return out;
    }
    const std::vector<Place> &all()
    {
        static const std::vector<Place> v = {
            // Los Santos
            {"Los Santos", "Grove Street (home)", 2495.3f, -1688.5f, 14.5f, false},
            {"Los Santos", "Ganton Gym", 2229.8f, -1721.2f, 14.0f, false},
            {"Los Santos", "Idlewood Pizza Stack", 2105.3f, -1806.5f, 14.0f, false},
            {"Los Santos", "Pig Pen (strip club)", 2421.8f, -1219.3f, 26.0f, false},
            {"Los Santos", "Glen Park", 1969.0f, -1200.0f, 26.0f, false},
            {"Los Santos", "City Hall (Commerce)", 1481.0f, -1750.0f, 16.0f, false},
            {"Los Santos", "Police Department (Mulholland)", 1553.0f, -1675.0f, 16.7f, false},
            {"Los Santos", "Madd Dogg's Mansion (Richman)", 1259.0f, -785.5f, 92.5f, false},
            {"Los Santos", "Vinewood Hills (Mulholland road)", 1442.4f, -880.0f, 54.0f, false},
            {"Los Santos", "Los Santos Stadium", 2695.0f, -1704.0f, 12.5f, false},
            {"Los Santos", "Santa Maria Beach pier", 369.0f, -2036.0f, 8.5f, true},
            {"Airports", "Los Santos Airport (terminal)", 1652.0f, -2334.0f, 14.0f, false},
            {"Los Santos", "Ocean Docks", 2749.0f, -2450.0f, 14.0f, false},
            // San Fierro
            {"San Fierro", "Transfender (Doherty)", -1936.0f, 238.0f, 35.0f, false},
            {"San Fierro", "Wheel Arch Angels", -2705.0f, 206.0f, 5.0f, false},
            {"San Fierro", "Zero's RC Shop", -2240.5f, 130.0f, 35.8f, false},
            {"San Fierro", "Police Department (Garcia)", -1605.0f, 711.0f, 14.5f, false},
            {"Airports", "San Fierro: Easter Bay Airport", -1422.0f, -288.0f, 14.7f, false},
            // Las Venturas
            {"Las Venturas", "Four Dragons Casino (outside)", 2035.0f, 1008.0f, 11.5f, false},
            {"Las Venturas", "Caligula's Palace", 2196.9f, 1677.0f, 13.0f, false},
            {"Las Venturas", "Come-A-Lot", 2323.0f, 1283.0f, 98.0f, false},
            {"Las Venturas", "Pirates in Men's Pants", 2004.0f, 1537.0f, 14.0f, false},
            {"Las Venturas", "Police Department", 2287.0f, 2431.0f, 11.5f, false},
            {"Airports", "Las Venturas Airport", 1695.0f, 1447.0f, 11.5f, false},
            // Countryside and desert
            {"Countryside / desert", "Mount Chiliad (upper slope)", -2325.0f, -1635.0f, 486.0f, true},
            {"Airports", "Area 69 (gate)", 213.0f, 1865.0f, 14.0f, false},
            {"Airports", "Verdant Meadows airstrip", 435.0f, 2487.0f, 17.0f, true},
            {"Countryside / desert", "Fort Carson", -180.0f, 1090.0f, 20.0f, true},
            {"Countryside / desert", "El Castillo del Diablo", -370.0f, 2250.0f, 45.0f, true},
            {"Countryside / desert", "Angel Pine", -2085.0f, -2430.0f, 31.0f, true},
            {"Countryside / desert", "Palomino Creek", 2295.0f, 52.0f, 27.0f, true},
            {"Countryside / desert", "Blueberry", 250.0f, -165.0f, 3.5f, true},
            // [sa] more places (public map coordinates; the safe teleport settles on the ground; `approx` = not checked by eye)
            {"Los Santos", "Verona Beach", 850.0f, -1840.0f, 12.5f, true},
            {"Los Santos", "Jefferson Motel", 2220.0f, -1150.0f, 26.0f, false},
            {"Los Santos", "Vinewood sign (hills)", 1440.0f, -800.0f, 90.0f, true},
            {"Los Santos", "Rodeo (shopping)", 450.0f, -1480.0f, 30.0f, true},
            {"Los Santos", "Market (Los Santos train station)", 820.0f, -1360.0f, 14.0f, false},
            {"Los Santos", "Willowfield stadium", 2695.0f, -1700.0f, 12.0f, true},
            {"Los Santos", "East Beach (Playa del Seville)", 2750.0f, -2000.0f, 14.0f, true},
            {"Los Santos", "Mulholland Intersection", 1000.0f, -935.0f, 42.5f, true},
            {"Los Santos", "Santa Maria Beach (Ferris wheel)", 380.0f, -2030.0f, 10.0f, true},
            {"Los Santos", "Los Santos Mulholland Bridge", 1370.0f, -1000.0f, 48.0f, true},
            {"San Fierro", "Gant Bridge (middle)", -2670.0f, 1550.0f, 70.0f, true},
            {"San Fierro", "Gant Bridge (south end, Paradiso)", -2690.0f, 1200.0f, 58.0f, true},
            {"San Fierro", "Downtown (Financial District)", -1750.0f, 950.0f, 26.0f, false},
            {"San Fierro", "Cranberry Station", -1960.0f, 140.0f, 28.0f, false},
            {"San Fierro", "Garcia (Misty's)", -2160.0f, 210.0f, 36.0f, true},
            {"San Fierro", "Hashbury", -2490.0f, -110.0f, 27.0f, true},
            {"San Fierro", "Ocean Flats", -2900.0f, -200.0f, 6.0f, true},
            {"San Fierro", "Paradiso", -2650.0f, 800.0f, 50.0f, true},
            {"San Fierro", "Juniper Hill", -2400.0f, 1000.0f, 48.0f, true},
            {"San Fierro", "Bayside Marina", -2450.0f, 2330.0f, 5.0f, true},
            {"Las Venturas", "The Visage (hotel)", 2110.0f, 1900.0f, 12.0f, true},
            {"Las Venturas", "Starfish Casino", 2240.0f, 1280.0f, 12.0f, true},
            {"Las Venturas", "Camel's Toe", 2220.0f, 1260.0f, 12.0f, true},
            {"Las Venturas", "Emerald Isle", 2100.0f, 2100.0f, 11.5f, true},
            {"Las Venturas", "Old Venturas Strip", 2400.0f, 2020.0f, 11.5f, true},
            {"Las Venturas", "Linden Station", 2850.0f, 1280.0f, 12.0f, true},
            {"Las Venturas", "Julius Thruway (north)", 2650.0f, 2600.0f, 11.5f, true},
            {"Las Venturas", "Rockshore West", 2400.0f, 2370.0f, 11.5f, true},
            {"Countryside / desert", "Mount Chiliad summit", -2318.0f, -1624.0f, 490.0f, true},
            {"Countryside / desert", "Mount Chiliad (foot, Back o Beyond)", -1100.0f, -1700.0f, 76.0f, true},
            {"Countryside / desert", "Sherman Dam", -880.0f, 2040.0f, 38.0f, true},
            {"Countryside / desert", "Hunter Quarry", 600.0f, 870.0f, -15.0f, true},
            {"Countryside / desert", "Lil' Probe Inn", -85.0f, 1360.0f, 12.0f, true},
            {"Countryside / desert", "The Big Ear", -300.0f, 1530.0f, 80.0f, true},
            {"Countryside / desert", "Las Barrancas", -800.0f, 1550.0f, 28.0f, true},
            {"Countryside / desert", "Las Brujas", -750.0f, 2200.0f, 40.0f, true},
            {"Countryside / desert", "Tierra Robada (bridge)", -1100.0f, 1500.0f, 30.0f, true},
            {"Countryside / desert", "Easter Bay Chemicals", -1010.0f, -680.0f, 33.0f, true},
            {"Countryside / desert", "Green Palms (Angel Pine road)", -2250.0f, -2320.0f, 32.0f, true},
            {"Countryside / desert", "Dillimore (police)", 625.0f, -570.0f, 17.0f, false},
            {"Countryside / desert", "Montgomery", 1250.0f, 300.0f, 20.0f, true},
            {"Countryside / desert", "Flint Range (Flint County)", -150.0f, -1500.0f, 22.0f, true},
            {"Countryside / desert", "Leafy Hollow", -1150.0f, -1120.0f, 130.0f, true},
            {"Airports", "Verdant Meadows hangar", 415.0f, 2540.0f, 17.0f, true},
            {"Airports", "Area 69 runway", 280.0f, 2000.0f, 18.0f, true},
            {"Airports", "Las Venturas Airport (runway)", 1500.0f, 1500.0f, 11.5f, true},
            {"Airports", "San Fierro: Easter Bay runway", -1250.0f, -250.0f, 14.5f, true},
            {"Airports", "Los Santos Airport (runway)", 1950.0f, -2480.0f, 14.0f, true},
            {"Airports", "Abandoned airport (Bone County)", 400.0f, 2500.0f, 17.0f, true},
            {"Airports", "Fort Carson helipad (hills)", -230.0f, 1040.0f, 20.0f, true},
            // safehouses (the exteriors; the doors open the interiors)
            {"Safehouses", "Ganton (Grove Street)", 2495.0f, -1688.5f, 14.0f, false},
            {"Safehouses", "Santa Maria Beach", 312.0f, -1790.0f, 5.0f, true},
            {"Safehouses", "Verdant Bluffs", 1140.0f, -1550.0f, 13.5f, true},
            {"Safehouses", "Doherty (Wheel Arch Angels road)", -2100.0f, 350.0f, 36.0f, true},
            {"Safehouses", "Hashbury (San Fierro)", -2454.0f, -130.0f, 26.0f, true},
            {"Safehouses", "Prickle Pine (Las Venturas)", 1280.0f, 2530.0f, 11.0f, true},
            {"Safehouses", "Redsands West (Las Venturas)", 1050.0f, 2060.0f, 11.0f, true},
            {"Safehouses", "Rockshore West (Las Venturas)", 2450.0f, 2540.0f, 11.0f, true},
            {"Safehouses", "Fort Carson", -370.0f, 1130.0f, 20.0f, true},
            {"Safehouses", "Verdant Meadows", 400.0f, 2480.0f, 17.0f, true},
            {"Safehouses", "Angel Pine", -2105.0f, -2415.0f, 31.0f, true},
            {"Safehouses", "Palomino Creek", 2320.0f, 40.0f, 27.0f, true},
            {"Safehouses", "El Quebrados", -1480.0f, 2610.0f, 56.0f, true},
            {"Safehouses", "Calton Heights (San Fierro)", -2160.0f, 740.0f, 55.0f, true},
            {"Safehouses", "Chinatown (San Fierro)", -2160.0f, 705.0f, 55.0f, true},
            // Interiors (public interior-id list): the 4th field is the interior id; the teleport selects it before the move
            {"Interiors", "Ganton Gym (inside)", 772.1f, -3.9f, 1001.0f, false, 5},
            {"Interiors", "Ammu-Nation 1 (inside)", 285.8f, -41.8f, 1002.0f, false, 1},
            {"Interiors", "24/7 shop (inside)", -25.9f, -185.9f, 1004.0f, false, 17},
            // [sa] more interiors (public interior-id list)
            {"Interiors", "Burger Shot (inside)", 376.0f, -65.8f, 1001.5f, false, 10},
            {"Interiors", "Well Stacked Pizza (inside)", 372.4f, -131.7f, 1001.5f, false, 5},
            {"Interiors", "Cluckin' Bell (inside)", 369.6f, -4.5f, 1001.9f, false, 9},
            {"Interiors", "Zero's RC Shop (inside)", -2240.5f, 137.1f, 1035.4f, false, 6},
            {"Interiors", "Cobra gym, San Fierro (inside)", 774.2f, -48.9f, 1000.6f, false, 6},
            {"Interiors", "Below the Belt gym, Las Venturas (inside)", 773.6f, -77.1f, 1000.7f, false, 7},
            {"Interiors", "Pig Pen strip club (inside)", 1204.8f, -11.6f, 1000.9f, false, 2},
            {"Interiors", "Brothel (inside)", 942.2f, -16.5f, 1000.9f, false, 3},
            {"Interiors", "Caligula's casino (inside)", 2233.8f, 1712.2f, 1011.8f, false, 1},
            {"Interiors", "Four Dragons casino (inside)", 2016.3f, 1017.8f, 996.9f, false, 10},
            {"Interiors", "CJ's house, Grove Street (safehouse)", 2496.0f, -1695.2f, 1014.7f, false, 3},
            {"Interiors", "Madd Dogg's mansion (inside)", 1267.7f, -781.3f, 1091.9f, false, 5},
            {"Interiors", "Binco clothes (inside)", 207.7f, -109.0f, 1005.1f, false, 15},
            {"Interiors", "Barber, Idlewood (inside)", 411.6f, -21.4f, 1001.8f, false, 2},
            {"Interiors", "Alhambra club (inside)", 493.4f, -22.7f, 1000.7f, false, 17},
            {"Interiors", "Police station, Los Santos (inside)", 246.8f, 63.9f, 1003.6f, false, 6},
            {"Interiors", "8-Track stadium (inside)", -1398.1f, -217.0f, 1051.1f, false, 7},
            // [sa] the game's two-player markers (main.scm CREATE_PICKUP type 21; the first ten exist from the start of a game,
            // the others appear later); stand in one with a second controller (docs/CONTROLS.md, Two players)
            {"Two-player markers", "Idlewood (Los Santos)", 2069.3f, -1556.9f, 13.9f, false},
            {"Two-player markers", "Commerce (Los Santos)", 1482.0f, -1656.2f, 14.5f, false},
            {"Two-player markers", "Ganton (Los Santos, later)", 2402.4f, -1715.5f, 15.0f, false},
            {"Two-player markers", "Flint County (later)", -381.9f, -1426.3f, 26.5f, false},
            {"Two-player markers", "Dillimore", 711.1f, -569.4f, 16.8f, false},
            {"Two-player markers", "Montgomery", 1196.5f, 249.3f, 20.0f, false},
            {"Two-player markers", "Garcia (San Fierro)", -2197.7f, 292.1f, 35.6f, false},
            {"Two-player markers", "Downtown San Fierro", -2102.9f, 653.9f, 52.9f, false},
            {"Two-player markers", "Calton Heights (San Fierro, later)", -2576.8f, 1151.9f, 56.2f, false},
            {"Two-player markers", "Downtown San Fierro north (later)", -1803.6f, 1199.3f, 26.0f, false},
            {"Two-player markers", "El Quebrados", -1520.9f, 2608.2f, 56.3f, false},
            {"Two-player markers", "El Quebrados west (later)", -1390.2f, 2637.5f, 56.5f, false},
            {"Two-player markers", "Las Payasadas", -252.9f, 2583.8f, 64.1f, false},
            {"Two-player markers", "Royal Casino (Las Venturas)", 2138.2f, 1483.6f, 11.3f, false},
            {"Two-player markers", "Las Venturas east", 2510.6f, 1207.9f, 11.3f, false},
            {"Two-player markers", "Las Venturas north (later)", 2024.5f, 2731.2f, 11.3f, false},
        };
        return v;
    }
}
