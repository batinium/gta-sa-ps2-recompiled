// [sa] Tuning garage, see sa_tuning.h. Addresses: SLUS_209.46 v1.03, read from the script command handlers that use them
// (06E5-06ED, 0229, 0519, 0A30) and checked in hidden runs.
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "game/sa_guest.h" // guest RAM view (inRam / rd32 / load / store)
#include "util/strfmt.h" // sa_str::fmt
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_tuning.h"

#include "game/sa_paintjobs.h"
#include "game/sa_script.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE
#include "ps2_runtime_macros.h" // saCarmodsReadUpgrade

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace gtasa::tuning
{
    namespace
    {
        constexpr uint32_t kPedFlags = 0x4A4u, kPedVehicle = 0x5CCu;
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs; // CModelInfo::ms_modelInfoPtrs
        constexpr uint32_t kMiFlags = 0x12u;             // u16: bit 0x100 + bits 10-14 = the upgrade's slot (06E6)
        constexpr uint32_t kMiColModel = 0x14u;          // CColModel *: bounding box min +0, max +0xC, sphere centre +0x18, radius +0x24
        [[maybe_unused]] constexpr uint32_t kMiUpgrades = 0x86u;          // s16[18] the model's parts (carmods.dat + hydraulics + stereo), -1 = end
        constexpr int kMiUpgradeCount = static_cast<int>(::gtasa::wideids::kCarmodsSlots); // [sa] E5: 18 inline + host side table
        constexpr uint32_t kMiPaintjobs = 0xAAu;         // s16[4] remap txd slots, -1 = end (06EC counts them)
        constexpr uint32_t kColourTable = ::gtasa::wideids::kCarCols; // CVehicleModelInfo::ms_vehicleColourTable (carcols.dat)
        constexpr uint32_t kVehSize = 0xA80u;
        constexpr uint32_t kVehModel = 0x22u, kVehMatrix = 0x14u, kVehColours = 0x43Cu, kVehUpgrades = 0x442u;
        constexpr int kVehUpgradeCount = 15;
        constexpr uint32_t kVehRemap = 0x5D4u, kVehRemapPending = 0x5D6u; // s16 txd slots of the paintjob (current, wanted)
        constexpr uint32_t kVehHealth = 0x4C8u, kVehNitroCount = 0x492u, kVehNitroLevel = 0x900u, kVehFlags394 = 0x394u;
        constexpr uint32_t kVehDoorLock = 0x500u;   // door lock status (020A writes it; 1 unlocked, 2 locked); found by a memory diff in a run
        constexpr uint32_t kVehLightBits = 0x4B0u;  // bits 3-4: the lights FORCE_CAR_LIGHTS forces (1 off, 2 on; 0 = the game decides)
        // guest functions
        constexpr uint32_t kMiVehStruct = 0x5Cu;             // CVehicleModelInfo: CVehicleStructure *
        constexpr uint32_t kStructUpgrades = 0xC0u, kUpgradeStride = 0x30u, kUpgradeParent = 0x20u; // upgrade positions: s32 parent node id (-1 none)
        constexpr uint32_t kVehClump = 0x18u;                // CEntity: RpClump *

        bool g_installed = false;
        uint8_t *ram() { return trainer::guestRam(); }
        using sa_guest::inRam; // game/sa_guest.h: the same bound (above 0x00100000, inside PS2_RAM_SIZE)
        constexpr auto rdu = sa_guest::rd32; // 0 outside RAM or not 4-aligned, as before
        using sa_guest::rdf, sa_guest::wrf;  // rdu's rules
        int rds16(uint32_t a)
        {
            int16_t v = -1;
            if (ram() && !(a & 1u) && inRam(a, 2))
                std::memcpy(&v, ram() + a, 2);
            return v;
        }
        uint32_t rd8(uint32_t a) { return static_cast<uint32_t>(sa_guest::rd8(a)); } // unsigned, as before
        void wr8(uint32_t a, uint8_t v)
        {
            if (ram() && inRam(a, 1))
                ram()[a] = v;
        }
        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<256>: this file's old buffer, longer text is cut as before
        void toast(const std::string &t) { trainer::notify(t); }

        uint32_t modelInfo(int id)
        {
            if (id < 0 || id >= 0x3AE8)
                return 0;
            const uint32_t mi = rdu(kModelInfoPtrs + 4u * static_cast<uint32_t>(id));
            return inRam(mi, 0x100) ? mi : 0u;
        }
        // the vehicle's script handle (CPool::GetRef): slot << 8 | the slot's flag byte
        int32_t vehHandle(uint32_t veh)
        {
            const uint32_t pool = rdu(addr::kVehPoolPtr);
            if (!inRam(pool, 0x10))
                return -1;
            const uint32_t objs = rdu(pool), flags = rdu(pool + 4);
            if (veh < objs || (veh - objs) % kVehSize)
                return -1;
            const uint32_t idx = (veh - objs) / kVehSize;
            return static_cast<int32_t>(idx << 8 | rd8(flags + idx));
        }
        // still a live vehicle of the pool (the flag byte's top bit is "free")
        bool vehAlive(uint32_t veh)
        {
            const uint32_t pool = rdu(addr::kVehPoolPtr);
            if (!veh || !inRam(pool, 0x10))
                return false;
            const uint32_t objs = rdu(pool), flags = rdu(pool + 4), size = rdu(pool + 8);
            if (veh < objs || (veh - objs) % kVehSize)
                return false;
            const uint32_t idx = (veh - objs) / kVehSize;
            return idx < size && !(rd8(flags + idx) & 0x80u);
        }

        // ---- part names (veh_mods.ide ids 1000-1193, the names the mod shops show) ----
        struct PartName
        {
            int id;
            const char *name;
        };
        const PartName kParts[] = {
            {1000, "Pro"}, {1001, "Win"}, {1002, "Drag"}, {1003, "Alpha"}, {1004, "Champ Scoop"}, {1005, "Fury Scoop"},
            {1006, "Roof Scoop"}, {1007, "Sideskirt"}, {1008, "5x Nitro"}, {1009, "2x Nitro"}, {1010, "10x Nitro"},
            {1011, "Race Scoop"}, {1012, "Worx Scoop"}, {1013, "Round Fog"}, {1014, "Champ"}, {1015, "Race"}, {1016, "Worx"},
            {1017, "Sideskirt"}, {1018, "Upswept"}, {1019, "Twin"}, {1020, "Large"}, {1021, "Medium"}, {1022, "Small"},
            {1023, "Fury"}, {1024, "Square Fog"}, {1025, "Offroad"}, {1026, "Alien"}, {1027, "Alien"}, {1028, "Alien"},
            {1029, "X-Flow"}, {1030, "X-Flow"}, {1031, "X-Flow"}, {1032, "Alien Roof Vent"}, {1033, "X-Flow Roof Vent"},
            {1034, "Alien"}, {1035, "X-Flow Roof Vent"}, {1036, "Alien"}, {1037, "X-Flow"}, {1038, "Alien Roof Vent"},
            {1039, "X-Flow"}, {1040, "Alien"}, {1041, "X-Flow"}, {1042, "Chrome"}, {1043, "Slamin"}, {1044, "Chrome"},
            {1045, "X-Flow"}, {1046, "Alien"}, {1047, "Alien"}, {1048, "X-Flow"}, {1049, "Alien"}, {1050, "X-Flow"},
            {1051, "Alien"}, {1052, "X-Flow"}, {1053, "X-Flow"}, {1054, "Alien"}, {1055, "Alien"}, {1056, "Alien"},
            {1057, "X-Flow"}, {1058, "Alien"}, {1059, "X-Flow"}, {1060, "X-Flow"}, {1061, "X-Flow"}, {1062, "Alien"},
            {1063, "X-Flow"}, {1064, "Alien"}, {1065, "Alien"}, {1066, "X-Flow"}, {1067, "Alien"}, {1068, "X-Flow"},
            {1069, "Alien"}, {1070, "X-Flow"}, {1071, "Alien"}, {1072, "X-Flow"}, {1073, "Shadow"}, {1074, "Mega"},
            {1075, "Rimshine"}, {1076, "Wires"}, {1077, "Classic"}, {1078, "Twist"}, {1079, "Cutter"}, {1080, "Switch"},
            {1081, "Grove"}, {1082, "Import"}, {1083, "Dollar"}, {1084, "Trance"}, {1085, "Atomic"}, {1086, "Stereo"},
            {1087, "Hydraulics"}, {1088, "Alien"}, {1089, "X-Flow"}, {1090, "Alien"}, {1091, "X-Flow"}, {1092, "Alien"},
            {1093, "X-Flow"}, {1094, "Alien"}, {1095, "X-Flow"}, {1096, "Ahab"}, {1097, "Virtual"}, {1098, "Access"},
            {1099, "Chrome"}, {1100, "Chrome Grill"}, {1101, "Chrome Flames"}, {1102, "Chrome Strip"}, {1103, "Convertible"},
            {1104, "Chrome"}, {1105, "Slamin"}, {1106, "Chrome Arches"}, {1107, "Chrome Strip"}, {1108, "Chrome Strip"},
            {1109, "Chrome"}, {1110, "Slamin"}, {1111, "Little Sign"}, {1112, "Large Sign"}, {1113, "Chrome"},
            {1114, "Slamin"}, {1115, "Chrome"}, {1116, "Slamin"}, {1117, "Chrome"}, {1118, "Chrome Trim"},
            {1119, "Wheelcovers"}, {1120, "Chrome Trim"}, {1121, "Wheelcovers"}, {1122, "Chrome Flames"},
            {1123, "Bullbar Chrome Bars"}, {1124, "Chrome Arches"}, {1125, "Bullbar Chrome Lights"}, {1126, "Chrome"},
            {1127, "Slamin"}, {1128, "Vinyl Hardtop"}, {1129, "Chrome"}, {1130, "Hardtop"}, {1131, "Softtop"},
            {1132, "Slamin"}, {1133, "Chrome Strip"}, {1134, "Chrome Strip"}, {1135, "Slamin"}, {1136, "Chrome"},
            {1137, "Chrome Strip"}, {1138, "Alien"}, {1139, "X-Flow"}, {1140, "X-Flow"}, {1141, "Alien"},
            {1142, "Oval Vents"}, {1143, "Oval Vents"}, {1144, "Square Vents"}, {1145, "Square Vents"}, {1146, "X-Flow"},
            {1147, "Alien"}, {1148, "X-Flow"}, {1149, "Alien"}, {1150, "Alien"}, {1151, "X-Flow"}, {1152, "X-Flow"},
            {1153, "Alien"}, {1154, "Alien"}, {1155, "Alien"}, {1156, "X-Flow"}, {1157, "X-Flow"}, {1158, "X-Flow"},
            {1159, "Alien"}, {1160, "Alien"}, {1161, "X-Flow"}, {1162, "Alien"}, {1163, "X-Flow"}, {1164, "Alien"},
            {1165, "X-Flow"}, {1166, "Alien"}, {1167, "X-Flow"}, {1168, "Alien"}, {1169, "Alien"}, {1170, "X-Flow"},
            {1171, "Alien"}, {1172, "X-Flow"}, {1173, "X-Flow"}, {1174, "Chrome"}, {1175, "Slamin"}, {1176, "Chrome"},
            {1177, "Slamin"}, {1178, "Slamin"}, {1179, "Chrome"}, {1180, "Chrome"}, {1181, "Slamin"}, {1182, "Chrome"},
            {1183, "Slamin"}, {1184, "Chrome"}, {1185, "Slamin"}, {1186, "Slamin"}, {1187, "Chrome"}, {1188, "Slamin"},
            {1189, "Chrome"}, {1190, "Slamin"}, {1191, "Chrome"}, {1192, "Chrome"}, {1193, "Slamin"},
        };

        // ---- the session and its camera ----
        struct Cam
        {
            // what the user wants (zone preset + own offset) and what is shown (eased towards it)
            int zone = ZoneOverview;
            float userYaw = 0, userPitch = 0, userZoom = 1.0f;
            float yaw = 0, pitch = 0.3f, dist = 6.0f, height = 0.0f; // shown; yaw 0 = in front of the car, positive = to its right
            bool have = false;
            std::chrono::steady_clock::time_point last;
            float padRx = 0, padRy = 0, keyYaw = 0, keyPitch = 0, keyZoom = 0;
            bool l2 = false, r2 = false;
            float mdx = 0, mdy = 0;
        };
        std::mutex g_mu; // g_cam and the session fields below
        Cam g_cam;
        std::atomic<uint32_t> g_veh{0};
        std::atomic<int> g_model{-1};
        std::atomic<bool> g_active{false}, g_hideHud{true}, g_hudHidden{false};
        std::atomic<uint32_t> g_camFrames{0};
        std::atomic<float> g_frameNdc{-1.0f}; // [sa] setFrameShift: where the car goes across the screen, -1 = the fixed shift

        struct ZoneView
        {
            float yawDeg, pitchDeg, zoom, height; // height: look-at point above the car's centre, in car heights
        };
        // yaw: 0 = camera in front of the car looking back at it, 90 = on its right, 180 = behind, -90 = on its left
        const ZoneView kZones[ZoneCount] = {
            {35.0f, 14.0f, 1.15f, 0.0f},  // overview: front three-quarter (as the mod shops open)
            {12.0f, 12.0f, 0.9f, -0.05f},  // front: bumper, hood, lights
            {168.0f, 16.0f, 0.9f, 0.0f},   // rear: spoiler, exhaust, bumper
            {-90.0f, 8.0f, 1.1f, -0.1f},   // left side: sideskirts
            {90.0f, 8.0f, 1.1f, -0.1f},   // right side
            {20.0f, 55.0f, 0.95f, 0.1f},   // top: roof
            {55.0f, 6.0f, 1.0f, -0.25f},   // wheels: low front-right quarter (the body runs off to the right of the panel)
            {-145.0f, 18.0f, 0.95f, 0.0f}, // rear quarter: nitro, stereo
        };

        float wrapDeg(float a)
        {
            while (a > 180.0f)
                a -= 360.0f;
            while (a < -180.0f)
                a += 360.0f;
            return a;
        }

        void post(std::function<trainer::GuestStep(uint32_t, uint32_t, int)> fn)
        {
            if (!trainer::postGuest(std::move(fn)))
                toast("Tuning: the game is busy, try again");
        }
        trainer::GuestStep finish(std::string m = "ok")
        {
            trainer::GuestStep s;
            s.done = true;
            s.msg = std::move(m);
            return s;
        }
        trainer::GuestStep guestCall(uint32_t addr, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0)
        {
            trainer::GuestStep s;
            s.done = false;
            s.addr = addr;
            s.a[0] = a0;
            s.a[1] = a1;
            s.a[2] = a2;
            return s;
        }
        // the target car: the session's, else the one the player sits in
        uint32_t target()
        {
            const uint32_t v = g_veh.load();
            return v ? v : playerVehicle();
        }
        void script(uint16_t op, std::vector<script::Arg> a)
        {
            script::call(op, std::move(a), [op](const script::Result &r) {
                if (!r.ok)
                    std::fprintf(stderr, "[tuning] script %04X: %s\n", op, r.error.c_str());
            });
        }
        void setHudShown(bool shown)
        {
            script(0x0826, {script::Arg::integer(shown ? 1 : 0)}); // DISPLAY_HUD
            script(0x0581, {script::Arg::integer(shown ? 1 : 0)}); // DISPLAY_RADAR
            g_hudHidden = !shown;
        }
    }

    // ---- parts ----
    int partSlot(int id)
    {
        const uint32_t mi = id >= 1000 && id < 1200 ? modelInfo(id) : 0u;
        if (!mi)
            return -1;
        const uint32_t f = static_cast<uint32_t>(rds16(mi + kMiFlags)) & 0xFFFFu;
        const int raw = static_cast<int>((f & 0x7C00u) >> 10);
        if (f & 0x100u) // the game's "special" parts (06E6, first branch)
        {
            switch (raw)
            {
            case 20: case 21: case 22: return 16;
            case 13: return 15;
            case 12: return 14;
            case 19: return 13;
            case 2: return 12;
            case 1: return 11;
            default: return -1;
            }
        }
        // the frame-attached parts (06E6 jump table)
        static const int kMap[18] = {0, 1, 1, -1, -1, -1, 2, -1, 3, 3, 4, 5, 6, -1, 7, 8, 9, 10};
        return raw < 18 ? kMap[raw] : -1;
    }
    const char *partName(int id)
    {
        for (const PartName &p : kParts)
            if (p.id == id)
                return p.name;
        return "Part";
    }
    const char *slotName(int slot)
    {
        static const char *n[SlotCount] = {"Hood", "Vents", "Spoiler", "Sideskirts", "Front bullbar", "Rear bullbar", "Lights", "Roof",
                                           "Nitro", "Hydraulics", "Stereo", "Other", "Wheels", "Exhaust", "Front bumper", "Rear bumper",
                                           "Misc"};
        return slot >= 0 && slot < SlotCount ? n[slot] : "?";
    }
    int slotZone(int slot)
    {
        switch (slot)
        {
        case 0: case 1: case 4: case 6: case 14: case 16: return ZoneFront;
        case 2: case 5: case 13: case 15: return ZoneRear;
        case 3: return ZoneSideRight;
        case 7: return ZoneTop;
        case 9: case 12: return ZoneWheel;
        case 8: case 10: return ZoneRearQuarter;
        default: return ZoneOverview;
        }
    }
    std::vector<int> partsFor(int model)
    {
        std::vector<int> out;
        const uint32_t mi = model >= 400 && model < 0x3AE8 ? modelInfo(model) : 0u;
        if (!mi || !ram())
            return out;
        for (int i = 0; i < kMiUpgradeCount; ++i)
        {
            const int id = saCarmodsReadUpgrade(ram(), mi, static_cast<uint32_t>(i));
            if (id < 1000 || id >= 1200)
                break;
            if (partSlot(id) >= 0 && std::find(out.begin(), out.end(), id) == out.end())
                out.push_back(id);
        }
        return out;
    }
    const std::vector<int> &wheels()
    {
        static const std::vector<int> w = {1025, 1073, 1074, 1075, 1076, 1077, 1078, 1079, 1080, 1081, 1082, 1083, 1084, 1085, 1096, 1097, 1098};
        return w;
    }
    bool takesWheels(int model)
    {
        // automobiles (not bikes, boats, aircraft, trains, trailers): the mod shops fit wheels to any car they accept; here any car
        // that has a part list of its own, plus every other four-wheeled road vehicle the game spawns as CAutomobile. The vehicle
        // type is the model info's vehicle class (+0x3C in CVehicleModelInfo: 0 automobile, 1 monster truck, 2 quad...).
        const uint32_t mi = model >= 400 && model <= 611 ? modelInfo(model) : 0u;
        if (!mi)
            return false;
        const uint32_t type = rdu(mi + 0x3Cu);
        return type == 0u || type == 1u;
    }
    int fitted(uint32_t veh, int slot)
    {
        if (!veh)
            return -1;
        for (int i = 0; i < kVehUpgradeCount; ++i)
        {
            const int id = rds16(veh + kVehUpgrades + 2u * static_cast<uint32_t>(i));
            if (id >= 1000 && partSlot(id) == slot)
                return id;
        }
        return -1;
    }
    std::vector<int> fittedAll(uint32_t veh)
    {
        std::vector<int> out;
        if (!veh)
            return out;
        for (int i = 0; i < kVehUpgradeCount; ++i)
        {
            const int id = rds16(veh + kVehUpgrades + 2u * static_cast<uint32_t>(i));
            if (id >= 1000)
                out.push_back(id);
        }
        return out;
    }

    // [sa] A frame-attached part (not one of the "special" 0x100 parts: wheels, nitro, hydraulics, stereo, bullbars...) goes to an
    // upgrade position of the body (CVehicleStructure +0xC0 + position * 0x30, parent node id at +0x20, -1 = none). A body without
    // that position (carmods.dat parts of another body shape) was fitted all the same and the next removal walked a NULL frame
    // (JALR a0=0xFFFFFFF8: freeze). attachNode: -1 = the part needs no position, -2 = the body has no such position / structure,
    // else the parent node id whose frame must exist in the clump. SA_TUNING_POSGUARD=0 keeps the old behaviour.
    int attachNode(uint32_t veh, int id)
    {
        static const bool guard = sa_env::flagExact("SA_TUNING_POSGUARD", true);
        const uint32_t pmi = id >= 1000 && id < 1200 ? modelInfo(id) : 0u;
        const uint32_t vmi = veh ? modelInfo(rds16(veh + kVehModel)) : 0u;
        if (!guard || !pmi || !veh) // no car: addPart / the control command say so themselves
            return -1;
        const uint32_t flags = static_cast<uint32_t>(rds16(pmi + kMiFlags)) & 0xFFFFu;
        if (flags & 0x100u)
            return -1;
        const uint32_t pos = (flags & 0x7C00u) >> 10;
        if (pos >= 15) // 15 nitro, 16 hydraulics, 17 stereo: no frame, no position of the body
            return -1;
        const uint32_t st = vmi ? rdu(vmi + kMiVehStruct) : 0u;
        if (!inRam(st, kStructUpgrades + 18 * kUpgradeStride))
            return -2;
        const int32_t parent = static_cast<int32_t>(rdu(st + kStructUpgrades + pos * kUpgradeStride + kUpgradeParent));
        return parent < 0 ? -2 : parent;
    }
    void addPart(int id)
    {
        const uint32_t veh0 = target();
        if (!veh0 || partSlot(id) < 0)
            return toast("Tuning: no car or not a part");
        const int node = attachNode(veh0, id);
        if (node == -2)
        {
            std::fprintf(stderr, "[tuning] refused part %d (%s) for model %d: the vehicle's body has no upgrade position for it\n", id, partName(id),
                         rds16(veh0 + kVehModel));
            return toast("Tuning: this car has no place for that part");
        }
        const std::string label = fmt<256>("%s %s", slotName(partSlot(id)), partName(id));
        post([veh0, id, label, node](uint32_t, uint32_t v0, int stage) {
            if (!vehAlive(veh0))
                return toast("Tuning: the car is gone"), finish("error car gone");
            switch (stage)
            {
            case 0: return guestCall(addr::kFnRequestVehicleUpgrade, static_cast<uint32_t>(id), 8u); // the linked left / right part as well
            case 1: return guestCall(addr::kFnLoadAllRequestedModels, 0u);
            case 2: return guestCall(addr::kFnHasVehicleUpgradeLoaded, static_cast<uint32_t>(id));
            case 3:
                if (!v0)
                    return toast("Tuning: the part did not load"), finish("error part not loaded");
                if (node >= 0) // the parent frame must exist in this car's clump
                    return guestCall(addr::kFnGetFrameFromId, rdu(veh0 + kVehClump), static_cast<uint32_t>(node));
                return guestCall(addr::kFnAddVehicleUpgrade, veh0, static_cast<uint32_t>(id));
            case 4:
                if (node >= 0)
                {
                    if (!v0)
                    {
                        std::fprintf(stderr, "[tuning] refused part %d: no frame for node %d in the car's clump\n", id, node);
                        return toast("Tuning: this car has no place for that part"), finish("error no frame for the part on this vehicle");
                    }
                    return guestCall(addr::kFnAddVehicleUpgrade, veh0, static_cast<uint32_t>(id));
                }
                [[fallthrough]];
            default:
                toast("Fitted: " + label);
                return finish(fmt<256>("ok fitted %d", id));
            }
        });
    }
    // [sa] vehfix: CVehicle::RemoveVehicleUpgrade (0x177080) first calls 0x1773A0, which clears a special part's effect
    // (position 16 hydraulics: handling flag 0x20000 of +0x394; 15 nitro; 17 stereo / bass) and returns 1; the function then
    // returns early, so its tail loop (0x17719C) that takes the model out of the vehicle's fitted list (+0x442, 15 s16) never
    // runs. Hydraulics 1087 stayed listed after `remove` / `removeall` and the next fit listed it a second time (1087,1087).
    // After the guest call, take the part out of the list as that loop would. SA_TUNING_SPECIALREMOVE=0 = old behaviour.
    void unlistRemoved(uint32_t veh, int id)
    {
        static const bool on = sa_env::defaultOn("SA_TUNING_SPECIALREMOVE");
        if (!on || !vehAlive(veh))
            return;
        for (int i = 0; i < kVehUpgradeCount; ++i)
        {
            const uint32_t a = veh + kVehUpgrades + 2u * static_cast<uint32_t>(i);
            if (rds16(a) == id)
                sa_guest::wr16(a, 0xFFFFu);
        }
    }
    void removePart(int id)
    {
        const uint32_t veh0 = target();
        if (!veh0)
            return;
        const std::string label = fmt<256>("%s %s", slotName(partSlot(id)), partName(id));
        post([veh0, id, label](uint32_t, uint32_t, int stage) {
            if (!vehAlive(veh0))
                return finish("error car gone");
            if (stage == 0)
                return guestCall(addr::kFnRemoveVehicleUpgrade, veh0, static_cast<uint32_t>(id));
            unlistRemoved(veh0, id);
            toast("Removed: " + label);
            return finish("ok");
        });
    }
    void removeAll()
    {
        const uint32_t veh0 = target();
        for (int id : fittedAll(veh0))
            post([veh0, id](uint32_t, uint32_t, int stage) {
                if (!vehAlive(veh0))
                    return finish("ok");
                if (stage > 0)
                    return unlistRemoved(veh0, id), finish("ok");
                return guestCall(addr::kFnRemoveVehicleUpgrade, veh0, static_cast<uint32_t>(id));
            });
        toast("All parts removed");
    }

    int colour(uint32_t veh, int slot) { return veh && slot >= 0 && slot < 4 ? static_cast<int>(rd8(veh + kVehColours + slot)) : -1; }
    void setColour(int slot, int index)
    {
        const uint32_t veh0 = target();
        if (!veh0 || slot < 0 || slot > 3)
            return;
        index = std::clamp(index, 0, 126);
        post([veh0, slot, index](uint32_t, uint32_t, int) {
            if (vehAlive(veh0))
                wr8(veh0 + kVehColours + static_cast<uint32_t>(slot), static_cast<uint8_t>(index));
            return finish("ok");
        });
    }
    uint32_t paletteRgba(int index) { return index >= 0 && index < static_cast<int>(::gtasa::wideids::kCarColsCapacity) ? rdu(kColourTable + 4u * static_cast<uint32_t>(index)) : 0u; }
    static int discPaintjobCount(int model)
    {
        const uint32_t mi = model >= 400 && model <= 611 ? modelInfo(model) : 0u;
        int n = 0;
        while (mi && n < 4 && rds16(mi + kMiPaintjobs + 2u * static_cast<uint32_t>(n)) != -1)
            ++n;
        return n;
    }
    // [sa] paintjobs a PC mod adds beyond the disc car's (sultan4.txd for a car drawn by the host: sa_paintjobs.h) count too
    int paintjobCount(int model)
    {
        return std::max(discPaintjobCount(model), sa::paintjobs::on() ? sa::paintjobs::extraCount(model) : 0);
    }
    int paintjob(uint32_t veh)
    {
        if (!veh)
            return -1;
        if (const int v = sa::paintjobs::virtualOf(veh, rds16(veh + kVehModel)); v > 0)
            return v - 1;
        const uint32_t mi = modelInfo(rds16(veh + kVehModel));
        int txd = rds16(veh + kVehRemapPending);
        if (txd == -1)
            txd = rds16(veh + kVehRemap);
        if (txd == -1 || !mi)
            return -1;
        for (int i = 0; i < 4; ++i)
            if (rds16(mi + kMiPaintjobs + 2u * static_cast<uint32_t>(i)) == txd)
                return i;
        return -1;
    }
    void setPaintjob(int index)
    {
        const uint32_t veh0 = target();
        if (!veh0)
            return;
        post([veh0, index](uint32_t, uint32_t, int stage) {
            if (!vehAlive(veh0) || stage > 0)
                return finish("ok");
            // [sa] a paintjob beyond the disc car's: host-side only (the drawer's), the game's own paint removed
            const int model = rds16(veh0 + kVehModel);
            const bool host = index >= discPaintjobCount(model);
            sa::paintjobs::setVirtual(veh0, model, host ? index + 1 : 0);
            return guestCall(addr::kFnSetRemap, veh0, static_cast<uint32_t>(host ? -1 : index));
        });
        toast(index < 0 ? "Paintjob removed" : fmt<256>("Paintjob %d", index + 1));
    }

    // ---- extras ----
    uint32_t playerVehicle()
    {
        const uint32_t ped = rdu(addr::kPlayersPed);
        if (!inRam(ped, 0x800) || !(rdu(ped + kPedFlags) & 0x100u))
            return 0;
        const uint32_t v = rdu(ped + kPedVehicle);
        return inRam(v, kVehSize) ? v : 0u;
    }
    float vehicleHealth(uint32_t veh) { return veh ? rdf(veh + kVehHealth) : 0.0f; }
    int vehicleModel(uint32_t veh) { return veh ? rds16(veh + kVehModel) : -1; }
    void repair()
    {
        const uint32_t veh0 = target();
        const int32_t h = vehHandle(veh0);
        if (h < 0)
            return toast("Not in a vehicle");
        script(0x0A30, {script::Arg::integer(h)}); // FIX_CAR: the vehicle's own Fix() and health 1000
        toast("Vehicle repaired");
    }
    void flipUpright()
    {
        const uint32_t veh0 = target();
        if (!veh0)
            return toast("Not in a vehicle");
        post([veh0](uint32_t, uint32_t, int) {
            const uint32_t m = rdu(veh0 + kVehMatrix);
            if (!vehAlive(veh0) || !inRam(m, 0x40))
                return finish("error");
            float fx = rdf(m + 0x10), fy = rdf(m + 0x14);
            float len = std::sqrt(fx * fx + fy * fy);
            if (len < 0.01f)
                fx = 0.0f, fy = 1.0f, len = 1.0f;
            fx /= len;
            fy /= len;
            trainer::writeUprightRows(m, fx, fy, wrf);
            wrf(m + 0x38, rdf(m + 0x38) + 1.0f); // a little above the ground: it drops back on its wheels
            for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u})
                wrf(veh0 + off, 0.0f);
            return finish("ok");
        });
        toast("Vehicle set upright");
    }
    int nitroCharges(uint32_t veh) { return veh && (rdu(veh + kVehFlags394) & 0x80000u) ? static_cast<int>(static_cast<int8_t>(rd8(veh + kVehNitroCount))) : 0; }
    void setNitroCharges(int n)
    {
        const uint32_t veh0 = target();
        if (!veh0 || !takesWheels(rds16(veh0 + kVehModel)))
            return toast("Nitro needs a car");
        n = std::clamp(n, 1, 10);
        post([veh0, n](uint32_t, uint32_t, int stage) {
            if (!vehAlive(veh0) || stage > 0)
                return finish("ok");
            return guestCall(addr::kFnSetNitro, veh0, static_cast<uint32_t>(n));
        });
        toast(fmt<256>("Nitro: %d charges", n));
    }
    void setLights(int mode)
    {
        const int32_t h = vehHandle(target());
        if (h < 0)
            return toast("Not in a vehicle");
        script(0x067F, {script::Arg::integer(h), script::Arg::integer(std::clamp(mode, 0, 2))}); // FORCE_CAR_LIGHTS
        static const char *n[] = {"Lights: automatic", "Lights: off", "Lights: on"};
        toast(n[std::clamp(mode, 0, 2)]);
    }
    void setDoorsLocked(bool locked)
    {
        const int32_t h = vehHandle(target());
        if (h < 0)
            return toast("Not in a vehicle");
        script(0x020A, {script::Arg::integer(h), script::Arg::integer(locked ? 2 : 1)}); // LOCK_CAR_DOORS
        toast(locked ? "Doors locked" : "Doors unlocked");
    }
    bool doorsLocked(uint32_t veh) { return veh && rdu(veh + kVehDoorLock) == 2u; }
    int lights(uint32_t veh) { return veh ? static_cast<int>((rdu(veh + kVehLightBits) >> 3) & 3u) % 3 : 0; }

    // ---- session ----
    bool available() { return g_installed; }
    bool active() { return g_active.load(); }
    uint32_t vehicle() { return g_veh.load(); }
    int model() { return g_model.load(); }
    bool hideHud() { return g_hideHud.load(); }
    void setHideHud(bool on)
    {
        g_hideHud = on;
        if (g_active.load() && on != g_hudHidden.load())
            setHudShown(!on);
    }

    namespace
    {
        bool refuse(std::string *why, const char *text)
        {
            if (why)
                *why = text;
            return false;
        }
    }
    bool begin(std::string *why)
    {
        if (!g_installed)
            return refuse(why, "tuning is off");
        if (g_active.load())
            return true;
        const uint32_t veh = playerVehicle();
        if (!veh)
            return refuse(why, "get in a car first");
        const int m = rds16(veh + kVehModel);
        if (m < 400 || m > 611)
            return refuse(why, "not a vehicle model the garage knows");
        const int32_t h = vehHandle(veh);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_cam = Cam{};
        }
        g_veh = veh;
        g_model = m;
        g_active = true;
        if (h >= 0)
            script(0x0519, {script::Arg::integer(h), script::Arg::integer(1)}); // FREEZE_CAR_POSITION on
        if (g_hideHud.load())
            setHudShown(false);
        return true;
    }
    void end()
    {
        if (!g_active.exchange(false))
            return;
        const uint32_t veh = g_veh.exchange(0);
        g_model = -1;
        if (vehAlive(veh))
        {
            const int32_t h = vehHandle(veh);
            if (h >= 0)
                script(0x0519, {script::Arg::integer(h), script::Arg::integer(0)}); // FREEZE_CAR_POSITION off
        }
        if (g_hudHidden.load())
            setHudShown(true);
        script(0x0373, {}); // SET_CAMERA_BEHIND_PLAYER: the follow camera starts behind the car
    }
    void frame()
    {
        if (!g_active.load())
            return;
        const uint32_t veh = g_veh.load();
        if (!vehAlive(veh) || playerVehicle() != veh)
        {
            end();
            toast("Tuning ended: not in the car any more");
        }
    }

    void focus(int zone)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (zone < 0 || zone >= ZoneCount || zone == g_cam.zone)
            return;
        g_cam.zone = zone;
        g_cam.userYaw = g_cam.userPitch = 0.0f;
        g_cam.userZoom = 1.0f;
    }
    int currentZone()
    {
        std::lock_guard<std::mutex> lk(g_mu);
        return g_cam.zone;
    }
    void orbit(float dyaw, float dpitch, float dzoom)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cam.userYaw = wrapDeg(g_cam.userYaw + dyaw);
        g_cam.userPitch = std::clamp(g_cam.userPitch + dpitch, -60.0f, 75.0f);
        g_cam.userZoom = std::clamp(g_cam.userZoom * (1.0f + dzoom), 0.55f, 2.6f);
    }
    void setFrameShift(float ndc) { g_frameNdc = ndc; }

    void resetView()
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cam.userYaw = g_cam.userPitch = 0.0f;
        g_cam.userZoom = 1.0f;
    }

    bool inputActive() { return g_active.load(); }
    void padInput(float rx, float ry, bool l2, bool r2)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cam.padRx = std::fabs(rx) > 0.15f ? rx : 0.0f;
        g_cam.padRy = std::fabs(ry) > 0.15f ? ry : 0.0f;
        g_cam.l2 = l2;
        g_cam.r2 = r2;
    }
    void mouseInput(float dx, float dyUp)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cam.mdx += dx;
        g_cam.mdy += dyUp;
    }
    void keysInput(float yaw, float pitch, float zoom)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cam.keyYaw = yaw;
        g_cam.keyPitch = pitch;
        g_cam.keyZoom = zoom;
    }

    bool cameraOverride(float src[3], float front[3], float up[3])
    {
        if (!g_active.load())
            return false;
        const uint32_t veh = g_veh.load();
        const uint32_t m = rdu(veh + kVehMatrix);
        if (!vehAlive(veh) || !inRam(m, 0x40))
            return false;
        // the car: axes and centre; size from its collision model (bounding sphere / box)
        float R[3], F[3], U[3], P[3];
        for (int i = 0; i < 3; ++i)
        {
            R[i] = rdf(m + 4u * static_cast<uint32_t>(i));
            F[i] = rdf(m + 0x10u + 4u * static_cast<uint32_t>(i));
            U[i] = rdf(m + 0x20u + 4u * static_cast<uint32_t>(i));
            P[i] = rdf(m + 0x30u + 4u * static_cast<uint32_t>(i));
        }
        float radius = 3.0f, halfH = 0.7f, cy = 0.0f, cz = 0.0f;
        if (const uint32_t mi = modelInfo(g_model.load()))
        {
            const uint32_t col = rdu(mi + kMiColModel);
            if (inRam(col, 0x30))
            {
                const float r = rdf(col + 0x24);
                const float zmin = rdf(col + 0x08), zmax = rdf(col + 0x14);
                if (r > 0.5f && r < 30.0f)
                    radius = r;
                if (zmax > zmin && zmax - zmin < 20.0f)
                {
                    halfH = (zmax - zmin) * 0.5f;
                    cz = (zmax + zmin) * 0.5f;
                }
                const float c1 = rdf(col + 0x1C);
                if (std::fabs(c1) < 10.0f)
                    cy = c1;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lk(g_mu);
        Cam &c = g_cam;
        float dt = c.have ? std::chrono::duration<float>(now - c.last).count() : 0.0f;
        c.last = now;
        dt = std::clamp(dt, 0.0f, 0.1f);
        // the user's input this frame
        c.userYaw = wrapDeg(c.userYaw - c.mdx * 0.12f + (c.padRx + c.keyYaw) * 110.0f * dt);
        c.userPitch = std::clamp(c.userPitch + c.mdy * 0.1f + (-c.padRy + c.keyPitch) * 70.0f * dt, -60.0f, 75.0f);
        c.mdx = c.mdy = 0.0f;
        // Q / E reach the pad as L2 / R2 too (look left / right): the keys win so they do not count twice
        const float zoomRate = c.keyZoom != 0.0f ? c.keyZoom : (c.l2 ? 1.0f : 0.0f) - (c.r2 ? 1.0f : 0.0f);
        c.userZoom = std::clamp(c.userZoom * (1.0f + zoomRate * 1.2f * dt), 0.55f, 2.6f);
        // the target view: the zone's preset plus the user's offset
        const ZoneView &z = kZones[c.zone];
        const float wantYaw = wrapDeg(z.yawDeg + c.userYaw);
        const float wantPitch = std::clamp(z.pitchDeg + c.userPitch, 2.0f, 80.0f);
        const float wantDist = std::max(radius * 2.3f * z.zoom * c.userZoom, 4.0f);
        const float wantH = z.height * halfH * 2.0f;
        if (!c.have)
        {
            // start where the follow camera is: behind the car, then swing round to the zone
            c.yaw = 180.0f;
            c.pitch = 12.0f;
            c.dist = wantDist * 1.2f;
            c.height = 0.0f;
            c.have = true;
        }
        const float k = 1.0f - std::exp(-dt * 5.0f); // eased: about 0.6 s to settle
        c.yaw = wrapDeg(c.yaw + wrapDeg(wantYaw - c.yaw) * k);
        c.pitch += (wantPitch - c.pitch) * k;
        c.dist += (wantDist - c.dist) * k;
        c.height += (wantH - c.height) * k;
        ++g_camFrames;

        const float yr = c.yaw * 0.017453293f, pr = c.pitch * 0.017453293f;
        // look-at point: the car's centre (collision box centre), a little up
        float T[3];
        for (int i = 0; i < 3; ++i)
            T[i] = P[i] + F[i] * cy + U[i] * (cz + c.height);
        float d[3];
        for (int i = 0; i < 3; ++i)
            d[i] = std::cos(pr) * (std::cos(yr) * F[i] + std::sin(yr) * R[i]);
        d[2] += std::sin(pr);
        float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (dl < 1e-4f)
            return false;
        for (float &v : d)
            v /= dl;
        for (int i = 0; i < 3; ++i)
        {
            src[i] = T[i] + d[i] * c.dist;
            front[i] = -d[i];
        }
        // the panel covers the left of the screen: look a little to the left of the car so it sits right of centre
        float right[3] = {front[1], -front[0], 0.0f};
        float rl = std::sqrt(right[0] * right[0] + right[1] * right[1]);
        if (rl > 1e-4f)
        {
            for (float &v : right)
                v /= rl;
            const float ndc = g_frameNdc.load(); // [sa] docs/UX_MENUS.md: tan(35 deg) ~ 0.7 turns the NDC into a distance at c.dist
            const float shift = ndc < 0.0f ? c.dist * 0.2f : c.dist * ndc * 0.7f;
            for (int i = 0; i < 3; ++i)
            {
                const float tx = T[i] - right[i] * shift;
                front[i] = tx - src[i];
            }
            float fl = std::sqrt(front[0] * front[0] + front[1] * front[1] + front[2] * front[2]);
            for (int i = 0; i < 3; ++i)
                front[i] /= fl;
            right[0] = front[1];
            right[1] = -front[0];
            right[2] = 0.0f;
            rl = std::sqrt(right[0] * right[0] + right[1] * right[1]);
            for (float &v : right)
                v /= rl;
        }
        else
            right[0] = 1.0f, right[1] = right[2] = 0.0f;
        // up = right x front
        up[0] = right[1] * front[2] - right[2] * front[1];
        up[1] = right[2] * front[0] - right[0] * front[2];
        up[2] = right[0] * front[1] - right[1] * front[0];
        return true;
    }

    void install()
    {
        if (sa_env::off("SA_TUNING"))
            return;
        if (!trainer::guestAvailable())
            return;
        g_installed = true;
        // tuning on|off|status|parts|part ID|remove ID|colour SLOT INDEX|paintjob N|focus ZONE|orbit DYAW DPITCH DZOOM|repair|nitro N|lights M|lock 0/1|flip
        ps2control::addCommand("tuning", [](const std::string &args, ps2control::Reply reply) {
            char verb[24] = {};
            const char *r = args.c_str();
            int n = 0;
            if (std::sscanf(r, "%23s%n", verb, &n) < 1)
                return reply("error usage: tuning on|off|status|parts|part ID|remove ID|colour SLOT IDX|paintjob N|focus Z|orbit DY DP DZ|repair|nitro N|lights M|lock 0/1|flip|hud 0/1");
            r += n;
            const std::string v = verb;
            int i1 = 0, i2 = 0;
            float f1 = 0, f2 = 0, f3 = 0;
            if (v == "on")
            {
                std::string why;
                return reply(begin(&why) ? fmt<256>("ok vehicle %08x model %d", vehicle(), model()) : "error " + why);
            }
            if (v == "off")
                return end(), reply("ok");
            if (v == "status")
            {
                const uint32_t veh = target();
                float cy = 0, cp = 0, cd = 0;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    cy = g_cam.yaw, cp = g_cam.pitch, cd = g_cam.dist;
                }
                std::string out = fmt<256>("ok cam=%.0f,%.0f,%.1f lights=%d active=%d veh=%08x model=%d zone=%d camframes=%u colours=%d,%d,%d,%d paintjob=%d/%d nitro=%d hp=%.0f lock=%d parts=",
                                      cy, cp, cd, lights(veh), active() ? 1 : 0, veh, veh ? rds16(veh + kVehModel) : -1, currentZone(), g_camFrames.load(), colour(veh, 0),
                                      colour(veh, 1), colour(veh, 2), colour(veh, 3), paintjob(veh), veh ? paintjobCount(rds16(veh + kVehModel)) : 0,
                                      nitroCharges(veh), vehicleHealth(veh), doorsLocked(veh) ? 1 : 0);
                for (int id : fittedAll(veh))
                    out += fmt<256>("%d(%s:%s),", id, slotName(partSlot(id)), partName(id));
                return reply(out);
            }
            if (v == "parts")
            {
                const uint32_t veh = target();
                const int m = std::sscanf(r, "%d", &i1) == 1 ? i1 : (veh ? rds16(veh + kVehModel) : -1);
                std::string out = fmt<256>("ok model=%d wheels=%d paintjobs=%d list=", m, takesWheels(m) ? 1 : 0, paintjobCount(m));
                for (int id : partsFor(m))
                    out += fmt<256>("%d(%s:%s),", id, slotName(partSlot(id)), partName(id));
                return reply(out);
            }
            if (v == "part" && std::sscanf(r, "%d", &i1) == 1 && attachNode(target(), i1) == -2)
                return reply("error no upgrade position for that part on this vehicle");
            if (v == "part" && std::sscanf(r, "%d", &i1) == 1)
                return addPart(i1), reply("ok queued");
            if (v == "remove" && std::sscanf(r, "%d", &i1) == 1)
                return removePart(i1), reply("ok queued");
            if (v == "removeall")
                return removeAll(), reply("ok queued");
            if (v == "colour" && std::sscanf(r, "%d %d", &i1, &i2) == 2)
                return setColour(i1, i2), reply("ok queued");
            if (v == "paintjob" && std::sscanf(r, "%d", &i1) == 1)
                return setPaintjob(i1), reply("ok queued");
            if (v == "focus" && std::sscanf(r, "%d", &i1) == 1)
                return focus(i1), reply("ok");
            if (v == "orbit" && std::sscanf(r, "%f %f %f", &f1, &f2, &f3) == 3)
                return orbit(f1, f2, f3), reply("ok");
            if (v == "reset")
                return resetView(), reply("ok");
            if (v == "repair")
                return repair(), reply("ok queued");
            if (v == "flip")
                return flipUpright(), reply("ok queued");
            if (v == "nitro" && std::sscanf(r, "%d", &i1) == 1)
                return setNitroCharges(i1), reply("ok queued");
            if (v == "lights" && std::sscanf(r, "%d", &i1) == 1)
                return setLights(i1), reply("ok queued");
            if (v == "lock" && std::sscanf(r, "%d", &i1) == 1)
                return setDoorsLocked(i1 != 0), reply("ok queued");
            if (v == "hud" && std::sscanf(r, "%d", &i1) == 1)
                return setHideHud(i1 == 0), reply("ok");
            reply("error unknown tuning command");
        });
    }
}
