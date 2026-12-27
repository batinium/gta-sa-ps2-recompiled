// [sa] CLEO PC-memory compatibility shim: see sa_cleo_memshim.h and docs/CLEO.md "PC memory compatibility".
//
// Sources of the tables: PC addresses / offsets = the PC v1.0 layout as published by the PC reverse-engineering projects
// (plugin-sdk / gta-reversed naming; NOT checked against a PC executable here). Console addresses / offsets = the ones this
// project already uses (file named per row), "inferred" where only the shift of the neighbouring verified fields says so.
#include "game/sa_cleo_memshim.h"
#include "game/sa_addr.h" // the console side of the tables
#include "util/env.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace gtasa::cleo::memshim
{
    namespace
    {
        // ---- console addresses (SLUS_209.46 v1.03) ----
        using ::gtasa::addr::kPedPoolPtr, ::gtasa::addr::kVehPoolPtr, ::gtasa::addr::kObjPoolPtr; // src/game/sa_addr.h (sa_cleo.cpp, sa_physguard.cpp)
        constexpr uint32_t kPedSize = 0x810u, kVehSize = 0xA80u, kObjSize = 0x19Cu;                       // sa_dbgoverlay.cpp
        using ::gtasa::addr::kPlayersPed, ::gtasa::addr::kPlayer2Ped;                                     // Players[0] / [1].m_pPed (sa_coop.cpp)
        using ::gtasa::addr::kGuestRamLow;
        constexpr uint32_t kPedHealth = 0x580u, kVehHealth = 0x4C8u;
        constexpr uint32_t kPtrMask = 0x1FFFFFFFu; // guest pointers may carry the uncached / mirror bits (sa_popspawn.cpp)

        uint32_t r32(const Guest &g, uint32_t a)
        {
            uint32_t v = 0;
            a &= kPtrMask;
            if (g.ram && a >= kGuestRamLow && a <= g.size - 4u)
                std::memcpy(&v, g.ram + a, 4);
            return v;
        }
        uint8_t r8(const Guest &g, uint32_t a)
        {
            a &= kPtrMask;
            return g.ram && a >= kGuestRamLow && a < g.size ? g.ram[a] : 0;
        }
        float rf(const Guest &g, uint32_t a)
        {
            const uint32_t v = r32(g, a);
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }
        bool inRam(const Guest &g, uint32_t a, uint32_t n) { return g.ram && a >= kGuestRamLow && a < g.size && n <= g.size - a; }
        uint32_t rawRead(const Guest &g, uint32_t a, uint32_t n)
        {
            uint32_t v = 0;
            std::memcpy(&v, g.ram + a, n); // little endian on both sides
            return v;
        }
        bool codePatchSkip() // SA_CLEO_CODE_PATCH=0: a write into the PC program's code stops the script, as before
        {
            static const bool on = sa_env::defaultOn("SA_CLEO_CODE_PATCH");
            return on;
        }
        std::string hex(uint32_t v)
        {
            char b[16];
            std::snprintf(b, sizeof b, "0x%X", v);
            return b;
        }

        // [sa] numbers in the PC code that scripts wrote (kCode rows): the sandstorm particle's red, green, blue
        std::atomic<float> codeNumbers[3] = {0.0f, 0.0f, 0.0f};
        std::atomic<bool> codeSet[3] = {false, false, false};

        // ---- the tables ----
        enum : uint8_t
        {
            kWrite = 1,   // may be written (range checked)
            kFloat = 2,   // a float (writes must be finite and inside lo..hi)
            kMatrix = 4,  // a pointer to the entity's matrix: the matrix may be read afterwards
            kVerified = 8, // the console side is verified in this project (otherwise inferred)
            kIgnore = 16, // a write is accepted and left out (the mod tunes the PC game there)
            kZero = 32,   // reads as 0: a field with no counterpart here that a script only asks "is there one?"
            kIsTwo = 64,  // [sa] a PC bool whose console counterpart is a state number: reads 1 when the console's int is 2
            kCode = 128   // [sa] a number inside the PC game's code (an immediate): a write goes to codeNumbers[ps2], see sandstormColour
        };
        struct Field
        {
            uint32_t pc;   // PC offset / address
            uint8_t size;  // bytes
            uint32_t ps2;  // console offset / address
            uint8_t flags;
            const char *name;
            double lo = 0, hi = 0; // allowed values of a write
        };

        // PC address -> console address of the same global (read straight from guest memory)
        const Field kGlobals[] = {
            {0xB6F5F0u, 4, kPlayersPed, kVerified, "player ped pointer (CLEO's 0xB6F5F0) = CWorld::Players[0].m_pPed"},
            {0xB7CD98u, 4, kPlayersPed, kVerified, "CWorld::Players[0].m_pPed"},
            {0xB7CF28u, 4, kPlayer2Ped, kVerified, "CWorld::Players[1].m_pPed"},
            {0xB7CE50u, 4, ::gtasa::addr::kPlayerMoney, kWrite | kVerified, "CWorld::Players[0].m_nMoney", -99999999.0, 999999999.0}, // sa_trainer.cpp kMoney
            {0xB74490u, 4, kPedPoolPtr, kVerified, "CPools::ms_pPedPool"},
            {0xB74494u, 4, kVehPoolPtr, kVerified, "CPools::ms_pVehiclePool"},
            {0xB7449Cu, 4, kObjPoolPtr, kVerified, "CPools::ms_pObjectPool"},
            {0xC81334u, 4, ::gtasa::addr::kWeatherWind, kFloat, "CWeather::Wind (Urbanize's umbrellas stay down in a strong wind)"}, // dup-ok: an address of the PC game
            {0xC81318u, 2, ::gtasa::addr::kForcedWeather, kVerified, "CWeather::ForcedWeatherType"}, // sa_trainer_world.cpp
            // [sa] old / new weather may be written, 0-22 (the game's weather types; the game blends from old to new). Snow mods
            // (SA Snow Conversion's Snow Chance, Snow Flakes) turn the foggy and sandstorm weathers into snow this way
            {0xC8131Cu, 2, ::gtasa::addr::kNewWeather, kWrite | kVerified, "CWeather::NewWeatherType", 0.0, 22.0},
            {0xC81320u, 2, ::gtasa::addr::kOldWeather, kWrite | kVerified, "CWeather::OldWeatherType", 0.0, 22.0},
            // [sa] PC 0xB5F851 is a CCutsceneMgr bool set at the end of loading a cutscene and cleared when it is deleted (PC code
            // 0x5B16E7 / 0x5AFF14, zeroed with the others in CCutsceneMgr::Initialise 0x4D5A41); the console keeps the load state
            // as a number, 2 = loaded (sa_addr.h kCutsceneLoadStatus). Snow Flakes waits on it while a cutscene is loaded.
            {0xB5F851u, 1, ::gtasa::addr::kCutsceneLoadStatus, kIsTwo | kVerified, "CCutsceneMgr: a cutscene is loaded (console load state 2)"}, // dup-ok: an address of the PC game
            // [sa] CSkidmarks colours (CRGBA): the PC table 0x8D5D78 (type 0, 2, 1, 3 by the PC's jump table 0x720920) and the
            // console's $gp-0x42B0.. (sa_addr.h) hold the same values. Snow Tweaks makes the sand and mud tracks grey
            {0x8D5D7Cu, 4, ::gtasa::addr::kSkidColourSand, kWrite | kVerified, "CSkidmarks colour of sand tracks (CRGBA)", -2147483648.0, 2147483647.0}, // dup-ok: an address of the PC game
            {0x8D5D80u, 4, ::gtasa::addr::kSkidColourMud, kWrite | kVerified, "CSkidmarks colour of mud tracks (CRGBA)", -2147483648.0, 2147483647.0}, // dup-ok: an address of the PC game
            // [sa] the sandstorm particle colour: the operands of three `push imm32` in the PC's CWeather sandstorm particle code
            // (0x72A834 / 0x72A839 / 0x72A83E: blue 0.55, green 0.65, red 0.67, then FxPrtMult_c's constructor 0x4AB290). Kept here
            // (index = ps2) and applied by a hook of the console's FxPrtMult_c call in CWeather::AddRain (sa_addr.h)
            {0x72A83Fu, 4, 0, kCode | kWrite | kFloat | kVerified, "sandstorm particle red (a number in the PC code)", 0.0, 1.0}, // dup-ok: an address of the PC game
            {0x72A83Au, 4, 1, kCode | kWrite | kFloat | kVerified, "sandstorm particle green (a number in the PC code)", 0.0, 1.0}, // dup-ok: an address of the PC game
            {0x72A835u, 4, 2, kCode | kWrite | kFloat | kVerified, "sandstorm particle blue (a number in the PC code)", 0.0, 1.0}, // dup-ok: an address of the PC game
            {0xB70153u, 1, ::gtasa::addr::kClockHours, kVerified, "CClock::ms_nGameClockHours"}, // sa_trainer.cpp
            {0xB70152u, 1, ::gtasa::addr::kClockMinutes, kVerified, "CClock::ms_nGameClockMinutes"},
            {0xB70150u, 2, ::gtasa::addr::kClockSeconds, kVerified, "CClock::ms_nGameClockSeconds"},
            {0xB7CB84u, 4, ::gtasa::addr::kTimerMs, kVerified, "CTimer::m_snTimeInMilliseconds"}, // sa_cleo.cpp kTimerMs
            {0xB7CB64u, 4, ::gtasa::addr::kTimerTimeScale, kFloat | kVerified, "CTimer::ms_fTimeScale"},  // sa_timing.cpp
            {0xB7CB5Cu, 4, ::gtasa::addr::kTimerTimeStep, kFloat | kVerified, "CTimer::ms_fTimeStep"},
            {0xB7CB4Cu, 4, ::gtasa::addr::kFrameCounter, kVerified, "CTimer::m_FrameCounter"},
            // dup-ok: addresses of the PC game, not console ones
            {0x8D2530u, 4, ::gtasa::addr::worldrender::population::kPedDensity, kFloat | kVerified, "CPopulation::PedDensityMultiplier"},
            {0x8D2538u, 4, ::gtasa::addr::worldrender::population::kMaxPeds, kIgnore | kVerified, "CPopulation::MaxNumberOfPedsInUse (the launcher's own setting decides here)"},
            {0x6CD82Bu, 1, 0, kZero | kIgnore, "a number inside the PC game's plane code"}, // dup-ok: an address of the PC game
            {0xB6F0F0u, 4, 0, kZero | kIgnore, "TheCamera +0xC8 on the PC (a camera setting a DYOM helper sets at a mission's start)"}, // dup-ok: an address of the PC game
            // One entry of CCheat's 92 active flags (PC 0x969130, gta-reversed CCheat::m_aCheatsActive and eCheats): number 62, "infinite
            // oxygen". The console's list has the same order; its entry 62 is read in one place, CPlayerPed::HandlePlayerBreath (0x1A7F64),
            // where it keeps the breath from running out. dup-ok: an address of the PC game, not a console one (sa_addr.h holds those)
            {0x96916Eu, 1, ::gtasa::addr::kCheatsActive + 62u, kWrite | kVerified, "CCheat::m_aCheatsActive[62] (infinite oxygen)", 0.0, 1.0},
            // [sa] CGangs::Gang (PC 0xC091F0, ten CGangInfo of 16 bytes, the console's the same): Urbanize's gang meeting reads a gang's weapons
            {0xC091F0u, 0xA0, ::gtasa::addr::kGangInfo, kVerified, "CGangs::Gang (10 x CGangInfo, same layout)"}, // dup-ok: an address of the PC game
        };
        // [sa] numbers inside the PC game's code that are addresses of its globals: a script reads the operand to find the global
        // (PC 0x5D3A62 `mov esi, 0xC091F0` in the gang code, seen in the 1.0 US exe). The read gives the PC address, which the table above translates
        struct CodeAddress
        {
            uint32_t pc;
            uint32_t value;
            const char *name;
        };
        const CodeAddress kCodeAddresses[] = {
            {0x5D3A63u, 0xC091F0u, "the address of CGangs::Gang inside the PC's gang code"}, // dup-ok: addresses of the PC game
            {::gtasa::addr::pc::kScriptSpaceInCode, ::gtasa::addr::pc::kScriptSpace, "the address of CTheScripts::ScriptSpace inside the PC's script code"},
        };

        // [sa] main.scm's global variables: the PC 1.0 main.scm and the console's (v1.03) number them the same up to 2628; the PC has
        // one more at 2629, so 2630-9470 are one lower here; past that the two differ by 10 and are not matched variable by variable.
        // Found by lining up the commands of all 226 script threads of both main.scm files (5870 variables, none ambiguous;
        // ONMISSION is 409 on both: the operand of 0180). A replacement main.scm (a mod's own, PC numbers) keeps the PC numbers.
        struct VarRange
        {
            uint32_t first, last; // PC variable numbers, inclusive
            int32_t shift;        // console number - PC number
        };
        constexpr VarRange kVarRanges[] = {{0u, 2628u, 0}, {2630u, 9470u, -1}};

        // fields every entity has (CEntity / CPlaceable: the same offsets on both)
        const Field kEntity[] = {
            {0x04u, 4, 0x04u, kFloat, "CPlaceable position x (no matrix)"},
            {0x08u, 4, 0x08u, kFloat, "CPlaceable position y (no matrix)"},
            {0x0Cu, 4, 0x0Cu, kFloat, "CPlaceable position z (no matrix)"},
            {0x10u, 4, 0x10u, kFloat, "CPlaceable heading (no matrix)"},
            {0x14u, 4, 0x14u, kMatrix | kVerified, "CPlaceable::m_matrix"},
            {0x22u, 2, 0x22u, kVerified, "CEntity::m_nModelIndex"},
            {0xFCu, 4, ::gtasa::addr::net::kAttachedTo, kVerified, "CPhysical::m_pAttachedTo"},
            {0x128u, 4, 0, kZero | kIgnore, "CPhysical::m_pEntityIgnoredCollision (the bodies collide as usual here)"},
        };
        // CPed: PC offsets of the 0x46C-0x50C block are +0x38 on the console, 0x540-0x7C4 +0x40 (sa_controls.cpp, sa_trainer.cpp)
        const Field kPed[] = {
            {0x46Cu, 4, 0x4A4u, 0, "CPed flags word 1 (bit 8 bInVehicle verified)"},
            {0x484u, 1, 0x4BCu, 0, "CPed::m_nCreatedBy (1 game, 2 mission)"},
            {0x47Cu, 4, 0x4B4u, kVerified, "CPed::m_pIntelligence (its CTaskManager at +4 on both)"}, // sa_addr.h kPedIntelligence
            {0x540u, 4, kPedHealth, kFloat | kWrite | kVerified, "CPed::m_fHealth", 0.0, 1000.0},
            {0x544u, 4, 0x584u, kFloat, "CPed::m_fMaxHealth"},
            {0x548u, 4, 0x588u, kFloat | kWrite | kVerified, "CPed::m_fArmour", 0.0, 1000.0},
            {0x58Cu, 4, 0x5CCu, kVerified, "CPed::m_pVehicle"},
            {0x59Cu, 4, ::gtasa::addr::net::kPedStats, kVerified, "CPed::m_pStats"},
            {0x718u, 1, 0x758u, kVerified, "CPed::m_nActiveWeaponSlot"},
            {0x760u, 4, ::gtasa::addr::byfile::cleoext::kPedDamageWeapon, kVerified, "CPed::m_nLastWeaponDamage"},
            {0x764u, 4, ::gtasa::addr::byfile::cleoext::kPedDamageBy, kVerified, "CPed::m_pLastEntityDamage"},
            {0x768u, 4, ::gtasa::addr::byfile::cleoext::kPedDamageTime, kVerified, "CPed::m_nLastDamageTime"},
            {0x32Cu, 1, 0, kZero, "CPed speech: a line playing now"},
            {0x5C3u, 4, 0, kZero, "CPed (a byte inside the second weapon)"},
        };
        // CPed::m_aWeapons[13] (0x1C each): PC 0x5A0, console 0x5E0 (type, state, ammo in clip, total ammo)
        constexpr uint32_t kPcWeapons = 0x5A0u, kPs2Weapons = 0x5E0u, kWeaponSize = 0x1Cu, kWeaponSlots = 13;
        const char *const kWeaponField[4] = {"CWeapon::m_eWeaponType", "CWeapon::m_nState", "CWeapon::m_nAmmoInClip", "CWeapon::m_nTotalAmmo"};
        // CVehicle: +8 on the console in this block (sa_tuning.cpp, sa_dbgoverlay.cpp, sa_controls.cpp)
        const Field kVeh[] = {
            {0x434u, 1, 0x43Cu, kVerified, "CVehicle::m_nPrimaryColor"},
            {0x435u, 1, 0x43Du, kVerified, "CVehicle::m_nSecondaryColor"},
            {0x460u, 4, 0x468u, kVerified, "CVehicle::m_pDriver"},
            {0x464u, 4, 0x46Cu, 0, "CVehicle::m_apPassengers[0]"},
            {0x468u, 4, 0x470u, 0, "CVehicle::m_apPassengers[1]"},
            {0x46Cu, 4, 0x474u, 0, "CVehicle::m_apPassengers[2]"},
            {0x4A4u, 1, ::gtasa::addr::byfile::cleoext::kVehCreatedBy, kVerified, "CVehicle::m_nCreatedBy (1 game, 2 mission)"},
            // [sa] CAutoPilot (PC CVehicle +0x390, console +0x398, sa_addr.h kVehAutopilotEntered): +0x29 driving style, +0x2A car mission.
            // Console bytes +0x3C1 / +0x3C2: the car generator and the car AI's mission switch store there (SLUS_209.46 fn_001C0640,
            // fn_001B6C20, 2026-12-23). Urbanize's taxi scene waits for a cruising traffic car (style 0, mission 1)
            {0x3B9u, 1, 0x3C1u, 0, "CAutoPilot::m_nCarDrivingStyle"},
            {0x3BAu, 1, 0x3C2u, 0, "CAutoPilot::m_nCarMission"},
            {0x3CCu, 4, 0, kZero | kIgnore, "CVehicle: the autopilot's height for a helicopter"},
            {0xA00u, 1, 0, kZero | kIgnore, "CPlane: a landing gear byte"},
            {0x4C0u, 4, kVehHealth, kFloat | kWrite | kVerified, "CVehicle::m_fHealth", 0.0, 10000.0},
            {0x4F8u, 4, 0x500u, kVerified, "CVehicle::m_nDoorLock"},
        };
        // CObject: the type byte. Console +0x138: CREATE_OBJECT's own code (SLUS_209.46, 0x30D5AC-0x30D5E4) stores 2 there for a script's
        // object, or 6 when the script keeps it out of the mission cleanup; PC scripts write that 6 at +0x13C. Only 6 may be written.
        const Field kObj[] = {
            {0x13Cu, 1, 0x138u, kWrite | kVerified, "CObject::m_nObjectType", 6.0, 6.0},
        };
        // CMatrix: right / up / at / pos at 16-byte steps on both (pos verified: sa_cleo.cpp entityPos)
        const char *const kMatrixRow[4] = {"CMatrix right", "CMatrix up", "CMatrix at", "CMatrix pos"};

        // the field of a table that holds [off, off + n)
        const Field *findField(const Field *t, size_t count, uint32_t off, uint32_t n)
        {
            for (size_t i = 0; i < count; ++i)
                if (off >= t[i].pc && off + n <= t[i].pc + t[i].size)
                    return &t[i];
            return nullptr;
        }

        std::mutex g_infoMutex;
        std::vector<uint32_t> g_infos; // model records handed to scripts (0EF8)

        struct Pool
        {
            char kind;
            uint32_t ptrAddr, stride;
            const char *name;
        };
        const Pool kPools[3] = {{'c', kPedPoolPtr, kPedSize, "ped"}, {'v', kVehPoolPtr, kVehSize, "vehicle"}, {'j', kObjPoolPtr, kObjSize, "object"}};
        int poolIndex(char k) { return k == 'c' ? 0 : k == 'v' ? 1 : 2; }

        struct PoolView
        {
            uint32_t pool = 0, objects = 0, flags = 0, size = 0;
        };
        PoolView view(const Guest &g, const Pool &p)
        {
            PoolView v;
            v.pool = r32(g, p.ptrAddr) & kPtrMask;
            if (!inRam(g, v.pool, 0x14))
                return {};
            v.objects = r32(g, v.pool) & kPtrMask;
            v.flags = r32(g, v.pool + 4) & kPtrMask;
            v.size = r32(g, v.pool + 8);
            if (v.size > 0x10000u || !inRam(g, v.flags, v.size) || !inRam(g, v.objects, v.size * p.stride))
                return {};
            return v;
        }
        bool live(const Guest &g, const PoolView &v, uint32_t slot) { return slot < v.size && !(r8(g, v.flags + slot) & 0x80); }

        bool isPlayer(const Guest &g, uint32_t ped)
        {
            return ped == (r32(g, kPlayersPed) & kPtrMask) || ped == (r32(g, kPlayer2Ped) & kPtrMask);
        }
        bool position(const Guest &g, uint32_t ent, float p[3])
        {
            const uint32_t m = r32(g, ent + 0x14) & kPtrMask;
            const uint32_t a = inRam(g, m, 0x40) ? m + 0x30u : ent + 4u;
            for (int i = 0; i < 3; ++i)
                p[i] = rf(g, a + 4u * i);
            return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        }

        // an entity field: kind / slot / PC offset -> console address
        Res entityField(const Pool &p, uint32_t off, uint32_t n, uint32_t &ps2Off, const Field *&f, std::string &what)
        {
            f = findField(kEntity, sizeof kEntity / sizeof kEntity[0], off, n);
            if (!f && p.kind == 'c')
                f = findField(kPed, sizeof kPed / sizeof kPed[0], off, n);
            if (!f && p.kind == 'v')
                f = findField(kVeh, sizeof kVeh / sizeof kVeh[0], off, n);
            if (!f && p.kind == 'j')
                f = findField(kObj, sizeof kObj / sizeof kObj[0], off, n);
            if (f)
            {
                ps2Off = f->ps2 + (off - f->pc);
                what = std::string(p.name) + " +" + hex(off) + " " + f->name + " -> console +" + hex(ps2Off) + (f->flags & kVerified ? "" : " (inferred)");
                return Res::Ok;
            }
            if (p.kind == 'c' && off >= kPcWeapons && off < kPcWeapons + kWeaponSlots * kWeaponSize)
            {
                const uint32_t slot = (off - kPcWeapons) / kWeaponSize, in = (off - kPcWeapons) % kWeaponSize;
                if (in % 4 == 0 && in < 16 && n <= 4)
                {
                    ps2Off = kPs2Weapons + slot * kWeaponSize + in;
                    static Field weapon{};
                    weapon = {off, 4, ps2Off, kVerified, kWeaponField[in / 4]};
                    f = &weapon;
                    char b[160];
                    std::snprintf(b, sizeof b, "ped +0x%X %s (weapon slot %u) -> console +0x%X", off, kWeaponField[in / 4], slot, ps2Off);
                    what = b;
                    return Res::Ok;
                }
            }
            what = std::string(p.name) + " +" + hex(off) + ": this PC field is not in the table";
            return Res::Unknown;
        }

        // where a PC-script address points: an entity field, a pool, a matrix, a global
        struct Target
        {
            uint32_t ps2 = 0; // console address to access
            const Field *field = nullptr;
            bool write = false; // the field may be written
            bool whole = false; // the access is the whole field (writes must be)
            std::string what;
        };
        Res locate(const Guest &g, const ScriptState *st, uint32_t pcAddr, uint32_t n, Target &t)
        {
            const uint32_t a = pcAddr & kPtrMask;
            for (const Pool &p : kPools)
            {
                const PoolView v = view(g, p);
                if (!v.pool)
                    continue;
                if (a >= v.objects && a < v.objects + v.size * p.stride)
                {
                    const uint32_t slot = (a - v.objects) / p.stride, off = (a - v.objects) % p.stride;
                    if (!live(g, v, slot))
                        return t.what = std::string(p.name) + " pool slot " + std::to_string(slot) + " is free (no " + p.name + " there)", Res::Unknown;
                    if (off + n > p.stride)
                        return t.what = "access across two pool entries", Res::Unknown;
                    uint32_t ps2Off = 0;
                    const Field *f = nullptr;
                    const Res r = entityField(p, off, n, ps2Off, f, t.what);
                    if (r != Res::Ok)
                        return r;
                    t.ps2 = v.objects + slot * p.stride + ps2Off;
                    t.field = f;
                    t.write = f && (f->flags & kWrite);
                    t.whole = f && off == f->pc && n == f->size;
                    return Res::Ok;
                }
                if (a >= v.pool && a + n <= v.pool + 0x14)
                {
                    t.ps2 = a;
                    t.what = std::string("CPool<") + p.name + "> +" + hex(a - v.pool) + " (same layout: objects, flags, size, first free)";
                    return Res::Ok;
                }
                if (a >= v.flags && a + n <= v.flags + v.size)
                {
                    t.ps2 = a;
                    t.what = std::string("CPool<") + p.name + "> flag bytes (same meaning: bit 7 free, low 7 bits the handle's id)";
                    return Res::Ok;
                }
            }
            {
                std::lock_guard<std::mutex> lock(g_infoMutex);
                for (const uint32_t mi : g_infos) // a model record a script asked for (0EF8): the colours of a car, the PC's offsets
                    if (a >= mi + ::gtasa::addr::byfile::cleoext::kPcModelColours && a + n <= mi + ::gtasa::addr::byfile::cleoext::kPcModelColourCount + 1u)
                    {
                        t.ps2 = a - ::gtasa::addr::byfile::cleoext::kPcModelColours + ::gtasa::addr::byfile::cleoext::kModelColours;
                        t.what = "model record +" + hex(a - mi) + " (car colours) -> console +" + hex(t.ps2 - mi);
                        return Res::Ok;
                    }
            }
            if (st)
                for (const auto &[m, owner] : st->matrices)
                    if (a >= m && a + n <= m + 0x40)
                    {
                        if ((r32(g, owner + 0x14) & kPtrMask) != m)
                            return t.what = "a matrix the script read earlier no longer belongs to its entity", Res::Unknown;
                        const uint32_t off = a - m;
                        if (off % 16 >= 12) // the 4th word of a row: CMatrix flags / padding
                            return t.what = "matrix +" + hex(off) + " (flags / padding) is not translated", Res::Unknown;
                        t.ps2 = a;
                        t.what = std::string(kMatrixRow[off / 16]) + " (matrix +" + hex(off) + ", same layout)";
                        return Res::Ok;
                    }
            // [sa] a person's task (0E43 gives its address): who a CTaskComplexFollowPedFootsteps (type 936) walks after, +0xC on both. The
            // object proves itself by its vtable, so a task that has ended meanwhile is not read (SLUS_209.46 fn_004B0210). Urbanize's queues ask
            if (n == 4 && a >= 0x10Cu && r32(g, a - 0xCu) == ::gtasa::addr::byfile::cleoext::kFollowPedVtable)
            {
                t.ps2 = a;
                t.what = "CTaskComplexFollowPedFootsteps +0xC (the person followed, same place)";
                return Res::Ok;
            }
            const uint32_t stats = r32(g, ::gtasa::addr::byfile::cleoext::kStatsPtr) & kPtrMask;
            if (stats && a >= stats && a + n <= stats + ::gtasa::addr::byfile::cleoext::kStatsBytes * ::gtasa::addr::byfile::cleoext::kStatsCount)
            {
                t.ps2 = a;
                t.what = "CPedStats +" + hex((a - stats) % ::gtasa::addr::byfile::cleoext::kStatsBytes) + " (same layout)";
                return Res::Ok;
            }
            if (const Field *f = findField(kGlobals, sizeof kGlobals / sizeof kGlobals[0], pcAddr, n))
            {
                t.ps2 = f->ps2 + (pcAddr - f->pc);
                t.field = f;
                t.write = f->flags & kWrite;
                t.whole = pcAddr == f->pc && n == f->size;
                t.what = hex(pcAddr) + " " + f->name + " -> console " + hex(t.ps2) + (f->flags & kVerified ? "" : " (inferred)");
                return Res::Ok;
            }
            t.what = "PC address " + hex(pcAddr) + " is not in the compatibility table";
            return Res::Unknown;
        }
    } // namespace

    Res scriptVariable(uint32_t pcAddr, uint32_t n, bool pcNumbers, uint32_t &ps2Offset, std::string &what)
    {
        const uint32_t base = ::gtasa::addr::pc::kScriptSpace;
        if (pcAddr < base || pcAddr - base >= 4u * (kVarRanges[1].last + 1u) + 4u)
            return Res::Unknown;
        const uint32_t var = (pcAddr - base) / 4u, in = (pcAddr - base) % 4u;
        if (in + n > 4u)
            return what = "an access across two script variables", Res::Refused;
        char b[160];
        for (const VarRange &r : kVarRanges)
            if (var >= r.first && var <= r.last)
            {
                const uint32_t to = pcNumbers ? var : static_cast<uint32_t>(static_cast<int32_t>(var) + r.shift);
                ps2Offset = 4u * to + in;
                std::snprintf(b, sizeof b, "main.scm variable %u of the PC -> %u here", var, to);
                return what = b, Res::Ok;
            }
        std::snprintf(b, sizeof b, "main.scm variable %u of the PC has no known counterpart here", var);
        return what = b, Res::Refused;
    }

    void noteModelInfo(uint32_t record)
    {
        std::lock_guard<std::mutex> lock(g_infoMutex);
        record &= kPtrMask;
        if (std::find(g_infos.begin(), g_infos.end(), record) == g_infos.end())
        {
            if (g_infos.size() >= 256)
                g_infos.erase(g_infos.begin());
            g_infos.push_back(record);
        }
    }

    Res read(const Guest &g, ScriptState &st, uint32_t pcAddr, uint32_t size, uint32_t &out, std::string &what)
    {
        out = 0;
        if (size < 1 || size > 4)
            return what = "a read of " + std::to_string(size) + " bytes", Res::Refused;
        for (const CodeAddress &c : kCodeAddresses)
            if (pcAddr == c.pc && size == 4)
            {
                out = c.value;
                what = hex(pcAddr) + " " + c.name;
                return Res::Ok;
            }
        Target t;
        const Res r = locate(g, &st, pcAddr, size, t);
        what = t.what;
        if (r != Res::Ok)
            return r;
        if (t.field && (t.field->flags & kZero))
            return Res::Ok;
        if (t.field && (t.field->flags & kCode)) // [sa] the PC code number: what a script wrote, else the PC's own
        {
            const uint32_t i = t.field->ps2;
            const float pc[3] = {0.67f, 0.65f, 0.55f};
            const float f = codeSet[i].load() ? codeNumbers[i].load() : pc[i];
            std::memcpy(&out, &f, 4);
            return Res::Ok;
        }
        if (t.field && (t.field->flags & kIsTwo))
        {
            out = inRam(g, t.ps2, 4) && rawRead(g, t.ps2, 4) == 2u ? 1u : 0u;
            return Res::Ok;
        }
        if (!inRam(g, t.ps2, size))
            return what += " (outside guest memory)", Res::Unknown;
        out = rawRead(g, t.ps2, size);
        if (t.field && (t.field->flags & kMatrix) && size == 4)
        {
            // the entity's matrix: remember it, so reads of its rows are known (owner = the entity this field is in)
            const uint32_t m = out & kPtrMask, owner = (t.ps2 - t.field->ps2) & kPtrMask;
            if (inRam(g, m, 0x40))
            {
                bool have = false;
                for (auto &e : st.matrices)
                    if (e.first == m)
                    {
                        e.second = owner;
                        have = true;
                    }
                if (!have)
                {
                    if (st.matrices.size() >= 64)
                        st.matrices.erase(st.matrices.begin());
                    st.matrices.push_back({m, owner});
                }
            }
        }
        return Res::Ok;
    }

    Res write(const Guest &g, uint32_t pcAddr, uint32_t size, uint32_t value, std::string &what)
    {
        if (size < 1 || size > 4)
            return what = "a write of " + std::to_string(size) + " bytes", Res::Refused;
        Target t;
        const Res r = locate(g, nullptr, pcAddr, size, t);
        what = t.what;
        // [sa] a write into the PC program's code is a patch of PC machine code: there is nothing to patch here, so it is left
        // out and the script goes on (FOG's DYOM#.cs patches four jumps at its start). SA_CLEO_CODE_PATCH=0: the script stops.
        if (r == Res::Unknown && codePatchSkip() && pcAddr >= ::gtasa::addr::pc::kCodeStart && pcAddr + size <= ::gtasa::addr::pc::kCodeEnd)
            return what = "PC code at " + hex(pcAddr) + ": a patch of the PC program, left out", Res::Ok;
        if (r != Res::Ok)
            return r;
        if (t.field && (t.field->flags & kIgnore))
            return what += ": left out", Res::Ok;
        if (!t.write || !t.field)
            return what += ": read-only here (writes go only to health / armour / vehicle health / money / an object's type / the oxygen cheat)", Res::Refused;
        if (!t.whole)
            return what += ": a partial write", Res::Refused;
        double v;
        if (t.field->flags & kFloat)
        {
            float f;
            std::memcpy(&f, &value, 4);
            v = f;
        }
        else
            v = static_cast<double>(static_cast<int32_t>(value));
        if (!std::isfinite(v) || v < t.field->lo || v > t.field->hi)
        {
            char b[96];
            std::snprintf(b, sizeof b, ": value %g outside %g..%g", v, t.field->lo, t.field->hi);
            return what += b, Res::Refused;
        }
        if (t.field->flags & kCode)
        {
            float f;
            std::memcpy(&f, &value, 4);
            codeNumbers[t.field->ps2].store(f);
            codeSet[t.field->ps2].store(true);
            return Res::Ok;
        }
        if (!inRam(g, t.ps2, size))
            return what += " (outside guest memory)", Res::Unknown;
        std::memcpy(g.ram + t.ps2, &value, size);
        return Res::Ok;
    }

    uint32_t pointerOf(const Guest &g, char kind, uint32_t handle)
    {
        const Pool &p = kPools[poolIndex(kind)];
        const PoolView v = view(g, p);
        const uint32_t slot = handle >> 8;
        if (!v.pool || !live(g, v, slot) || r8(g, v.flags + slot) != (handle & 0xFF))
            return 0;
        return v.objects + slot * p.stride;
    }

    bool handleOf(const Guest &g, char kind, uint32_t ptr, uint32_t &handle)
    {
        const Pool &p = kPools[poolIndex(kind)];
        const PoolView v = view(g, p);
        ptr &= kPtrMask;
        if (!v.pool || ptr < v.objects || (ptr - v.objects) % p.stride)
            return false;
        const uint32_t slot = (ptr - v.objects) / p.stride;
        if (!live(g, v, slot))
            return false;
        handle = (slot << 8) | r8(g, v.flags + slot);
        return true;
    }

    bool nextEntity(const Guest &g, char kind, uint32_t &slot, uint32_t &handle, uint32_t &ptr)
    {
        const Pool &p = kPools[poolIndex(kind)];
        const PoolView v = view(g, p);
        for (; v.pool && slot < v.size; ++slot)
            if (live(g, v, slot))
            {
                handle = (slot << 8) | r8(g, v.flags + slot);
                ptr = v.objects + slot * p.stride;
                ++slot;
                return true;
            }
        return false;
    }

    bool randomInSphere(const Guest &g, ScriptState &st, char kind, float x, float y, float z, float r, bool next, bool passDead,
                        uint32_t &handle)
    {
        const int pi = poolIndex(kind);
        const Pool &p = kPools[pi];
        const PoolView v = view(g, p);
        uint32_t &cur = st.cursor[pi];
        if (!next)
            cur = 0;
        if (!v.pool)
            return false;
        for (uint32_t slot = cur; slot < v.size; ++slot)
        {
            if (!live(g, v, slot))
                continue;
            const uint32_t ent = v.objects + slot * p.stride;
            if (kind == 'c' && isPlayer(g, ent))
                continue;
            if (passDead && kind == 'c' && !(rf(g, ent + kPedHealth) > 0.0f))
                continue;
            if (passDead && kind == 'v' && !(rf(g, ent + kVehHealth) > 0.0f))
                continue;
            float pos[3];
            if (!position(g, ent, pos))
                continue;
            const float dx = pos[0] - x, dy = pos[1] - y, dz = pos[2] - z;
            if (dx * dx + dy * dy + dz * dz > r * r)
                continue;
            cur = slot + 1;
            handle = (slot << 8) | r8(g, v.flags + slot);
            return true;
        }
        cur = 0;
        return false;
    }

    std::string tableText()
    {
        std::string out;
        char b[256];
        auto rows = [&](const char *group, const Field *t, size_t n) {
            for (size_t i = 0; i < n; ++i)
            {
                std::snprintf(b, sizeof b, " ;; %s PC 0x%X (%u) -> 0x%X %s%s%s", group, t[i].pc, t[i].size, t[i].ps2, t[i].name,
                              t[i].flags & kWrite ? " [write]" : "", t[i].flags & kVerified ? "" : " [inferred]");
                out += b;
            }
        };
        rows("global", kGlobals, sizeof kGlobals / sizeof kGlobals[0]);
        rows("entity", kEntity, sizeof kEntity / sizeof kEntity[0]);
        rows("ped", kPed, sizeof kPed / sizeof kPed[0]);
        std::snprintf(b, sizeof b, " ;; ped PC 0x%X + 0x1C*slot (13 slots: type, state, clip, ammo) -> 0x%X + 0x1C*slot", kPcWeapons, kPs2Weapons);
        out += b;
        rows("vehicle", kVeh, sizeof kVeh / sizeof kVeh[0]);
        rows("object", kObj, sizeof kObj / sizeof kObj[0]);
        out += " ;; matrix rows right/up/at/pos (+0x00/+0x10/+0x20/+0x30) of an entity matrix read through +0x14 ;; pool structs + flag bytes 1:1";
        return out;
    }

    bool sandstormColour(float rgb[3])
    {
        if (!codeSet[0].load() && !codeSet[1].load() && !codeSet[2].load())
            return false;
        const float pc[3] = {0.67f, 0.65f, 0.55f};
        for (int i = 0; i < 3; ++i)
            rgb[i] = codeSet[i].load() ? codeNumbers[i].load() : pc[i];
        return true;
    }

    void resetCodeNumbers()
    {
        for (int i = 0; i < 3; ++i)
            codeSet[i].store(false);
    }
}
