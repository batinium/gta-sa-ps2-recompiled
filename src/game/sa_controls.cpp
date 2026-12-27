// [sa] See sa_controls.h.
// (read off the game's own controller page) and the key table in docs/CONTROLS.md.
#include "game/sa_ramview.h"
#include "game/sa_controls.h"
#include "core/guest/hook.h" // [sa] core::hook::tryReplace / replace
#include "ui/ask_card.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_addr.h"
#include "core/mods/control_keys.h" // [sa] the table of the keys: the launcher reads it too

#include "core/input/tool_keys.h"
#include "game/sa_keymap_core.h"
#include "game/sa_mapmenu.h"
#include "game/sa_menumouse.h"
#include "game/sa_padchord.h" // [sa] Select + Start opens the F5 menu
#include "game/sa_padlayout_core.h" // [sa] PADLAYOUT: the Modern gamepad layout
#include "game/sa_glyphs.h"         // [sa] PADLAYOUT: the buttons a text names
#include "game/sa_bikestick_core.h" // [sa] BIKESTICK
#include "game/sa_gang.h"
#include "game/sa_sceneskip.h"
#include "game/sa_sprint.h" // [sa] SPRINTHOLD
#include "game/sa_stickwalk.h"
#include "core/input/pad_lock.h" // [sa] ui.menu_locks_input
#include "core/input/hold_toggle.h"
#include "core/input/stick_sprint.h" // [sa] STICKSPRINT: the left stick's click sprints
#include "core/input/steady_camera.h" // [sa] STEADYCAM: the setting
#include "core/input/mouse_capture.h" // [sa] MOUSESTUCK: the capture's state machine
#include "platform/gyro_aim.h" // [sa] GYRO
#include "game/sa_timing.h"
#include "game/sa_timing_rhythm_core.h" // [sa] `timing script`: the pad of a test run
#include "game/sa_trainer.h"
#include "game/sa_net_watch.h" // [sa] multiplayer: the buttons of who watches
#include "game/sa_hotreload.h" // [sa] data mods read again while playing
#include "game/sa_tuning.h" // [sa] tuning garage camera input // [sa] G2: the trainer installs from here (keeps src/main.cpp untouched)

#include "platform/input_router.h" // the touch controls' pad / camera drags (hidden test runs; drags without capture)
#include "platform/platform.h"
#include "render/presenter.h" // [sa] Reflex input sample marker (present::latencyMark)
#include "ps2_runtime.h"
#include "runtime/ee_scheduler.h" // [sa] WJUMP: EeScheduler::deferCheckpoints around the camera update
#include "runtime/ps2_control.h"
#include "runtime/ps2_pad.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "game/sa_guest.h"
#include "game/sa_yesno.h" // [sa] YESNO: Y / N answer the game's yes / no questions
#include "game/sa_typedcheats.h"
#include "util/clock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gtasa
{
    bool bootMovieActive(); // [sa] sa_overrides.cpp: a boot movie is playing
    void movieSkipPressed(); // [sa] sa_overrides.cpp: a skip key was pressed during one
}

namespace gtasa::controls
{
    using namespace ::core::controlkeys; // the keys' table (core/mods/control_keys.h)
    namespace
    {
        // ---- guest memory (SLUS_209.46 v1.03; found by differential RAM dumps) ----
        constexpr uint32_t kRamSize = PS2_RAM_SIZE;
        using addr::kPlayersPed; // CWorld::Players[0].m_pPed (CPlayerInfo +0, money at +0xE4); game addresses: sa_addr.h
        constexpr uint32_t kPedFlags = 0x4A4u;        // CPed flag word: bit 8 (0x100) = bInVehicle (0x80002003 -> 0x80002101)
        constexpr uint32_t kPedVehicle = 0x5CCu;      // CPed::m_pMyVehicle (PC 0x58C + 0x40)
        constexpr uint32_t kVehSubClass = 0x5D0u;     // CVehicle vehicle type: 0 car 1 monster 2 quad 3 heli 4 plane 5 boat
                                                      // 6 train 7 f-heli 8 f-plane 9 bike 10 BMX 11 trailer (BMX: 10 @ +0x5D0, 9 @ +0x5CC)
        // [sa] CPad::Pads[0].DisablePlayerControls (u16, 0x700B40 + 0x6E; stride 0x94): set by cutscenes and by scripts that take
        // control away (SET_PLAYER_CONTROL off: the intro's drop-off scene, mission set-pieces). The game's stick readers
        // (e.g. 0x24AFB0) return 0 while it is non-zero, so its own camera never follows the right stick then
        using addr::kPad0DisableControls;
        using addr::kCamShakeForce, addr::kPad0, addr::kPadL2, addr::kPadR2, addr::kPadR3, addr::kPadRightStickX, addr::kPadRightStickY;
        using addr::kMenuActive; // front end / pause menu up (byte, 0 -> 1 when the pause menu opens)

        gtasa::RamPtr g_ram; // game/sa_ramview.h

        using sa_guest::inRam; // the guest RAM bound: sa_guest.h
        bool rd32(uint32_t a, uint32_t &v) { return sa_guest::readIn<uint32_t>(g_ram, a, v); } // this file's RAM pointer: sa_guest.h

        bool wr32(uint32_t a, uint32_t v) { return sa_guest::writeIn<uint32_t>(g_ram, a, v); }
        bool rdf(uint32_t a, float &f)
        {
            uint32_t v;
            if (!rd32(a, v))
                return false;
            std::memcpy(&f, &v, 4);
            return std::isfinite(f);
        }
        // a control command got an argument (not empty / only blanks)
        bool hasArgs(const std::string &args)
        {
            return !args.empty() && args.find_first_not_of(' ') != std::string::npos;
        }
        bool wrf(uint32_t a, float f)
        {
            uint32_t v;
            std::memcpy(&v, &f, 4);
            return wr32(a, v);
        }

        // ---- [sa] A3: direct mouse camera + free aim (guest layout verified live) ----
        using addr::kTheCamera; // CCamera; +0x59 = active cam index (byte), +0x174 + 0x238 * i = CCam[i]
        constexpr uint32_t kCamArray = 0x174u, kCamStride = 0x238u;
        constexpr uint32_t kCamResetStatics = 0x00Au; // byte: the mode's first update (the camera process starts over and clears it)
        constexpr uint32_t kCamMode = 0x00Cu;        // int16: 4 follow ped, 53 aim weapon
        constexpr uint32_t kCamBeta = 0x0ACu, kCamBetaSpeed = 0x0B0u, kCamAlpha = 0x0BCu, kCamAlphaSpeed = 0x0C0u, kCamFov = 0x0B4u; // radians (FOV: degrees)
        constexpr uint32_t kPedWeaponSlot = 0x758u;  // CPed: active weapon slot (byte)
        constexpr uint32_t kPedWeapons = 0x5E0u;     // CPed: CWeapon[13], 0x1C each: type, state, clip, total ammo
        constexpr uint32_t kPedLockTarget = 0x75Cu;  // CPed: the ped the aim button locked on (CEntity *), 0 = free aim

        std::atomic<int> g_context{static_cast<int>(Context::OnFoot)};

        // SA_MOUSELOOK=legacy: the mouse is a right stick again (the old behaviour, also what the settings key chooses)
        bool legacyMouseLook()
        {
            return sa_env::equalsAny("SA_MOUSELOOK", {"legacy", "stick", "1"}).value_or(false);
        }
        // [sa] the game has taken the controls away (cutscene, scripted scene): the mouse does not turn the camera either, as the
        // right stick does not. SA_MOUSELOOK_SCRIPTED=1: the mouse look runs then too (the old behaviour: it turned the follow
        // camera of the intro's scripted scenes)
        bool controlsDisabledByGame()
        {
            static const bool old = sa_env::is1("SA_MOUSELOOK_SCRIPTED");
            if (old || !g_ram)
                return false;
            uint16_t v;
            std::memcpy(&v, g_ram + kPad0DisableControls, 2);
            return v != 0;
        }
        // SA_FREEAIM=0: the aim button locks on to peds with every weapon (the game's own auto-aim)
        std::atomic<int> g_freeAimCmd{-1}; // "freeaim 0|1" command (diagnostics): overrides SA_FREEAIM at run time
        // [sa] controls.auto_lock (env SA_AUTO_LOCK 0 / 1 / 2): Off = free aim (the mouse aims), On = the game's own PS2 lock-on
        // for every weapon it locks with, Auto = On while the last input was a gamepad or touch, Off after the keyboard / mouse.
        std::atomic<int64_t> g_lastKbmNs{0}, g_lastPadNs{0}; // stamped by the mapper (steady_clock ns): keyboard / mouse, pad / touch
        bool autoLockWanted()
        {
            // [sa] KBMAIM: a keyboard and mouse that are the way of playing on a phone or tablet (platform::keyboardMouseActive)
            // aim as on a computer, free aim with the mouse, whatever the setting says for touch and pad; a finger (touch controls
            // back) or a pad used after them brings the setting's own aim back. Nothing saved changes. SA_KBM_AIM=0: the setting only.
            static const bool kbmAim = sa_env::defaultOn("SA_KBM_AIM");
            if (kbmAim && platform::keyboardMouseActive() && !padUsedLast())
                return false;
            const int v = settings::value("controls.auto_lock");
            return v != 2 ? v == 1 : padUsedLast();
        }
        // [sa] TOUCHCAM: on foot the touch controls hold the camera where the drag left it, as the captured mouse does on a
        // computer. Without it the game's follow-ped camera (a pad's camera: the right stick at rest) swung the view behind
        // the player by itself while walking sideways. touch.cam_follow (env SA_TOUCH_CAM_FOLLOW) On = that PS2 swing back;
        // SA_TOUCH_CAM_HOLD=0 = the old behaviour whatever the setting says. Only while the touch controls are the input used
        // last: a physical gamepad (its right stick at rest) and the keyboard keep the game's own camera.
        std::atomic<int64_t> g_lastTouchNs{0}; // the touch controls' last use (a button, the stick, a camera drag)
        std::atomic<bool> g_touchDragLook{true}; // touch "Drag to look around" (setTouchDragLook): off, nothing turns a held camera
        bool touchHoldsCamera()
        {
            static const bool on = sa_env::defaultOn("SA_TOUCH_CAM_HOLD");
            if (!on || !g_touchDragLook.load(std::memory_order_relaxed) || settings::value("touch.cam_follow") != 0 || settings::value("controls.camera_centre") != 0 || !input::virtualPad().on)
                return false;
            const int64_t t = g_lastTouchNs.load(std::memory_order_relaxed);
            const int64_t pad = platform::lastGamepadUseNs();
            const int64_t kbm = std::max(platform::lastKeyboardMouseNs(), g_lastKbmNs.load(std::memory_order_relaxed));
            return t >= pad && t >= kbm; // nothing used yet (all 0): the touch controls are shown = a touch device
        }
        bool freeAimOn()
        {
            if (const int c = g_freeAimCmd.load(); c >= 0)
                return c != 0;
            if (const auto v = sa_env::optExact("SA_FREEAIM"))
                return *v;
            return !legacyMouseLook() && !autoLockWanted();
        }

        // SA_VEHICLE_MOUSE=0: in a vehicle the mouse is a right stick again (the old behaviour)
        bool vehicleMouseOn()
        {
            return sa_env::flagExact("SA_VEHICLE_MOUSE", true);
        }

        // SA_VEHICLE_PITCH=0: in a vehicle the mouse turns the camera sideways only (the game keeps its own pitch; the A2 behaviour)
        bool vehiclePitchOn()
        {
            static const bool on = sa_env::defaultOn("SA_VEHICLE_PITCH");
            return on;
        }

        // in a vehicle: how long the camera stays where the mouse left it before the game swings it back behind the vehicle
        // (SA_CAR_RECENTER_MS, control command `carcam <ms>`; 0 = it stays until the mouse look is interrupted)
        std::atomic<int> g_carRecenterMs{sa_env::intClamped("SA_CAR_RECENTER_MS", 2000, 0, 60000)};

        // [sa] the vehicle the player steers by remote control (Zero's missions), 0 without one: the game gives the pad to it while CJ
        // stands or sits somewhere, so keys, touch buttons and camera go by it. SA_REMOTE_KEYS=0: as before (the on-foot keys)
        uint32_t remoteVehicle()
        {
            static const bool on = sa_env::defaultOn("SA_REMOTE_KEYS");
            uint32_t veh = 0;
            return on && rd32(addr::kPlayerRemoteVeh, veh) && veh && inRam(veh, 0x700) ? veh : 0u;
        }

        // The remote vehicle is the toy plane with the machine guns (RC Baron), and it moves: the fire key is L1, which fires them, and
        // not Circle, which stops the guns and blows the plane up. At rest it is Circle: "Press (Left mouse) to self-destruct".
        bool remoteBaronFlies()
        {
            constexpr uint16_t kRcBaron = 464;
            constexpr float kMoving = 2.0f / 50.0f; // 2 m/s
            const uint32_t veh = remoteVehicle();
            if (!veh)
                return false;
            uint16_t model = 0;
            float v[3];
            std::memcpy(&model, g_ram + veh + addr::kEntModelIndex, 2);
            std::memcpy(v, g_ram + veh + addr::net::kMoveSpeed, sizeof v);
            return model == kRcBaron && v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > kMoving * kMoving;
        }

        // The player's car has been off the ground for a moment (a kerb is not a jump).
        bool carInAir()
        {
            constexpr uint32_t kJumpMs = 200;
            uint32_t ms = 0;
            return rd32(addr::kPlayerAirMs, ms) && ms > kJumpMs && ms < 60000u;
        }

        std::atomic<bool> g_bicycle{false}; // the last Context::Bike was a bicycle (pedalled with Cross)

        Context readContext()
        {
            uint32_t ped = 0, flags = 0, veh = 0, sub = 0;
            if (g_ram && inRam(kMenuActive, 1) && g_ram[kMenuActive] != 0)
                return Context::Menu;
            veh = remoteVehicle();
            if (!veh && (!rd32(kPlayersPed, ped) || !inRam(ped, 0x600) || !rd32(ped + kPedFlags, flags) || !(flags & 0x100u) ||
                         !rd32(ped + kPedVehicle, veh) || !inRam(veh, 0x700)))
                return Context::OnFoot;
            if (!rd32(veh + kVehSubClass, sub))
                return Context::OnFoot;
            switch (sub & 0xFFu)
            {
            case 3: case 4: case 7: case 8: return Context::Aircraft;
            case 5: return Context::Boat;
            case 9: case 10: // 9 a motorbike, 10 a bicycle
                g_bicycle.store((sub & 0xFFu) == 10u, std::memory_order_relaxed);
                return Context::Bike;
            default: return Context::Car; // 0 automobile, 1 monster truck, 2 quad, 11 trailer, a train: car controls
            }
        }

        // [sa] TOUCHICONS: for the touch buttons' pictures (touch_overlay.cpp)
        std::atomic<int> g_weaponInHand{0};
        std::atomic<bool> g_vehicleNear{false};

        bool controlsDisabledByPad()
        {
            uint16_t v = 0;
            std::memcpy(&v, g_ram + kPad0DisableControls, 2);
            return v != 0;
        }

        void readOnFoot(Context ctx)
        {
            uint32_t ped = 0, matrix = 0, pool = 0, objs = 0, flags = 0, n = 0;
            if (ctx != Context::OnFoot || !rd32(kPlayersPed, ped) || !inRam(ped, 0x800) || !rd32(ped + 0x14u, matrix) || !inRam(matrix, 0x40))
            {
                g_weaponInHand.store(0, std::memory_order_relaxed);
                g_vehicleNear.store(false, std::memory_order_relaxed);
                return;
            }
            const uint32_t slot = g_ram[ped + kPedWeaponSlot];
            uint32_t weapon = 0;
            if (slot >= addr::net::kWeaponSlots || !rd32(ped + kPedWeapons + addr::net::kWeaponStride * slot, weapon))
                weapon = 0;
            g_weaponInHand.store(static_cast<int>(weapon), std::memory_order_relaxed);

            // Triangle also leaves shops and minigames and answers the tutorial boxes: the button stays then
            if (helpTextUp() || controlsDisabledByPad())
            {
                g_vehicleNear.store(true, std::memory_order_relaxed);
                return;
            }
            // near = a vehicle's middle within the range the game's own get-in searches, kept a little further
            const float reach = g_vehicleNear.load(std::memory_order_relaxed) ? 11.0f : 10.0f;
            float at[3];
            std::memcpy(at, g_ram + matrix + 0x30u, sizeof at);
            bool near = false;
            if (rd32(addr::kVehPoolPtr, pool) && rd32(pool, objs) && rd32(pool + 4u, flags) && rd32(pool + 8u, n) && n <= 0x1000u &&
                inRam(flags, n))
                for (uint32_t i = 0; i < n && !near; ++i)
                {
                    constexpr uint32_t kSize = 0xA80u, kType = 0x5D0u; // a pool slot's size; eVehicleType (6 train, 11 trailer)
                    const uint32_t v = objs + i * kSize;
                    uint32_t type = 0, m = 0;
                    if ((g_ram[flags + i] & 0x80u) || !inRam(v, kSize) || !rd32(v + kType, type) || type == 6u || type >= 11u ||
                        !rd32(v + 0x14u, m) || !inRam(m, 0x40))
                        continue;
                    float p[3];
                    std::memcpy(p, g_ram + m + 0x30u, sizeof p);
                    const float dx = p[0] - at[0], dy = p[1] - at[1], dz = p[2] - at[2];
                    near = dx * dx + dy * dy + dz * dz < reach * reach;
                }
            g_vehicleNear.store(near, std::memory_order_relaxed);
        }

        // ---- the bindings (settings controls.*; sa.ini) ----
        enum Action
        {
            A_FORWARD, A_BACK, A_LEFT, A_RIGHT, A_SPRINT, A_JUMP, A_CROUCH,
            A_USE, A_FIRE, A_AIM, A_L1, A_BEHIND, A_LOOKL, A_LOOKR, A_HANDBRAKE, A_HORN, A_SUBMISSION, A_CAMERA,
            A_VEHW_PREV, A_VEHW_NEXT, A_WALK,
            A_GROUP_FORWARD, A_GROUP_BACK,
            A_VEH_STICK_UP, A_VEH_STICK_LEFT, A_VEH_STICK_DOWN, A_VEH_STICK_RIGHT,
            A_CAM_UP, A_CAM_LEFT, A_CAM_DOWN, A_CAM_RIGHT, A_LEAN_FORWARD, A_LEAN_BACK,
            A_AIR_PRIMARY, A_AIR_SECONDARY,
            A_COUNT
        };
        using platform::Key;
        static_assert(A_COUNT == kControlCount, "core/mods/control_keys.h: one row per action, in this order");
        const auto &kBindings = kControlBindings;
        std::string settingKey(int a) { return std::string("controls.k_") + kBindings[a].id; }

        // the pad's report bits (active low in the report; `btns` below is the report's word)
        constexpr uint16_t PAD_LEFT = 0x0080u, PAD_DOWN = 0x0040u, PAD_RIGHT = 0x0020u, PAD_UP = 0x0010u, PAD_START = 0x0008u,
                           PAD_R3 = 0x0004u, PAD_L3 = 0x0002u, PAD_SELECT = 0x0001u, PAD_SQUARE = 0x8000u, PAD_CROSS = 0x4000u,
                           PAD_CIRCLE = 0x2000u, PAD_TRIANGLE = 0x1000u, PAD_R1 = 0x0800u, PAD_L1 = 0x0400u, PAD_R2 = 0x0200u,
                           PAD_L2 = 0x0100u;

        // ---- mouse (game thread: one pad poll = one step) ----
        std::atomic<int> g_injFrames{0}; // gamectl "mouse": counts per poll for a number of polls (hidden runs)
        std::atomic<float> g_injDx{0.0f}, g_injDy{0.0f};
        std::atomic<uint32_t> g_forceBtns{0}; // gamectl "padhold": report bits held down on top of the keys (hidden runs)
        // [sa] The mouse (or a camera drag) as the right stick of a script that holds the controls. The pool match strikes the cue
        // ball with it: the stick's POSITION is the cue, so the moved distance is the tilt, kept while the mouse rests for a moment
        // and then let go to the middle. No camera sign here: mouse back = stick down. The game's camera ignores the stick then.
        struct ScriptStick
        {
            float x = 0.0f, y = 0.0f;
            int64_t movedNs = 0;
            void move(float dx, float dy, int sens, int64_t nowNs)
            {
                const float full = 2400.0f / static_cast<float>(sens); // counts from the middle to the edge
                if (dx != 0.0f || dy != 0.0f)
                {
                    x = std::clamp(x + dx / full, -1.0f, 1.0f);
                    y = std::clamp(y + dy / full, -1.0f, 1.0f);
                    movedNs = nowNs;
                }
                else if (nowNs - movedNs > 700000000)
                    x = std::fabs(x) < 0.05f ? 0.0f : x * 0.7f, y = std::fabs(y) < 0.05f ? 0.0f : y * 0.7f;
            }
        } g_scriptStick; // the mapper's thread
        float g_lookX = 0.0f, g_lookY = 0.0f; // the smoothed stick
        std::atomic<int> g_injHold{0};        // polls the injected mouse still counts as "the mouse is in use" (hidden runs)
        // [sa] CAMFEEL: gamectl "mouse rate <counts/s x> <counts/s y> <ms>": a mouse moving at a constant speed, as the hardware
        // reports it: whole counts, as many as the time since the start has made (the A/B input for SA_MOUSE_SMOOTH)
        struct InjRate
        {
            bool on = false;
            float vx = 0.0f, vy = 0.0f;
            int64_t startNs = 0, endNs = 0;
            long sentX = 0, sentY = 0;
        } g_injRate;
        std::mutex g_injRateMutex;
        void injectRate(float &dx, float &dy)
        {
            std::lock_guard<std::mutex> lock(g_injRateMutex);
            if (!g_injRate.on)
                return;
            const int64_t now = std::min(sa_clock::nowNs(), g_injRate.endNs);
            const double t = static_cast<double>(now - g_injRate.startNs) * 1e-9;
            const long wx = static_cast<long>(std::trunc(g_injRate.vx * t)), wy = static_cast<long>(std::trunc(g_injRate.vy * t));
            dx += static_cast<float>(wx - g_injRate.sentX);
            dy += static_cast<float>(wy - g_injRate.sentY);
            g_injRate.sentX = wx;
            g_injRate.sentY = wy;
            if (now >= g_injRate.endNs)
                g_injRate.on = false;
        }

        // [sa] A3/A2: the camera angles the mouse owns while it looks around on foot. The pad poll only collects mouse counts; the
        // angles are written by the CCam::Process wrapper (camHook) right before the game's camera integrates, once per camera update.
        struct DirectLook
        {
            bool valid = false;
            int mode = 0;
            float alpha = 0.0f, beta = 0.0f;       // what the mouse made them (written before every camera update)
            float outAlpha = 0.0f, outBeta = 0.0f; // what the game left after its update
            float bias = 0.0f;                     // pitch the game adds / removes by itself (walking pulls it); fed back so the view stays where the mouse put it
            float px = 0.0f, py = 0.0f;            // mouse counts since the last camera update
            int live = 0;                          // camera updates the mouse still owns (refreshed by every poll)
            std::chrono::steady_clock::time_point lastMove{}; // vehicle: when the mouse last moved (it keeps the camera a while after)
            bool veh = false;                      // in a vehicle (the cam-on-a-string mode 18) instead of on foot
            float biasA = 0.0f;                    // vehicle: the game's own re-centring, fed back like the pitch pull
            float wa = 0.0f, wb = 0.0f;            // the angles written before this update (SA_CAM_EXACT: the view after it)
            int centred = 0;                       // like live: the mouse is the one in use, but it rests and the game has the camera (CAMCENTRE)
        } g_dl;
        // [sa] CARAIM3 (carKeepIn, below): the drive-by aim runs on the vehicle's own camera
        struct CarKeep
        {
            bool pointer = false;    // the last drive-by aim was begun with the mouse's / the touch controls' button (the pad poll)
            bool on = false;         // the aim that runs is on the vehicle's camera
            int16_t mode = 0;        // that camera's mode (18, boats 22)
            uint32_t veh = 0;        // the vehicle it follows
            int64_t ns = 0;          // when it last updated (0: never)
            uint8_t cam[0x238] = {}; // the whole CCam as that update left it
            float up = 0.0f;         // how far the view looks up past that camera's own limit (radians)
            uint32_t tilted = 0;     // the CCam whose Front / Up are turned up by it (0: none) ...
            float level[6] = {};     // ... and what they were
        } g_keep;
        PS2Runtime::RecompiledFunction g_origCam = nullptr;
        // diagnostics: `aimw <hex ped offset> <float> [rel]` writes a float into the player ped before every camera update (rel: added to
        // ped+0x598), `aimw off` stops
        std::atomic<uint32_t> g_aimwOff{0};
        std::atomic<float> g_aimwVal{0.0f};
        std::atomic<bool> g_aimwRel{false}, g_aimwHold{false};
        void aimwApply()
        {
            const uint32_t off = g_aimwOff.load();
            uint32_t ped = 0;
            if (!off || !rd32(kPlayersPed, ped) || !inRam(ped, 0x800))
                return;
            float v = g_aimwVal.load();
            if (g_aimwOff.load() == 0x59Cu && g_aimwHold.load()) // keep the body where it is, only the aim rotation moves
            {
                static float base = 0.0f;
                static bool have = false;
                if (!have)
                {
                    rdf(ped + 0x598u, base);
                    have = true;
                }
                wrf(ped + 0x598u, base);
                wrf(ped + 0x59Cu, base + v);
                return;
            }
            if (g_aimwRel.load())
            {
                float cur = 0.0f;
                rdf(ped + 0x598u, cur);
                v += cur;
            }
            wrf(ped + off, v);
        }
        // diagnostics: `wabs <hex addr> <hex word>` rewrites a word before / after every camera update (up to 8), `wabs off`
        std::atomic<int> g_wabsN{0};
        std::atomic<uint32_t> g_wabsA[8], g_wabsV[8];
        void wabsApply()
        {
            for (int i = 0, n = g_wabsN.load(); i < n; ++i)
                wr32(g_wabsA[i].load(), g_wabsV[i].load());
        }
        uint32_t lockNow()
        {
            uint32_t ped = 0, t = 0;
            if (rd32(kPlayersPed, ped) && inRam(ped, 0x800))
                rd32(ped + kPedLockTarget, t);
            return t;
        }
        using addr::kFnCamProcess; // CCam::Process(CCam *)
        core::input::HoldToggle g_aimKey, g_walkKey; // the pad poll's thread
        std::atomic<bool> g_aimHeldFoot{false};       // [sa] aim held on foot, including empty hands
        std::atomic<bool> g_freeAimFirearm{false};    // [sa] original firearm free aim path
        std::atomic<bool> g_clearLock{false};          // aim held on foot with free aim on: the camera hook clears the lock-on as well
        void clearLockOn();
        bool lockClearAllowed(uint32_t ped);

        // [sa] A2/C3: the player's lock-on target search (a0 = ped; the callers in the on-foot weapon task ignore v0):
        // 0x1A4260 picks the first target when the aim button goes down, 0x1A4E30 the next one (L2 / R2 / the wheel while
        // aiming). Clearing ped +0x75C after the fact (C3a) still let the frame of the search mark the target: the marker routine
        // 0x13F5E0 ran with it, and the plain clear skipped the game's own ClearWeaponTarget, so the marker faded out over 400 ms
        // (0x13F6F0 = now + 400). With free aim the search simply finds nothing, so the lock never exists.
        using addr::kFnFindLockOn, addr::kFnFindNextLockOn;
        PS2Runtime::RecompiledFunction g_origFindLock = nullptr, g_origFindNext = nullptr;
        std::atomic<int> g_lockRefused{0};
        bool refuseLockOn(R5900Context *ctx)
        {
            uint32_t player = 0;
            const uint32_t ped = getRegU32(ctx, 4);
            if (!g_clearLock.load(std::memory_order_relaxed) || !rd32(kPlayersPed, player) || ped != player || !lockClearAllowed(ped))
                return false;
            clearLockOn();
            g_lockRefused.fetch_add(1, std::memory_order_relaxed);
            setReturnU32(ctx, 0);
            ctx->pc = getRegU32(ctx, 31);
            return true;
        }
        PS2_GUEST_CC void findLockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!refuseLockOn(ctx))
                g_origFindLock(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void findNextLockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!refuseLockOn(ctx))
                g_origFindNext(rdram, ctx, runtime);
        }
        std::atomic<int> g_cdbg[4] = {};               // "mlook" command: mode, alpha, beta (x1000), locks cleared

        // last report, for the "pad" command
        std::atomic<uint32_t> g_lastButtons{0xFFFF};
        std::atomic<int> g_lastSticks[4] = {};

        // controls.aim_mode: 0 hold (default), 1 toggle. SA_AIM_TOGGLE=1 forces the toggle (also the old setting's env name).
        bool aimToggleOn() { return settings::value("controls.aim_mode") == 1; }

        float mouseCurve(float counts, float full)
        {
            const float v = std::clamp(counts / full, -1.0f, 1.0f);
            return v;
        }

        float wrapPi(float a)
        {
            while (a > 3.14159265f)
                a -= 6.2831853f;
            while (a < -3.14159265f)
                a += 6.2831853f;
            return a;
        }

        // diagnostic (SA_CTRL_LOG=1): one line per pad poll with what the game left in the active camera
        void camLog(float dx, float dy)
        {
            static const bool on = sa_env::isSet("SA_CTRL_LOG");
            if (!on || !g_ram)
                return;
            static int n = 0;
            if (sa_env::isSet("SA_CTRL_LOCKLOG"))
                std::fprintf(stderr, "[lock] poll %08x\n", lockNow());
            const uint8_t active = g_ram[kTheCamera + 0x59u];
            if (active > 2)
                return;
            const uint32_t cam = kTheCamera + kCamArray + kCamStride * active;
            int16_t mode;
            std::memcpy(&mode, g_ram + cam + kCamMode, 2);
            float a = 0, b = 0, fz = 0, sz = 0, sa = 0, sb = 0, fx = 0, fy = 0;
            rdf(cam + kCamAlpha, a);
            rdf(cam + kCamBeta, b);
            rdf(cam + 0x190u, fx);
            rdf(cam + 0x194u, fy);
            rdf(cam + 0x198u, fz);
            rdf(cam + 0x148u + 8, sz);
            rdf(cam + kCamAlphaSpeed, sa);
            rdf(cam + kCamBetaSpeed, sb);
            std::fprintf(stderr, "[dlog] %d mode=%d a=%.4f b=%.4f lastW=%.4f front=%.3f,%.3f,%.3f src.z=%.2f spdA=%.4f spdB=%.4f dx=%.1f dy=%.1f\n", n++, mode, a, b,
                         g_dl.beta, fx, fy, fz, sz, sa, sb, dx, dy);
        }

        // [sa] A3/A2: the mouse turns the follow-ped / aim-weapon camera itself. The poll hands over the counts; camHook (below) applies them
        // to the camera angles right before CCam::Process, so the angles are written exactly once per camera update (writing in the poll
        // raced the game's own update: the pad is read about twice per camera update, which made the pitch alternate between the mouse's
        // value and the game's auto-pitch while walking). Returns false when the camera is not in a state we may drive.
        constexpr int16_t kModeCamOnString = 18; // third-person vehicle camera (cars, bikes, helicopters, planes)
        constexpr int16_t kModeBehindBoat = 22;  // the same camera code (0x209C90) for boats
        bool vehicleCamMode(int16_t m) { return m == kModeCamOnString || m == kModeBehindBoat; }
        constexpr int16_t kModeAimFromCar = 55; // MODE_AIMWEAPON_FROMCAR: the aimed drive-by (see driveBy below)
        // SA_DRIVEBY_MOUSE=0: the drive-by camera keeps the right-stick emulation instead of the direct mouse look
        bool driveByMouseOn()
        {
            static const bool on = sa_env::defaultOn("SA_DRIVEBY_MOUSE");
            return on;
        }
        // [sa] the first-person aim cameras (sniper rifle 7, rocket launcher 8, first person 16): the mouse turns them as it turns the
        // follow-ped / aim-weapon cameras, with the sensitivity scaled by the zoom (FOV / 70). SA_FPAIM_MOUSE=0: the old behaviour
        // (the mouse does nothing there, only the stick aims)
        constexpr int16_t kModeSniper = 7, kModeRocket = 8, kModeFirstPerson = 16;
        // [sa] the photo camera (weapon 43: mode 46, measured with `mlook`) and the heat-seeking rocket launcher (weapon 36: mode 51)
        // are first-person aim cameras too. SA_FPAIM_CAMERA=0: the mouse does nothing there (the old behaviour)
        constexpr int16_t kModePhotoCamera = 46, kModeRocketHs = 51;
        // [sa] the gun of a CJ who is fixed to something (04F4: the minigun on Zero's roof in "Air Raid", out of vans and helicopters): mode
        // 45. Its angles are the gun's, and the game keeps them inside the script's arc, so they are read back after the update and not
        // put past it. SA_FPAIM_ATTACHED=0: the mouse does nothing there (the old behaviour), only the sticks aim
        constexpr int16_t kModeAttachedGun = 45;
        bool attachedGunMode(int16_t m)
        {
            static const bool on = sa_env::defaultOn("SA_FPAIM_ATTACHED");
            return on && m == kModeAttachedGun;
        }
        bool firstPersonAimMode(int16_t m)
        {
            static const bool more = sa_env::defaultOn("SA_FPAIM_CAMERA");
            return m == kModeSniper || m == kModeRocket || m == kModeFirstPerson || attachedGunMode(m) || (more && (m == kModePhotoCamera || m == kModeRocketHs));
        }
        std::atomic<int> g_fpAimCmd{-1}; // "fpaim 0|1" control command: overrides SA_FPAIM_MOUSE at run time
        bool fpAimMouseOn()
        {
            if (const int c = g_fpAimCmd.load(std::memory_order_relaxed); c >= 0)
                return c != 0;
            static const bool on = sa_env::defaultOn("SA_FPAIM_MOUSE");
            return on;
        }
        // [sa] STEADYCAM (controls.steady_camera): the follow cameras (on foot 4, vehicle 18, boat 22) do not move by themselves,
        // for players the automatic motion makes sick. camHook holds the view the player left, whatever the input (it needs no
        // mouse or touch hold): no swing behind the player / vehicle, no pitch on slopes, no roll, no wider FOV at speed, no
        // shake; sa_timing_idlecam.cpp asks steadyCameraOn() for the idle camera. The right stick still turns the view (the
        // axis in use is the game's, the other stays), as do mouse and touch; the game still places the camera and keeps it out
        // of walls. In a vehicle the look left / right / behind buttons keep the game's view. A new camera (getting in or out,
        // after aiming, a teleport) is the game's for kSteadySettleMs so it can frame itself. Cutscenes and scripted scenes
        // (controls disabled, other modes) are untouched.
        constexpr int16_t kModeFollowPed = 4;
        constexpr int kSteadySettleMs = core::steadycam::kSettleMs;
        bool followCamMode(int16_t m) { return m == kModeFollowPed || vehicleCamMode(m); }
        // the pad as the game reads it (CPad::Pads[0], dead zone applied)
        int16_t padWord(uint32_t offset)
        {
            int16_t v = 0;
            std::memcpy(&v, g_ram + kPad0 + offset, 2);
            return v;
        }
        // a pad poll that does not own the camera: the next owner starts from the game's angles, unless the steady camera keeps them
        void dropLook()
        {
            if (!steadyCameraOn())
                g_dl.valid = false;
            g_dl.live = 0;
        }
        bool carAimReturnArm(); // [sa] CARAIM2 (below)
        bool directLook(float dx, float dy, bool veh)
        {
            if (!g_ram)
                return false;
            if (g_keep.on) // [sa] CARAIM3: the aim is the vehicle camera's, held as long as it lasts
            {
                veh = g_dl.veh = true;
                g_dl.live = 3;
                g_dl.lastMove = std::chrono::steady_clock::now();
            }
            if (veh != g_dl.veh)
            {
                g_dl.veh = veh;
                g_dl.valid = false;
                g_dl.live = 0;
                // [sa] CARAIM2: back from the drive-by aim: the mouse holds the vehicle camera where the aim looked
                if (veh && carAimReturnArm())
                {
                    g_dl.lastMove = std::chrono::steady_clock::now();
                    g_dl.live = 3;
                }
            }
            g_dl.px += dx;
            g_dl.py += dy;
            if (!veh)
            {
                // [sa] CAMCENTRE (controls.camera_centre): on foot in the plain follow camera the mouse owns the view while it moves and
                // for kCentreHoldMs after; then the game's own follow camera takes over and swings behind CJ while he moves, as on the
                // console (the game does it per frame time: frame rate independent). Aiming (other camera modes) keeps the hold.
                if (settings::value("controls.camera_centre") != 0 && g_ram[kTheCamera + 0x59u] <= 2)
                {
                    int16_t m = 0;
                    std::memcpy(&m, g_ram + kTheCamera + kCamArray + kCamStride * g_ram[kTheCamera + 0x59u] + kCamMode, 2);
                    const auto now = std::chrono::steady_clock::now();
                    if (dx != 0.0f || dy != 0.0f || m != kModeFollowPed)
                        g_dl.lastMove = now;
                    constexpr int kCentreHoldMs = 700;
                    if (now - g_dl.lastMove >= std::chrono::milliseconds(kCentreHoldMs))
                    {
                        dropLook();
                        g_dl.centred = 3; // [sa] AIMEASE: an aim that starts now starts from the view on screen
                        return true;
                    }
                }
                g_dl.centred = 0;
                g_dl.live = 3;
            }
            else
            {
                // a vehicle: the mouse owns the camera (yaw and pitch) while it moves and for g_carRecenterMs after (0 = until
                // the mouse look is interrupted); then the game's own re-centring behind the vehicle takes over
                const auto now = std::chrono::steady_clock::now();
                const bool moved = dx != 0.0f || dy != 0.0f;
                if (moved)
                    g_dl.lastMove = now;
                const int ms = g_carRecenterMs.load(std::memory_order_relaxed);
                const bool owned = (moved || g_dl.live > 0) &&
                                   (ms == 0 || now - g_dl.lastMove < std::chrono::milliseconds(ms));
                g_dl.live = owned ? 3 : 0;
                if (!owned)
                    dropLook();
            }
            return true;
        }

        // [sa] A2/C1: the vehicle camera (mode 18, 0x209C90) keeps two points on its "string" (+0x1D8 and +0x1E4, read back every
        // update: Front = target - point) and derives the pitch from them, so writing beta alone was pulled back at once (only
        // 32 % of it showed). Turn both points about the vehicle to pitch w, keeping their distance along the old direction and the
        // heading; the game then runs its own distance / collision / smoothing from there.
        // alpha (STEADYCAM): turn them to that heading too, so a held view's distance and collision are worked out along it
        void stringPitch(uint32_t cam, float w, const float *alpha = nullptr)
        {
            uint32_t ped = 0, veh = 0, mat = 0;
            veh = remoteVehicle();
            if (!veh && (!rd32(kPlayersPed, ped) || !rd32(ped + kPedVehicle, veh) || !inRam(veh, 0x100)))
                return;
            float c[3];
            if (rd32(veh + 0x14u, mat) && mat && inRam(mat, 0x40))
            {
                for (int i = 0; i < 3; ++i)
                    rdf(mat + 0x30u + 4 * i, c[i]);
            }
            else
                for (int i = 0; i < 3; ++i)
                    rdf(veh + 0x4u + 4 * i, c[i]);
            float p1[3], p2[3];
            for (int i = 0; i < 3; ++i)
            {
                rdf(cam + 0x1D8u + 4 * i, p1[i]);
                rdf(cam + 0x1E4u + 4 * i, p2[i]);
            }
            const float d[3] = {c[0] - p1[0], c[1] - p1[1], c[2] - p1[2]};
            const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float h = std::sqrt(d[0] * d[0] + d[1] * d[1]);
            if (len < 0.5f || h < 1e-3f)
                return;
            const float f[3] = {d[0] / len, d[1] / len, d[2] / len};
            const float hx = alpha ? -std::cos(*alpha) : d[0] / h, hy = alpha ? -std::sin(*alpha) : d[1] / h;
            const float nf[3] = {hx * std::cos(w), hy * std::cos(w), std::sin(w)};
            for (float *pt : {p1, p2})
            {
                // distance of the point from the vehicle along the old direction
                const float r = (c[0] - pt[0]) * f[0] + (c[1] - pt[1]) * f[1] + (c[2] - pt[2]) * f[2];
                for (int i = 0; i < 3; ++i)
                    pt[i] = c[i] - r * nf[i];
            }
            for (int i = 0; i < 3; ++i)
            {
                wrf(cam + 0x1D8u + 4 * i, p1[i]);
                wrf(cam + 0x1E4u + 4 * i, p2[i]);
            }
        }

        // [sa] W-CTRL2: the view the mouse asked for, exactly. The game's follow-ped / vehicle camera still moves the angles
        // a little in every update (pitch pull while walking, re-centring behind the vehicle, its own smoothing; measured
        // walking at 60 fps: pitch out -0.17 .. -0.25 around a wanted -0.20 from one update to the next, in a car yaw
        // +-0.018). Writing the angles before the update alone (with the integral feedback on what came out) showed that
        // per-update pull on screen and amplified its frame-to-frame changes (gain up to 1.8): the wobble. Now the
        // update's result is turned onto the wanted direction afterwards: Front, Up and Source - Target (cam +0x190,
        // +0x1B4, +0x19C / +0x1A8 about Target +0x148) are rotated by the rotation from the game's Front to the wanted
        // one, and the angles are stored as wanted. Distance and collision pull-in stay the game's.
        // SA_CAM_EXACT=0: the old pre-write + feedback only.
        std::atomic<bool> g_camExact{sa_env::defaultOn("SA_CAM_EXACT")};
        bool camExactOn() { return g_camExact.load(std::memory_order_relaxed); }
        // [sa] WJUMP: the camera update runs to its end. An EE checkpoint (VBlank / timer deadline, time slice) inside the game's
        // CCam::Process unwound it to the scheduler, which later resumed the guest mid-body: everything camHook does after
        // g_origCam (the exact view turn below) was skipped for that frame, so CCamera::Process built the frame's camera
        // from the game's own follow-cam pull (pitch ~2 deg off at a raised view, measured in guest RAM: matrix at.z
        // 0.371 for one frame instead of 0.409). The frame-start copy the world / vehicles are drawn with took it, the
        // peds did not: the world jumped for one frame ~1 in 400 frames, invisible to the camera recorder (whose hook is
        // cut short the same way). Now checkpoints are deferred while the original runs (EeScheduler::deferCheckpoints).
        // SA_CAM_ATOMIC=0 / `camatomic 0`: as before. g_camCut counts updates still cut short (`camatomic`, F9).
        std::atomic<bool> g_camAtomic{sa_env::defaultOn("SA_CAM_ATOMIC")};
        std::atomic<uint64_t> g_camUpdates{0}, g_camCut{0}, g_camCutMine{0};
        constexpr uint32_t kCamTarget = 0x148u, kCamFront = 0x190u, kCamSource = 0x19Cu, kCamSource2 = 0x1A8u, kCamUp = 0x1B4u;

        // [sa] CAMFEEL: mouse sub-count smoothing. A mouse reports whole counts (0.0025 rad = 0.143 deg each at the default
        // sensitivity); a slow pan at 120 camera updates a second hands the camera 3,0,3,1,0,2 counts in a row, a visible
        // angular stutter. With the smoothing on, the counts of a camera update go into a queue and each update takes the part
        // 1 - exp(-dt / tau) of it (tau = one camera update, at most 10 ms): the fractional rest is spread over the next updates.
        // Nothing is lost (the queue is flushed once the mouse stops, a cut / mode change drops it as before). The added delay is
        // the queue's mean wait: ~0.6 camera updates (5 ms at 120 Hz), less at lower rates. Touch drags are not smoothed.
        // SA_MOUSE_SMOOTH=0 / `mouse smooth off`: counts go straight to the camera (as before); SA_MOUSE_SMOOTH_MS / `mouse smooth
        // <ms>`: a fixed tau instead of one camera update.
        std::atomic<int> g_smoothOn{sa_env::off("SA_MOUSE_SMOOTH") ? 0 : 1};
        std::atomic<float> g_smoothMs{[] {
            const auto e = sa_env::optDouble("SA_MOUSE_SMOOTH_MS");
            return e ? std::clamp(static_cast<float>(*e), 0.0f, 50.0f) : 0.0f;
        }()};
        struct MouseSmooth
        {
            float qx = 0.0f, qy = 0.0f; // counts not handed to the camera yet
            int64_t lastNs = 0;
            float dtAvg = 8.33f; // camera update interval (ms), averaged
            // Little's law: mean wait = sum(queue * dt) / sum(counts in)
            double waitSum = 0.0, inSum = 0.0;
            uint64_t updates = 0;
        } g_ms;
        bool g_dlTouch = false; // the counts of this poll came from a touch drag (not smoothed)
        void smoothCounts(float &px, float &py, bool moved)
        {
            const int64_t now = sa_clock::nowNs();
            float dt = g_ms.lastNs ? static_cast<float>(now - g_ms.lastNs) * 1e-6f : g_ms.dtAvg;
            g_ms.lastNs = now;
            dt = std::clamp(dt, 0.5f, 100.0f);
            g_ms.dtAvg += 0.1f * (std::min(dt, 50.0f) - g_ms.dtAvg);
            if (!g_smoothOn.load(std::memory_order_relaxed) || g_dlTouch)
            {
                px += g_ms.qx;
                py += g_ms.qy;
                g_ms.qx = g_ms.qy = 0.0f;
                return;
            }
            const float fixed = g_smoothMs.load(std::memory_order_relaxed);
            const float tau = fixed > 0.0f ? fixed : std::clamp(g_ms.dtAvg, 1.0f, 10.0f);
            g_ms.qx += px;
            g_ms.qy += py;
            g_ms.inSum += std::fabs(px) + std::fabs(py);
            const float take = 1.0f - std::exp(-dt / tau);
            px = g_ms.qx * take;
            py = g_ms.qy * take;
            g_ms.qx -= px;
            g_ms.qy -= py;
            if (!moved && std::fabs(g_ms.qx) < 0.05f && std::fabs(g_ms.qy) < 0.05f)
            {
                px += g_ms.qx; // the mouse stopped: the last sliver now, nothing left to creep
                py += g_ms.qy;
                g_ms.qx = g_ms.qy = 0.0f;
            }
            g_ms.waitSum += (std::fabs(g_ms.qx) + std::fabs(g_ms.qy)) * dt;
            ++g_ms.updates;
        }
        void smoothDrop() { g_ms.qx = g_ms.qy = 0.0f; }

        // [sa] CAMFEEL diagnostic (SA_CAMFEEL_LOG=1): one line per mouse-held camera update with the game's own result before the
        // exact view turn: step, Source - Target distance, the string point +0x1E4's distance, CCamera +0xC60 (height offset) and
        // the camera matrix position the frame before.
        void camFeelLog(uint32_t cam, const char *tag)
        {
            static const bool on = sa_env::isSet("SA_CAMFEEL_LOG");
            if (!on || !g_ram)
                return;
            float s[3], t[3], p2[3], f[3], m[3], step = 0, c60 = 0, zoom = 0;
            for (int i = 0; i < 3; ++i)
            {
                rdf(cam + kCamSource + 4 * i, s[i]);
                rdf(cam + kCamTarget + 4 * i, t[i]);
                rdf(cam + 0x1E4u + 4 * i, p2[i]);
                rdf(cam + kCamFront + 4 * i, f[i]);
                rdf(::gtasa::addr::kCameraMatrix + 0x30u + 4 * i, m[i]);
            }
            rdf(::gtasa::addr::kTimerTimeStep, step);
            rdf(kTheCamera + 0xC60u, c60);
            rdf(::gtasa::addr::kCameraZoomLogged, zoom);
            auto dist = [](const float *a, const float *b) {
                float sum = 0.0f;
                for (int k = 0; k < 3; ++k)
                    sum += (a[k] - b[k]) * (a[k] - b[k]);
                return std::sqrt(sum);
            };
            std::fprintf(stderr, "[camfeel] %s ns=%lld step=%.4f dST=%.5f dTP2=%.5f c60=%.5f zoom=%.4f S=%.4f,%.4f,%.4f T=%.4f,%.4f,%.4f F=%.4f,%.4f,%.4f M=%.4f,%.4f,%.4f\n",
                         tag, static_cast<long long>(sa_clock::nowNs()), step, dist(s, t), dist(t, p2), c60, zoom, s[0], s[1], s[2], t[0], t[1], t[2], f[0], f[1],
                         f[2], m[0], m[1], m[2]);
        }
        // part < 1: only that part of the way (the hand-over back to the game's own camera, below)
        // [sa] CAMFEEL: zoom pulse. The follow-ped camera's collision step (0x225AD0, called at the end of CCam::Process_FollowPed
        // 0x207ED0 with a1 = Source cam +0x19C, a2 = Target) keeps a pulled-in fraction of the distance (0x665464): a hit snaps
        // it in at once; without one it creeps back out by rate * step - but only in an update whose unpulled Source moved
        // more than a threshold since the last update (kept at 0x6FF4B0). With the mouse holding the camera the game still
        // pulls the pitch a little in every update by an amount that depends on the step, so at a varying step (120 Hz, the
        // 1-1-2 present cadence) that Source moved every update: it crept out on every long step and snapped back in on the
        // next (+30 mm, out and back, near walls: the user's 1.4-3 cm "breathing"). Then the exact view turn put the result on
        // the wanted view. Now, while the mouse holds the camera on foot, the Source is put onto the wanted view BEFORE the
        // collision step (same distance): the collision is tested along the view that is shown, a still mouse is a still
        // Source (no creep), and the view turn after the update keeps it. SA_CAM_COLAIM=0 / `camcol 0`: as before.
        std::atomic<bool> g_colAim{sa_env::defaultOn("SA_CAM_COLAIM")};
        constexpr uint32_t kFnCamCollision = ::gtasa::addr::kFnCamFollowCollision;
        PS2Runtime::RecompiledFunction g_origCol = nullptr;
        uint32_t g_colArmCam = 0; // set by camHook around the original while the mouse holds an on-foot camera (game thread)
        bool g_colAimed = false;  // the collision step of this update ran on the wanted view
        std::atomic<uint64_t> g_colAimCount{0};
        float g_colW[3] = {};
        PS2_GUEST_CC void colHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t src = getRegU32(ctx, 5) & 0x1FFFFFFFu, tgt = getRegU32(ctx, 6) & 0x1FFFFFFFu;
            if (g_colArmCam && src == g_colArmCam + 0x19Cu && inRam(tgt, 12) && g_colAim.load(std::memory_order_relaxed))
            {
                float sv[3], tv[3];
                bool ok = true;
                for (int i = 0; i < 3; ++i)
                    ok = ok && rdf(src + 4 * i, sv[i]) && rdf(tgt + 4 * i, tv[i]);
                float dl2 = 0.0f;
                for (int i = 0; ok && i < 3; ++i)
                    dl2 += (sv[i] - tv[i]) * (sv[i] - tv[i]);
                const float dl = ok ? std::sqrt(dl2) : 0.0f;
                if (dl > 0.05f)
                {
                    for (int i = 0; i < 3; ++i)
                        wrf(src + 4 * i, tv[i] - dl * g_colW[i]);
                    g_colAimed = true;
                    g_colAimCount.fetch_add(1, std::memory_order_relaxed);
                }
            }
            g_origCol(rdram, ctx, runtime);
        }

        // Up square to Front with no roll (STEADYCAM; AIMSTART's whole turn: the aim camera has none, and a turn made of steps
        // would leave one)
        void levelUp(uint32_t cam)
        {
            float f[3];
            for (int i = 0; i < 3; ++i)
                if (!rdf(cam + kCamFront + 4 * i, f[i]))
                    return;
            const float up[3] = {-f[0] * f[2], -f[1] * f[2], 1.0f - f[2] * f[2]};
            const float l = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
            if (l > 0.2f)
                for (int i = 0; i < 3; ++i)
                    wrf(cam + kCamUp + 4 * i, up[i] / l);
        }
        // turn: kTurnSmall leaves a view more than ~37 degrees off as the game made it; kTurnWhole turns any view (the first update
        // of an aim camera, AIMSTART), one more than ~78 degrees off in four steps (the turn below divides by 1 + cos)
        enum Turn { kTurnSmall, kTurnWhole, kTurnStep };
        void rotateView(uint32_t cam, float alpha, float beta, float part = 1.0f, Turn turn = kTurnSmall)
        {
            float f[3], up[3], s[3], s2[3], t[3];
            for (int i = 0; i < 3; ++i)
                if (!rdf(cam + kCamFront + 4 * i, f[i]) || !rdf(cam + kCamUp + 4 * i, up[i]) || !rdf(cam + kCamSource + 4 * i, s[i]) ||
                    !rdf(cam + kCamSource2 + 4 * i, s2[i]) || !rdf(cam + kCamTarget + 4 * i, t[i]))
                    return;
            const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            if (fl < 1e-4f)
                return;
            for (float &x : f)
                x /= fl;
            // front = (cos(alpha + pi) cos(beta), sin(alpha + pi) cos(beta), sin(beta)) (measured)
            float w[3] = {-std::cos(alpha) * std::cos(beta), -std::sin(alpha) * std::cos(beta), std::sin(beta)};
            if (part < 1.0f)
            {
                for (int i = 0; i < 3; ++i)
                    w[i] = f[i] + part * (w[i] - f[i]);
                const float wl = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                if (wl < 1e-4f)
                    return;
                for (float &x : w)
                    x /= wl;
            }
            // rotation taking f onto w (Rodrigues): axis k = f x w, cos c = f . w
            const float k[3] = {f[1] * w[2] - f[2] * w[1], f[2] * w[0] - f[0] * w[2], f[0] * w[1] - f[1] * w[0]};
            const float c = f[0] * w[0] + f[1] * w[1] + f[2] * w[2];
            if (c < 0.8f && turn == kTurnSmall) // more than ~37 degrees apart: not a small correction (a cut the hook did not see); leave the game's view
                return;
            if (c < 0.2f && turn == kTurnWhole && part >= 1.0f)
            {
                // the angles of the game's view, then a quarter of the way each time (at most 45 degrees of heading)
                const float ca = wrapPi(std::atan2(f[1], f[0]) - 3.14159265f), cb = std::asin(std::clamp(f[2], -1.0f, 1.0f));
                const float da = wrapPi(alpha - ca), db = beta - cb;
                for (int i = 1; i <= 4; ++i)
                    rotateView(cam, wrapPi(ca + da * 0.25f * static_cast<float>(i)), cb + db * 0.25f * static_cast<float>(i), 1.0f, kTurnStep);
                levelUp(cam); // the steps' turns about tilted axes added up to a roll (7.5 degrees measured for 87 degrees of heading)
                return;
            }
            if (1.0f + c < 1e-3f) // straight opposite: no axis (kTurnStep only; its steps are far smaller)
                return;
            auto rot = [&](float *v) {
                // v' = v c + (k x v) + k (k . v) / (1 + c)
                const float kv[3] = {k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0]};
                const float kd = (k[0] * v[0] + k[1] * v[1] + k[2] * v[2]) / (1.0f + c);
                for (int i = 0; i < 3; ++i)
                    v[i] = v[i] * c + kv[i] + k[i] * kd;
            };
            const bool sameSrc = s2[0] == s[0] && s2[1] == s[1] && s2[2] == s[2];
            float d[3] = {s[0] - t[0], s[1] - t[1], s[2] - t[2]};
            if (g_colAimed && part >= 1.0f)
            {
                // [sa] CAMFEEL: the collision already ran along the wanted view (colHook): Source is behind Target on it
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int i = 0; i < 3; ++i)
                    d[i] = -dl * w[i];
            }
            else
                rot(d);
            rot(up);
            for (int i = 0; i < 3; ++i)
            {
                wrf(cam + kCamFront + 4 * i, w[i]);
                wrf(cam + kCamUp + 4 * i, up[i]);
                wrf(cam + kCamSource + 4 * i, t[i] + d[i]);
                if (sameSrc)
                    wrf(cam + kCamSource2 + 4 * i, t[i] + d[i]);
            }
            if (turn == kTurnWhole) // a turn about a tilted axis rolls the view too (and the drive-by's first frame comes rolled)
                levelUp(cam);
        }
        std::atomic<int> g_exactCount{0};
        // when the mouse lets go of the camera (vehicle: SA_CAR_RECENTER_MS after the last move), the game's own view takes
        // over over kHandOverMs instead of in one update (it had settled up to 0.05 rad away in the next frame: a snap)
        constexpr int kHandOverMs = 300;
        struct HandOver
        {
            bool on = false;
            int16_t mode = 0;
            uint32_t cam = 0;
            float wa = 0.0f, wb = 0.0f;
            std::chrono::steady_clock::time_point start{};
        } g_ho;
        std::atomic<int> g_camState{0}; // mouseLookState()

        // [sa] CARAIM: the aim camera from a vehicle (mode 55, the drive-by) starts where the vehicle camera looked. The game's
        // CCam::Process_AimWeapon set the heading of a new mode-55 camera to the vehicle's front, and camHook followed that new
        // camera (a new mode is a cut), so pressing aim with the mouse camera orbited to the side or behind the car snapped the
        // view to the front first. Now the heading of the vehicle camera's last rendered Front (cam +0x190, world space; mode
        // 18 / 22, mouse-held or not) is kept, and a mode-55 camera entered within kCarAimCarryMs of it starts at that heading
        // (the pitch stays the game's: the vehicle camera looks down at the car). The free rotation is unchanged.
        // SA_CARAIM_CARRY=0 / `caraim 0`: the old behaviour (the aim starts at the vehicle's front).
        std::atomic<bool> g_carAimCarry{sa_env::defaultOn("SA_CARAIM_CARRY")};
        constexpr int64_t kCarAimCarryMs = 1500;
        struct CarLook
        {
            int64_t ns = 0;        // when the vehicle camera last updated (0: never)
            float heading = 0.0f;  // atan2(front.y, front.x) of its Front
        } g_carLook;
        std::atomic<int> g_carAimCarried{0};       // diagnostics: aim cameras started at the carried heading
        std::atomic<int> g_carAimLast{0};          // diagnostics: that heading (x1000)
        // [sa] CARAIM2: the way back. Letting go of the aim switched the camera back to the vehicle camera (18 / 22), whose
        // new camera starts behind the vehicle, and the mouse look dropped its hold on a mode change: the view swung back
        // behind the car. Now the heading of the aim camera's last rendered Front is kept (g_aimLook); when the mouse look
        // takes the vehicle camera within kCarAimReturnMs of it, the vehicle camera starts at that heading and the mouse holds
        // it as if it had just moved there (lastMove = now): after SA_CAR_RECENTER_MS (`carcam`) without mouse movement the
        // game's own re-centring behind the vehicle takes over, as for any mouse look. Mouse / touch only (the pad keeps the
        // game's behaviour). SA_CARAIM_RETURN=0 / `caraim ret 0`: the old behaviour (the view swings back behind the car).
        std::atomic<bool> g_carAimReturn{sa_env::defaultOn("SA_CARAIM_RETURN")};
        constexpr int64_t kCarAimReturnMs = 500;
        struct AimLook
        {
            int64_t ns = 0;       // when the drive-by aim camera last updated (0: never / used)
            float heading = 0.0f; // atan2(front.y, front.x) of its Front
        } g_aimLook;
        bool g_carRetPending = false;  // the next vehicle-camera entry of the mouse look starts at g_carRetHeading
        float g_carRetHeading = 0.0f;
        std::atomic<int> g_carAimReturned{0}; // diagnostics: vehicle cameras started at the aim heading
        std::atomic<int> g_carAimRetLast{0};  // diagnostics: that heading (x1000)
        // called by directLook when the mouse look switches to a vehicle camera: true (and the heading kept for camHook) when
        // that follows a drive-by aim camera the mouse looked through just now
        bool carAimReturnArm()
        {
            const bool fresh = g_aimLook.ns && sa_clock::nowNs() - g_aimLook.ns < kCarAimReturnMs * 1000000;
            g_carRetPending = fresh && g_carAimReturn.load(std::memory_order_relaxed);
            if (g_carRetPending)
                g_carRetHeading = g_aimLook.heading;
            g_aimLook.ns = 0;
            return g_carRetPending;
        }
        // the camera's world heading (atan2 of Front's x / y), false if Front is (near) vertical
        bool camHeading(uint32_t cam, float &h)
        {
            float fx = 0.0f, fy = 0.0f;
            if (!rdf(cam + kCamFront, fx) || !rdf(cam + kCamFront + 4, fy) || fx * fx + fy * fy < 1e-4f)
                return false;
            h = std::atan2(fy, fx);
            return true;
        }

        // [sa] STEADYCAM: the view's own angles (as rotateView takes them), for holding what is on screen
        bool viewAngles(uint32_t cam, float &alpha, float &beta)
        {
            float h = 0.0f, fz = 0.0f;
            if (!camHeading(cam, h) || !rdf(cam + kCamFront + 8, fz))
                return false;
            alpha = wrapPi(h - 3.14159265f);
            beta = std::asin(std::clamp(fz, -1.0f, 1.0f));
            return true;
        }
        // [sa] STEADYCAM: Up level (no roll), FOV no wider than the on-foot one (the vehicle camera widens it with speed)
        void steadyView(uint32_t cam)
        {
            levelUp(cam);
            float fov = 0.0f;
            if (rdf(cam + kCamFov, fov) && fov > 70.0f)
                wrf(cam + kCamFov, 70.0f);
        }

        // [sa] AIMRELEASE: the aim camera (53) is let go on foot. With a weapon aimed with the arm alone (the 9mm) and CJ's body more
        // than 30 degrees off the camera, the game cuts (CamControl 0x2190E8..0x219204, then 0x2198AC: mode 4 and the reset byte) and
        // Process_FollowPed starts its camera behind CJ (0x20834C). The mouse holds the view, so that was one update's picture from
        // behind him (too far off for rotateView) and then the held view again: a jerk, the worse the more he faced the camera. The
        // game has a flag for "keep the angles" in that reset (TheCamera +0x28, read at 0x208328 / 0x2083C8 / 0x2085D8): set for this
        // one update, the reset starts from the held view. SA_AIM_RELEASE_HOLD=0: the old jump.
        bool aimReleaseHoldOn()
        {
            static const bool on = sa_env::defaultOn("SA_AIM_RELEASE_HOLD");
            return on;
        }

        // [sa] AIMSTART (GitHub #45): the way in. The first update of a new aim camera (53 on foot, 55 the drive-by: the reset byte
        // cam +0x0A set) starts it at CJ's / the vehicle's heading (CCam::Process_AimWeapon 0x205280..0x2053C8: alpha = ped +0x598
        // - pi/2, beta from a table), whatever the mouse view was. camHook writes the mouse's angles before the update and turns the
        // result onto them after it, but rotateView left a view more than ~37 degrees off as the game made it (a cut it did not
        // see), so with the view to the side of CJ (walking or running one way, looking another) that one frame was drawn from
        // behind him, and the next one from the mouse's view again: a flash of a wrong picture. Now that first update is turned
        // whole onto the mouse's view. SA_AIM_START_HOLD=0 / `aimstart 0`: the old flash.
        std::atomic<bool> g_aimStartHold{sa_env::defaultOn("SA_AIM_START_HOLD")};
        std::atomic<int> g_aimStartTurned{0}; // first aim-camera updates turned more than ~37 degrees (`aimstart`)
        std::atomic<int> g_aimStartLast{0};   // the last one's angle, degrees (`aimstart`)
        bool aimCameraMode(int16_t m) { return m == 53 || m == kModeAimFromCar; }
        // the angle (degrees) between the camera's Front and the view (alpha, beta), -1 when Front cannot be read
        float viewOffDegrees(uint32_t cam, float alpha, float beta)
        {
            float f[3];
            for (int i = 0; i < 3; ++i)
                if (!rdf(cam + kCamFront + 4 * i, f[i]))
                    return -1.0f;
            const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            if (fl < 1e-4f)
                return -1.0f;
            const float w[3] = {-std::cos(alpha) * std::cos(beta), -std::sin(alpha) * std::cos(beta), std::sin(beta)};
            const float c = (f[0] * w[0] + f[1] * w[1] + f[2] * w[2]) / fl;
            return std::acos(std::clamp(c, -1.0f, 1.0f)) * 57.2957795f;
        }

        // The free aim out of a vehicle is let go: the game glides from the aim's camera to the one behind the vehicle for more than a second,
        // in a straight line from a place that stays where it was in the world. At speed the vehicle drives away from it: the view went far
        // back and came in again; and from in front of the vehicle the line goes right through it. The start travels with the vehicle, and
        // round it to the side where the new camera is.
        void carryAimGlide(uint32_t cam)
        {
            static bool gliding = false, aimed = false;
            static int16_t last = 0;
            static uint32_t of = 0;
            static float was[3] = {}, off[4][3] = {}, wrote[4][3] = {}, way = 0.0f; // the four points as seen from the vehicle; as last put here; how far round, radians
            int16_t mode = 0;
            std::memcpy(&mode, g_ram + cam + kCamMode, 2);
            uint32_t ped = 0, veh = 0, mat = 0, began = 0, takes = 0, now = 0;
            float at[3] = {}, eye[2] = {};
            veh = remoteVehicle();
            const bool in = (veh || (rd32(kPlayersPed, ped) && inRam(ped, 0x800) && rd32(ped + kPedVehicle, veh) && inRam(veh, 0x100))) && rd32(veh + 0x14u, mat) && inRam(mat, 0x40) &&
                            rdf(mat + 0x30u, at[0]) && rdf(mat + 0x34u, at[1]) && rdf(mat + 0x38u, at[2]);
            if (last == kModeAimFromCar && mode != last)
            {
                gliding = in && veh == of && vehicleCamMode(mode);
                aimed = false, way = 0.0f;
                std::memset(wrote, 0, sizeof wrote);
            }
            else if (!in || !vehicleCamMode(mode))
                gliding = false;
            if (gliding && rd32(addr::kCamGlideBegan, began) && rd32(addr::kCamGlideMs, takes) && rd32(addr::kTimerMs, now))
            {
                const float step = std::hypot(at[0] - was[0], at[1] - was[1], at[2] - was[2]);
                if (now - began > takes || step > 20.0f) // over, or put somewhere else
                    gliding = false;
                else
                {
                    if (wrote[0][0] != 0.0f && rdf(cam + 0x19Cu, eye[0]) && rdf(cam + 0x1A0u, eye[1])) // the new camera, once it has been worked out
                    {
                        const float round = wrapPi(std::atan2(eye[1] - at[1], eye[0] - at[0]) - std::atan2(off[0][1], off[0][0]));
                        way = aimed ? way + wrapPi(round - way) : round; // always the same way round
                        aimed = true;
                    }
                    const float a = way * std::min(1.0f, 1.6f * static_cast<float>(now - began) / static_cast<float>(std::max(takes, 1u)));
                    for (uint32_t p = 0; p < 4; ++p)
                    {
                        float is[3] = {};
                        for (uint32_t k = 0; k < 3; ++k)
                            rdf(addr::kCamGlideFrom[p] + 4u * k, is[k]);
                        if (std::memcmp(is, wrote[p], sizeof is) != 0) // the game has just set it, some update after the switch
                            for (uint32_t k = 0; k < 3; ++k)
                                off[p][k] = is[k] - was[k];
                        const float to[3] = {at[0] + off[p][0] * std::cos(a) - off[p][1] * std::sin(a), at[1] + off[p][0] * std::sin(a) + off[p][1] * std::cos(a), at[2] + off[p][2]};
                        for (uint32_t k = 0; k < 3; ++k)
                            wrf(addr::kCamGlideFrom[p] + 4u * k, wrote[p][k] = to[k]);
                    }
                }
            }
            last = mode, of = in ? veh : 0;
            std::copy(at, at + 3, was);
        }

        // [sa] AIMEASE: the camera's place over the cut into and out of the aim on foot. With CJ's front more than ~30 degrees off the view
        // the game does not glide between its follow camera (4) and its aim camera (53), it cuts (CamControl, see AIMRELEASE): the mouse
        // kept the heading, but the camera stood 0.8 m nearer from one frame to the next and another centimetre off in the one after; with a
        // rifle the field of view fell from 70 to 50 degrees in that frame, and two updates later, CJ turned round, his shoulder's 0.24 m
        // came on top. What the cut moves (seen from CJ, along the view) is now kept for the first update and let go over
        // kAimEaseMs; Front and the angles are not touched, so the aim follows the mouse as before. The game gets its own Source and
        // FOV back before its next update. Mouse / touch only. SA_AIM_EASE=0 / `aimease 0`: the cut.
        std::atomic<bool> g_aimEaseOn{sa_env::defaultOn("SA_AIM_EASE")};
        std::atomic<int> g_aimEaseCount{0}, g_aimEaseLast{0}; // diagnostics: cuts eased, the last one's size (millimetres)
        constexpr float kAimEaseMs = 250.0f;
        struct AimEase
        {
            uint32_t cam = 0;                      // where Source and FOV are ours (0: nothing written)
            float game[4] = {}, ours[4] = {};      // Source and FOV: the game's and what was shown instead
            float off[4] = {}, seen[4] = {};       // ahead / right / up of CJ and FOV: what is still added; the last picture's
            float ms = 0.0f;                       // since the cut
            int step = 0;                          // 0: none, 1: the cut's own update, 2 ..: the ones after it
            int64_t last = 0;                      // the last update (ns), 0: nothing seen yet
        } g_ease;
        // before the game's update: its own camera again
        void aimEaseUndo()
        {
            for (uint32_t i = 0; g_ease.cam && i < 4; ++i)
            {
                const uint32_t at = g_ease.cam + (i < 3 ? kCamSource + 4 * i : kCamFov);
                float is = 0.0f;
                if (rdf(at, is) && is == g_ease.ours[i])
                    wrf(at, g_ease.game[i]);
            }
            g_ease.cam = 0;
        }
        // after it and the view turn; cut: this update is the first of the aim / follow camera after the other one; ours: the mouse has it
        void aimEase(uint32_t cam, bool cut, bool ours)
        {
            AimEase &e = g_ease;
            uint32_t ped = 0, mat = 0, began = 0, takes = 0, clock = 0;
            float f[3], at[3], now[4];
            bool ok = rd32(kPlayersPed, ped) && inRam(ped, 0x800) && rd32(ped + 0x14u, mat) && inRam(mat, 0x40) && rdf(cam + kCamFov, now[3]);
            for (uint32_t i = 0; ok && i < 3; ++i)
                ok = rdf(cam + kCamFront + 4 * i, f[i]) && rdf(cam + kCamSource + 4 * i, now[i]) && rdf(mat + 0x30u + 4 * i, at[i]);
            const float h = ok ? std::hypot(f[0], f[1]) : 0.0f;
            if (h < 0.1f)
            {
                e.step = 0;
                e.last = 0;
                return;
            }
            const float right[3] = {f[1] / h, -f[0] / h, 0.0f}, up[3] = {-f[0] * f[2] / h, -f[1] * f[2] / h, h};
            const float d[3] = {now[0] - at[0], now[1] - at[1], now[2] - at[2]};
            const auto along = [&d](const float *v) { return d[0] * v[0] + d[1] * v[1] + d[2] * v[2]; };
            float view[4] = {along(f), along(right), along(up), now[3]};
            const int64_t t = sa_clock::nowNs();
            const float dt = std::clamp(static_cast<float>(t - e.last) * 1e-6f, 0.0f, 50.0f);
            const bool gliding = rd32(addr::kCamGlideBegan, began) && rd32(addr::kCamGlideMs, takes) && rd32(addr::kTimerMs, clock) && clock - began < takes;
            if (!ours || gliding || !g_aimEaseOn.load(std::memory_order_relaxed))
                e.step = 0;
            else if (cut && e.last && t - e.last < 200000000)
            {
                e.step = 1;
                e.ms = 0.0f;
            }
            else if (e.step)
            {
                e.step = std::min(e.step + 1, 4);
                e.ms += dt;
            }
            if (e.step >= 1 && e.step <= 3) // the second and third update still settle the new camera: measured again
            {
                for (int i = 0; i < 4; ++i)
                    e.off[i] = e.seen[i] - view[i];
                const float size = std::hypot(e.off[0], e.off[1], e.off[2]);
                if (size > 4.0f) // not this camera's step: he was put somewhere else
                    e.step = 0;
                else if (e.step == 1)
                {
                    g_aimEaseCount.fetch_add(1, std::memory_order_relaxed);
                    g_aimEaseLast.store(static_cast<int>(std::lround(size * 1000.0f)), std::memory_order_relaxed);
                }
            }
            if (e.ms >= kAimEaseMs)
                e.step = 0;
            if (e.step)
            {
                const float s = e.ms / kAimEaseMs, left = 1.0f - s * s * (3.0f - 2.0f * s);
                float o[4];
                for (int i = 0; i < 4; ++i)
                    view[i] += o[i] = e.off[i] * left;
                e.cam = cam;
                for (uint32_t i = 0; i < 4; ++i)
                {
                    e.game[i] = now[i];
                    e.ours[i] = i < 3 ? now[i] + o[0] * f[i] + o[1] * right[i] + o[2] * up[i] : view[3];
                    wrf(cam + (i < 3 ? kCamSource + 4 * i : kCamFov), e.ours[i]);
                }
            }
            std::copy(view, view + 4, e.seen);
            e.last = t;
        }

        // [sa] CARAIM3: the drive-by aim keeps the vehicle's camera. Its own camera (mode 55) stands elsewhere, nearer or farther and higher
        // than the one behind the vehicle (18), does not follow the speed, and the game glides from one to the other for 1.35 s
        // (CCamera::StartTransition 0x220A90), in and out again: a zoom at the start and the end of every aim. Now the game goes on
        // in mode 55 (the crosshair, where the shots go, the task), but while its camera is updated the CCam is the vehicle camera's: the
        // state that camera had before the switch is put back, with its mode and the vehicle as what it follows, and the same on the way
        // out; the glide is ended. So the distance, the height, the field of view with the speed and what keeps it out of walls are
        // that camera's all the way. The mouse turns it as before the aim, only further up: past the orbit's limit the view tilts (up).
        // Mouse / touch only; a pad's aim and a passenger's keep mode 55's camera. SA_CARAIM_KEEP=0 / `caraim keep 0`: the zoom.
        std::atomic<bool> g_carKeepOn{sa_env::defaultOn("SA_CARAIM_KEEP")};
        std::atomic<int> g_carKept{0}; // diagnostics: aims that ran on the vehicle's camera
        constexpr uint32_t kCamEntity = 0x21Cu; // CCam: what it follows (CEntity *, a registered reference: put back as it was)
        static_assert(sizeof(CarKeep::cam) == kCamStride);
        constexpr float kCarPitchTop = 0.24f, kAimPitchTop = 1.2f;
        uint32_t carKeepVehicle() // the vehicle the player drives, 0: none
        {
            uint32_t ped = 0, veh = 0, drv = 0;
            return rd32(kPlayersPed, ped) && inRam(ped, 0x800) && rd32(ped + kPedVehicle, veh) && inRam(veh, 0x800) && rd32(veh + 0x468u, drv) && drv == ped ? veh : 0u;
        }
        // before the active camera's update; dropped after it: the CCam is mode 55's again for the rest of the game
        struct CarKeepSwap
        {
            uint32_t cam = 0, entity = 0; // cam: the vehicle's camera runs in mode 55's place
            int16_t look[2] = {};
            bool first = false;
            explicit CarKeepSwap(uint32_t active) // the active CCam, 0: this update is another one's
            {
                if (!active)
                    return;
                CarKeep &k = g_keep;
                if (k.tilted == active) // the camera's own view again
                    for (uint32_t i = 0; i < 6; ++i)
                        wrf(active + (i < 3 ? kCamFront + 4 * i : kCamUp + 4 * (i - 3)), k.level[i]);
                k.tilted = 0;
                int16_t m = 0;
                std::memcpy(&m, g_ram + active + kCamMode, 2);
                const bool fresh = k.ns && sa_clock::nowNs() - k.ns < 500000000 && k.veh && k.veh == carKeepVehicle();
                if (m == kModeAimFromCar)
                {
                    if (!k.on && fresh && k.pointer && g_carKeepOn.load(std::memory_order_relaxed) && g_carAimCarry.load(std::memory_order_relaxed) &&
                        driveByMouseOn() && vehiclePitchOn() && camExactOn() && g_camAtomic.load(std::memory_order_relaxed))
                    {
                        k.on = first = true;
                        g_carKept.fetch_add(1, std::memory_order_relaxed);
                        restore(active);
                    }
                    else if (k.on && !fresh)
                        k.on = false;
                    if (!k.on || !rd32(active + kCamEntity, entity))
                        return;
                    cam = active;
                    wr32(cam + kCamEntity, k.veh);
                    std::memset(g_ram + kTheCamera + addr::kCamSetBehind, 0, 2);
                    std::memcpy(g_ram + cam + kCamMode, &k.mode, 2);
                    // L2 / R2 turn the vehicle's camera to the side; the aim has no such look
                    std::memcpy(&look[0], g_ram + kPad0 + kPadL2, 2);
                    std::memcpy(&look[1], g_ram + kPad0 + kPadR2, 2);
                    std::memset(g_ram + kPad0 + kPadL2, 0, 2);
                    std::memset(g_ram + kPad0 + kPadR2, 0, 2);
                }
                else if (k.on)
                {
                    k.on = false;
                    if (m == k.mode && fresh) // let go: the vehicle's camera goes on where it is
                    {
                        restore(active);
                        if (g_carAimReturn.load(std::memory_order_relaxed))
                            g_dl.live = 3;
                        else
                            g_dl.live = 0, g_dl.lastMove = {};
                    }
                }
                if (!vehicleCamMode(m) && m != kModeAimFromCar)
                    k.up = 0.0f;
            }
            // the CCam as the vehicle's camera left it (what it follows and its mode stay), and no glide to it
            static void restore(uint32_t cam)
            {
                uint32_t entity = 0, takes = 0, now = 0;
                uint8_t mode[2];
                rd32(cam + kCamEntity, entity);
                std::memcpy(mode, g_ram + cam + kCamMode, 2);
                std::memcpy(g_ram + cam, g_keep.cam, kCamStride);
                std::memcpy(g_ram + cam + kCamMode, mode, 2);
                wr32(cam + kCamEntity, entity);
                std::memset(g_ram + kTheCamera + addr::kCamSetBehind, 0, 2); // and it does not start over behind the vehicle
                if (rd32(addr::kCamGlideMs, takes) && rd32(addr::kTimerMs, now))
                    wr32(addr::kCamGlideBegan, now - takes - 1u); // over: the game ends it itself
            }
            ~CarKeepSwap()
            {
                if (!cam)
                    return;
                wr32(cam + kCamEntity, entity);
                std::memcpy(g_ram + cam + kCamMode, &kModeAimFromCar, 2);
                std::memcpy(g_ram + kPad0 + kPadL2, &look[0], 2);
                std::memcpy(g_ram + kPad0 + kPadR2, &look[1], 2);
            }
            CarKeepSwap(const CarKeepSwap &) = delete;
            CarKeepSwap &operator=(const CarKeepSwap &) = delete;
        };
        // after the vehicle camera's update and the view turn: its state is kept, then the view tilts up by what the mouse asks for past
        // that camera's limit (let go of the aim: back down within a moment)
        void carKeepAfter(uint32_t cam, bool aiming)
        {
            CarKeep &k = g_keep;
            int16_t m = 0;
            std::memcpy(&m, g_ram + cam + kCamMode, 2);
            if (!vehicleCamMode(m))
                return;
            const int64_t now = sa_clock::nowNs();
            if (!aiming && k.up > 0.0f)
                k.up = k.up < 0.002f ? 0.0f : k.up * std::exp(-std::clamp(static_cast<float>(now - k.ns) * 1e-6f, 0.0f, 100.0f) / 80.0f);
            std::memcpy(k.cam, g_ram + cam, kCamStride);
            k.mode = m;
            k.ns = now;
            rd32(cam + kCamEntity, k.veh);
            float a = 0.0f, b = 0.0f;
            if (k.up <= 0.0f || !viewAngles(cam, a, b))
                return;
            for (uint32_t i = 0; i < 6; ++i)
                rdf(cam + (i < 3 ? kCamFront + 4 * i : kCamUp + 4 * (i - 3)), k.level[i]);
            b = std::min(b + k.up, 1.35f);
            const float f[3] = {-std::cos(a) * std::cos(b), -std::sin(a) * std::cos(b), std::sin(b)};
            for (uint32_t i = 0; i < 3; ++i)
                wrf(cam + kCamFront + 4 * i, f[i]);
            levelUp(cam);
            k.tilted = cam;
        }

        PS2_GUEST_CC void camHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t cam = getRegU32(ctx, 4);
            static const bool log = sa_env::isSet("SA_CTRL_LOG");
            if (log && sa_env::isSet("SA_CTRL_LOCKLOG"))
                std::fprintf(stderr, "[lock] cam-pre %08x\n", lockNow());
            const uint8_t active = g_ram ? g_ram[kTheCamera + 0x59u] : 0xFF;
            const bool isActive = active <= 2 && cam == kTheCamera + kCamArray + kCamStride * active;
            aimEaseUndo(); // [sa] AIMEASE
            const CarKeepSwap keepSwap(isActive ? cam : 0u); // [sa] CARAIM3
            if (isActive)
                carryAimGlide(cam);
            bool mine = g_dl.live > 0 && isActive;
            if (keepSwap.cam) // [sa] CARAIM3: the aim holds the view; it starts from what is on screen
            {
                float a = 0.0f, b = 0.0f;
                if ((!mine || !g_dl.valid || !g_dl.veh || (keepSwap.first && viewOffDegrees(cam, g_dl.outAlpha, g_dl.outBeta) > 20.0f)) && viewAngles(cam, a, b) &&
                    rdf(cam + kCamAlpha, g_dl.outAlpha) && rdf(cam + kCamBeta, g_dl.outBeta))
                {
                    g_dl.alpha = a;
                    g_dl.beta = std::min(b, kCarPitchTop);
                    g_dl.bias = g_dl.biasA = 0.0f;
                    g_dl.valid = true;
                    g_dl.mode = g_keep.mode;
                }
                mine = g_dl.veh = true;
                g_dl.lastMove = std::chrono::steady_clock::now();
            }
            // [sa] FOOTBEHIND: on foot R3 looks behind CJ, also while the mouse, a finger or the steady camera holds the view: the game has the
            // camera as long as the button is down, and the held view comes back when it is let go. SA_FOOT_BEHIND=0: the held view stays
            static const bool footBehind = sa_env::defaultOn("SA_FOOT_BEHIND");
            bool behind = false;
            if (isActive && footBehind)
            {
                static bool wasBehind = false;
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                behind = m == kModeFollowPed && padWord(kPadR3) != 0;
                if (behind)
                {
                    mine = g_ho.on = false;
                    g_dl.px = g_dl.py = 0.0f;
                }
                else if (wasBehind && g_dl.valid && m == g_dl.mode)
                {
                    rdf(cam + kCamAlpha, g_dl.outAlpha); // the game's angles of the look are not a new camera to follow
                    rdf(cam + kCamBeta, g_dl.outBeta);
                }
                wasBehind = behind;
            }
            // [sa] STEADYCAM: holds the follow camera when neither mouse nor touch does
            bool steady = false, synth = false, freeA = false, freeB = false;
            if (isActive && steadyCameraOn() && !controlsDisabledByGame() && !gtasa::trainer::freecamActive() && !gtasa::tuning::inputActive())
            {
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                steady = followCamMode(m);
                if (steady)
                {
                    g_ho.on = false;
                    static bool lookedAway = false;
                    // (in an aircraft L2 / R2 are the rudder, not a look button)
                    if (vehicleCamMode(m) && (padWord(kPadL2) || padWord(kPadR2)) && readContext() != Context::Aircraft)
                    {
                        mine = false;
                        lookedAway = true;
                    }
                    else if (lookedAway && g_dl.valid && m == g_dl.mode)
                    {
                        // let go: back to the held view (the game's own angles of the side view are not a new camera)
                        rdf(cam + kCamAlpha, g_dl.outAlpha);
                        rdf(cam + kCamBeta, g_dl.outBeta);
                        lookedAway = false;
                    }
                    if (!lookedAway && !mine && !behind)
                    {
                        mine = synth = true;
                        g_dl.veh = vehicleCamMode(m);
                        g_dl.px = g_dl.py = 0.0f;
                        static int64_t settleUntil = 0;
                        const int64_t now = sa_clock::nowNs();
                        float a = 0.0f;
                        if (!g_dl.valid || m != g_dl.mode || !rdf(cam + kCamAlpha, a) || std::fabs(wrapPi(a - g_dl.outAlpha)) > 0.35f)
                            settleUntil = now + static_cast<int64_t>(kSteadySettleMs) * 1000000;
                        const bool settling = now < settleUntil;
                        freeA = settling || padWord(kPadRightStickX) != 0;
                        freeB = settling || padWord(kPadRightStickY) != 0;
                    }
                }
            }
            // [sa] AIMRELEASE: this update is the first of the follow camera after the aim camera
            bool aimReleased = false, aimCut = false;
            if (isActive)
            {
                static int16_t lastMode = 0;
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                aimReleased = m == kModeFollowPed && lastMode == 53;
                aimCut = (aimReleased || (m == 53 && lastMode == kModeFollowPed)) && g_ram[cam + kCamResetStatics] != 0; // [sa] AIMEASE
                lastMode = m;
            }
            // [sa] AIMSTART: this update is a new aim camera's first (the reset byte is set before it; the update clears it)
            bool aimStart = false;
            if (isActive && g_aimStartHold.load(std::memory_order_relaxed))
            {
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                aimStart = aimCameraMode(m) && g_ram[cam + kCamResetStatics] != 0;
            }
            // [sa] AIMEASE: the mouse rests and the game has the follow camera (CAMCENTRE) as the aim starts: it starts from the view on
            // screen, as it does while the mouse holds the camera (the whole view swung to CJ's front in one update)
            if (aimStart && aimCut && !mine && g_dl.centred > 0 && g_aimEaseOn.load(std::memory_order_relaxed) && viewAngles(cam, g_dl.alpha, g_dl.beta) &&
                rdf(cam + kCamAlpha, g_dl.outAlpha) && rdf(cam + kCamBeta, g_dl.outBeta))
            {
                g_dl.valid = mine = true;
                g_dl.mode = 53;
                g_dl.veh = false;
                g_dl.live = 1;
                g_dl.bias = g_dl.biasA = 0.0f;
                g_dl.lastMove = std::chrono::steady_clock::now();
            }
            if (g_dl.centred > 0 && isActive)
                --g_dl.centred;
            float handT = 0.0f; // > 0: the game's view is still turned this part of the way to where the mouse left it
            if (g_ho.on && !mine && camExactOn() && isActive)
            {
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                const auto ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - g_ho.start).count();
                handT = (m == g_ho.mode && cam == g_ho.cam) ? 1.0f - ms / static_cast<float>(kHandOverMs) : 0.0f;
                if (handT <= 0.0f)
                {
                    handT = 0.0f;
                    g_ho.on = false;
                }
            }
            int16_t mode = 0;
            bool drive = false;
            if (mine)
            {
                std::memcpy(&mode, g_ram + cam + kCamMode, 2);
                // [sa] AIMSTART: the drive-by camera is an aim camera, whatever the pad poll that ran before this update still says
                // (its first update comes while the poll has seen the vehicle camera only: it was drawn at the vehicle's heading)
                if (mode == kModeAimFromCar)
                    g_dl.veh = false;
                float a, b;
                // [sa] controls.auto_lock: the game's lock-on holds the aim camera on its target, as with a pad (the stick / drag
                // does not move it until the aim button is let go or the target is lost)
                const bool lockedByGame = !g_dl.veh && mode == 53 && !g_clearLock.load(std::memory_order_relaxed) && lockNow() != 0;
                drive = !lockedByGame && (g_dl.veh ? vehicleCamMode(mode) : (mode == 4 || mode == 53 || (mode == kModeAimFromCar && driveByMouseOn()) ||
                                                                (firstPersonAimMode(mode) && fpAimMouseOn()))) &&
                        rdf(cam + kCamAlpha, a) && rdf(cam + kCamBeta, b);
                if (!drive)
                {
                    g_dl.valid = false;
                    if (mode != kModeAimFromCar) // a passenger's aim camera stays for some frames after the button
                        g_carRetPending = false; // [sa] CARAIM2: only the first vehicle-camera update after the aim takes it
                    g_dl.px = g_dl.py = 0.0f; // [sa] counts that no camera took are dropped, not kept for the next mode that takes the mouse
                    smoothDrop();
                }
                else
                {
                    // the game moved the camera by itself (a cut, a new mode): follow it instead of fighting
                    if (!g_dl.valid || mode != g_dl.mode || std::fabs(wrapPi(a - g_dl.outAlpha)) > 0.35f || std::fabs(b - g_dl.outBeta) > 0.35f)
                    {
                        g_dl.alpha = a;
                        g_dl.beta = b;
                        // [sa] CARAIM: a new drive-by aim camera starts at the vehicle camera's heading (once per entry)
                        if (mode == kModeAimFromCar && (mode != g_dl.mode || !g_dl.valid) && g_carLook.ns &&
                            g_carAimCarry.load(std::memory_order_relaxed) && sa_clock::nowNs() - g_carLook.ns < kCarAimCarryMs * 1000000)
                        {
                            g_dl.alpha = wrapPi(g_carLook.heading - 3.14159265f); // front = (cos(alpha + pi), sin(alpha + pi))
                            g_carAimCarried.fetch_add(1, std::memory_order_relaxed);
                            g_carAimLast.store(static_cast<int>(std::lround(g_carLook.heading * 1000.0f)), std::memory_order_relaxed);
                        }
                        if (mode == kModeAimFromCar)
                            g_carLook.ns = 0;
                        // [sa] CARAIM2: the vehicle camera after the drive-by aim starts at the aim's heading (once per exit)
                        if (g_dl.veh && g_carRetPending)
                        {
                            g_carRetPending = false;
                            g_dl.alpha = wrapPi(g_carRetHeading - 3.14159265f);
                            g_carAimReturned.fetch_add(1, std::memory_order_relaxed);
                            g_carAimRetLast.store(static_cast<int>(std::lround(g_carRetHeading * 1000.0f)), std::memory_order_relaxed);
                        }
                        if (steady) // [sa] STEADYCAM: take over what is on screen, not the angles the game is heading for
                            viewAngles(cam, g_dl.alpha, g_dl.beta);
                        g_dl.bias = 0.0f;
                        g_dl.biasA = 0.0f;
                        smoothDrop();
                    }
                    g_dl.valid = true;
                    {
                        const float rawX = g_dl.px;
                        smoothCounts(g_dl.px, g_dl.py, g_dl.px != 0.0f || g_dl.py != 0.0f); // [sa] CAMFEEL (SA_MOUSE_SMOOTH)
                        static const bool feelLog = sa_env::isSet("SA_CAMFEEL_LOG");
                        if (feelLog)
                            std::fprintf(stderr, "[camfeel] in ns=%lld raw=%.3f used=%.4f q=%.4f alpha=%.6f smooth=%d\n",
                                         static_cast<long long>(sa_clock::nowNs()), rawX, g_dl.px, g_ms.qx, g_dl.alpha, g_smoothOn.load());
                    }
                    g_dl.mode = mode;
                    const int sens = std::clamp(settings::value("controls.mouse_sens"), 1, 20);
                    float k = 0.0005f * static_cast<float>(sens); // radians per mouse count (default 0.0025)
                    if (firstPersonAimMode(mode)) // zoomed in (sniper scope), the same mouse movement turns less: as on the PC
                    {
                        float fov = 70.0f;
                        if (rdf(cam + kCamFov, fov) && fov > 1.0f && fov < 200.0f)
                            k *= std::clamp(fov / 70.0f, 0.05f, 1.0f);
                    }
                    const float inv = settings::value("controls.mouse_invert_y") != 0 ? -1.0f : 1.0f;
                    // camera alpha: the heading of the camera is alpha + pi (front = (cos, sin)), mouse right turns it clockwise
                    g_dl.alpha = wrapPi(g_dl.alpha - g_dl.px * k);
                    // beta > 0 looks up (front.z = beta): mouse up (negative dy) looks up. In a vehicle (mode 18) beta is the orbit
                    // pitch around the vehicle: the right stick drives it through +0xB0 between -1.55 (straight down from above) and
                    // +0.24 (low behind the car), the game's own limits (measured); the mouse stays a little inside them.
                    if (!vehiclePitchOn())
                        g_dl.py = 0.0f;
                    const bool aimCam = mode == 53 || mode == kModeAimFromCar || firstPersonAimMode(mode);
                    const float bLo = g_dl.veh ? -1.4f : (aimCam ? -1.2f : -1.3f), bHi = g_dl.veh ? kCarPitchTop : (aimCam ? 1.2f : 0.43f);
                    if (keepSwap.cam) // [sa] CARAIM3: up past the orbit's limit, the view tilts
                    {
                        const float want = g_dl.beta + g_keep.up - g_dl.py * k * inv;
                        g_keep.up = std::clamp(want - bHi, 0.0f, kAimPitchTop - bHi);
                        g_dl.beta = std::clamp(want, bLo, bHi);
                    }
                    else
                        g_dl.beta = std::clamp(g_dl.beta - g_dl.py * k * inv, bLo, bHi);
                    g_dl.px = g_dl.py = 0.0f;
                    g_dl.wa = g_dl.veh ? wrapPi(g_dl.alpha + g_dl.biasA) : g_dl.alpha;
                    if (!freeA)
                        wrf(cam + kCamAlpha, g_dl.wa);
                    if (freeB) // [sa] STEADYCAM: this axis is the game's in this update
                        g_dl.wb = b;
                    else if (!g_dl.veh)
                    {
                        g_dl.wb = std::clamp(g_dl.beta + g_dl.bias, -1.35f, aimCam ? 1.3f : 0.43f);
                        wrf(cam + kCamBeta, g_dl.wb);
                    }
                    else if (vehiclePitchOn())
                    {
                        // the rendered pitch comes from the camera's points on the string (+0x1D8 / +0x1E4), not from beta:
                        // turn them, and beta with them, so the game keeps the pitch (it only moves them by its own small step)
                        g_dl.wb = std::clamp(g_dl.beta + g_dl.bias, -1.55f, 0.2411f);
                        wrf(cam + kCamBeta, g_dl.wb);
                        stringPitch(cam, g_dl.wb, steady && !freeA ? &g_dl.wa : nullptr);
                    }
                    else
                        g_dl.wb = b; // the game's own pitch
                    if (!freeA)
                        wrf(cam + kCamAlphaSpeed, 0.0f); // no stick momentum on top of the mouse
                    if (!freeB)
                        wrf(cam + kCamBetaSpeed, 0.0f);
                    g_cdbg[0].store(mode, std::memory_order_relaxed);
                    g_cdbg[1].store(static_cast<int>(std::lround(g_dl.alpha * 1000.0f)), std::memory_order_relaxed);
                    g_cdbg[2].store(static_cast<int>(std::lround(g_dl.beta * 1000.0f)), std::memory_order_relaxed);
                }
            }
            aimwApply();
            wabsApply();
            if (g_clearLock.load(std::memory_order_relaxed))
                clearLockOn(); // before the camera / aim state of this frame reads it
            {
                // resumed on every way out (a dispatcher transfer is an exception: the deferral must not outlive it)
                struct Defer
                {
                    EeScheduler *s;
                    ~Defer()
                    {
                        if (s)
                            s->resumeCheckpoints();
                    }
                } defer{g_camAtomic.load(std::memory_order_relaxed) ? &runtime->eeScheduler() : nullptr};
                if (defer.s)
                    defer.s->deferCheckpoints();
                // [sa] CAMFEEL: the collision step runs on the wanted view (colHook)
                struct Arm
                {
                    ~Arm() { g_colArmCam = 0; }
                } arm;
                g_colAimed = false;
                // [sa] AIMRELEASE: the flag is put back on every way out (as the deferral above)
                struct KeepAngles
                {
                    uint8_t *flag = nullptr, old = 0;
                    ~KeepAngles()
                    {
                        if (flag)
                            *flag = old;
                    }
                } keep;
                if (aimReleased && mine && drive && !freeA && !freeB && g_ram[cam + kCamResetStatics] && aimReleaseHoldOn())
                {
                    keep.flag = g_ram + kTheCamera + addr::kCamKeepAngles;
                    keep.old = std::exchange(*keep.flag, uint8_t{1});
                }
                if (mine && drive && !g_dl.veh && !attachedGunMode(mode) && camExactOn() && g_origCol && !freeA && !freeB)
                {
                    g_colW[0] = -std::cos(g_dl.wa) * std::cos(g_dl.wb);
                    g_colW[1] = -std::sin(g_dl.wa) * std::cos(g_dl.wb);
                    g_colW[2] = std::sin(g_dl.wb);
                    g_colArmCam = cam;
                }
                g_origCam(rdram, ctx, runtime);
            }
            g_camUpdates.fetch_add(1, std::memory_order_relaxed);
            if (mine)
                camFeelLog(cam, "game");
            if (g_checkpointUnwind)
            {
                g_camCut.fetch_add(1, std::memory_order_relaxed);
                if (mine)
                    g_camCutMine.fetch_add(1, std::memory_order_relaxed);
            }
            if (handT > 0.0f && !g_checkpointUnwind)
                rotateView(cam, g_ho.wa, g_ho.wb, handT * handT * (3.0f - 2.0f * handT)); // eased
            aimwApply();
            wabsApply();
            if (g_clearLock.load(std::memory_order_relaxed))
                clearLockOn(); // and again before the frame is drawn, so the lock-on marker never shows
            if (log && sa_env::isSet("SA_CTRL_LOCKLOG"))
                std::fprintf(stderr, "[lock] cam-post %08x\n", lockNow());
            g_camState.store((mine && drive ? 1 : 0) | (handT > 0.0f ? 2 : 0), std::memory_order_relaxed);
            if (steady)
                wrf(kTheCamera + kCamShakeForce, 0.0f); // [sa] STEADYCAM: CCamera::Process applies the shake after this
            if (mine)
            {
                if (g_dl.live > 0)
                    --g_dl.live;
                float a, b, fz = 0.0f, sz = 0.0f;
                if (drive && !g_checkpointUnwind && attachedGunMode(mode) && rdf(cam + kCamAlpha, a) && rdf(cam + kCamBeta, b))
                {
                    g_dl.alpha = g_dl.outAlpha = a; // what the game's limits left of it
                    g_dl.beta = g_dl.outBeta = b;
                    g_dl.bias = g_dl.biasA = 0.0f;
                }
                else if (drive && !g_checkpointUnwind && rdf(cam + kCamAlpha, a) && rdf(cam + kCamBeta, b) && camExactOn())
                {
                    // the game's result turned onto the wanted view; no feedback needed (bias / biasA stay 0)
                    float wb = g_dl.veh && !vehiclePitchOn() ? b : g_dl.wb;
                    float va = 0.0f, vb = 0.0f;
                    if ((freeA || freeB) && viewAngles(cam, va, vb)) // [sa] STEADYCAM: a free axis is where the game put the view
                    {
                        if (freeA)
                            g_dl.alpha = g_dl.wa = va;
                        if (freeB)
                            g_dl.beta = g_dl.wb = wb = vb;
                    }
                    // [sa] AIMSTART: a new aim camera's first update is turned whole (the game started it at CJ's heading)
                    const bool whole = aimStart && !g_dl.veh && !freeA && !freeB;
                    if (whole)
                    {
                        const float off = viewOffDegrees(cam, g_dl.wa, wb);
                        if (off > 36.8f)
                        {
                            g_aimStartTurned.fetch_add(1, std::memory_order_relaxed);
                            g_aimStartLast.store(static_cast<int>(std::lround(off)), std::memory_order_relaxed);
                        }
                        if (log)
                            std::fprintf(stderr, "[chook] aim start mode=%d game view %.1f deg off the mouse's: turned whole\n", mode, off);
                    }
                    rotateView(cam, g_dl.wa, wb, 1.0f, whole ? kTurnWhole : kTurnSmall);
                    wrf(cam + kCamAlpha, g_dl.wa);
                    wrf(cam + kCamBeta, wb);
                    g_dl.outAlpha = g_dl.wa;
                    g_dl.outBeta = wb;
                    g_dl.bias = g_dl.biasA = 0.0f;
                    g_exactCount.fetch_add(1, std::memory_order_relaxed);
                    // if this was the mouse's last update, the view goes back to the game gradually from here
                    g_ho = {!synth, mode, cam, g_dl.wa, wb, std::chrono::steady_clock::now()};
                    if (log)
                    {
                        rdf(cam + 0x198u, fz);
                        std::fprintf(stderr, "[chook] mode=%d wrote a=%.4f b=%.4f out a=%.4f b=%.4f front.z=%.4f exact\n", mode, g_dl.wa, wb, a, b, fz);
                    }
                }
                else if (drive && !g_checkpointUnwind && rdf(cam + kCamAlpha, a) && rdf(cam + kCamBeta, b))
                {
                    g_dl.outAlpha = a;
                    g_dl.outBeta = b;
                    if (g_dl.veh && !vehiclePitchOn())
                        g_dl.bias = 0.0f;
                    else if (sa_env::defaultOn("SA_PITCH_FEEDBACK"))
                        g_dl.bias = std::clamp(g_dl.bias + 0.8f * (g_dl.beta - b), -0.8f, 0.8f); // integral feedback on the game's own pitch pull
                    else
                        g_dl.bias = 0.0f;
                    if (g_dl.veh) // the game's re-centring while the mouse holds the view
                        g_dl.biasA = std::clamp(g_dl.biasA + 0.8f * wrapPi(g_dl.alpha - a), -1.0f, 1.0f);
                    if (log)
                    {
                        rdf(cam + 0x198u, fz);
                        rdf(cam + 0x148u + 8, sz);
                        std::fprintf(stderr, "[chook] mode=%d wrote a=%.4f b=%.4f out a=%.4f b=%.4f front.z=%.3f src.z=%.2f\n", mode, g_dl.alpha, g_dl.beta, a, b, fz, sz);
                    }
                }
            }
            if (steady && !g_checkpointUnwind)
                steadyView(cam);
            if (isActive) // [sa] AIMEASE
                aimEase(cam, aimCut, mine && drive && !g_dl.veh && !g_checkpointUnwind);
            if (isActive && !g_checkpointUnwind) // [sa] CARAIM3
                carKeepAfter(cam, keepSwap.cam != 0);
            // [sa] CARAIM: the heading the vehicle camera showed, for the drive-by aim camera that may follow
            if (active <= 2 && cam == kTheCamera + kCamArray + kCamStride * active && !g_checkpointUnwind)
            {
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                float h = 0.0f;
                if (vehicleCamMode(m) && camHeading(cam, h))
                    g_carLook = {sa_clock::nowNs(), h};
                else if (m == kModeAimFromCar && camHeading(cam, h)) // [sa] CARAIM2: and the heading the drive-by aim showed
                    g_aimLook = {sa_clock::nowNs(), h};
            }
        }

        // [sa] A3: aim held with a firearm: forget the ped the game locked on to, so the aim stays where the mouse points.
        // (Rifle / rocket launcher / sniper already aim freely; pistols, SMGs, shotguns, assault rifles, flamethrower
        // and minigun auto-lock.) Other weapons keep their native lock behaviour.
        bool firearmInHand(uint32_t ped)
        {
            if (!inRam(ped, 0x800))
                return false;
            const uint8_t slot = g_ram[ped + kPedWeaponSlot];
            uint32_t type = 0;
            if (slot > 12 || !rd32(ped + kPedWeapons + 0x1Cu * slot, type))
                return false;
            return (type >= 22 && type <= 34) || type == 37 || type == 38;
        }
        bool lockClearAllowed(uint32_t ped)
        {
            if (firearmInHand(ped))
                return true;
            static const bool unarmed = sa_env::defaultOn("SA_GANG_RECRUIT");
            if (!unarmed || !inRam(ped, 0x800))
                return false;
            const uint8_t slot = g_ram[ped + kPedWeaponSlot];
            uint32_t type = 0;
            return slot <= 12 && rd32(ped + kPedWeapons + 0x1Cu * slot, type) && type == 0;
        }
        void clearLockOn()
        {
            uint32_t ped = 0, target = 0;
            if (!rd32(kPlayersPed, ped) || !lockClearAllowed(ped))
                return;
            if (rd32(ped + kPedLockTarget, target) && gtasa::gang::ownsTarget(ped, target))
                return; // the group call can still be using this target after a scheduler yield
            // ClearCrossHair gives an indefinite native target marker 400 ms to expire. Without this,
            // clearing only the ped pointer leaves the native marker alive under our free aim indicator.
            uint32_t active = 0, until = 0, now = 0;
            if (rd32(addr::kTargetMarkActive, active) && (active & 0xFFu) &&
                rd32(addr::kTargetMarkUntil, until) && until == UINT32_MAX && rd32(addr::kTimerMs, now))
                wr32(addr::kTargetMarkUntil, now + 400u);
            if (rd32(ped + kPedLockTarget, target) && target)
            {
                wr32(ped + kPedLockTarget, 0);
                g_cdbg[3].fetch_add(1, std::memory_order_relaxed);
            }
        }

        // diagnostic (SA_STEER_LOG=1): one line per pad poll in a vehicle: host ms, age of the input snapshot, the stick the
        // game gets, the vehicle's steering input (+0x5C8, -1..1) and wheel angle (+0x49C, radians) as the game left them
        void steerLog(float lx)
        {
            static const bool on = sa_env::is1("SA_STEER_LOG");
            if (!on || !g_ram)
                return;
            uint32_t ped = 0, veh = 0;
            if (!rd32(kPlayersPed, ped) || !inRam(ped, 0x800) || !rd32(ped + kPedVehicle, veh) || !inRam(veh, 0x800))
                return;
            float in = 0.0f, ang = 0.0f;
            rdf(veh + 0x5C8u, in);
            rdf(veh + 0x49Cu, ang);
            const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            const int64_t snap = platform::inputSnapshotNs() / 1000;
            std::fprintf(stderr, "[steer] t=%.2f age=%.2f lx=%.2f in=%.3f ang=%.3f\n", now / 1000.0, snap > 0 ? (now - snap) / 1000.0 : -1.0, lx, in, ang);
        }

        // [sa] W-CTRL3: mouse drive-by. The PS2 game's own driver drive-by is the old fixed one: L2 / R2 look left / right and
        // Circle fires sideways from mode 18, no aiming. The aimed drive-by (CTaskSimpleGangDriveBy, vtable 0x65EC20, type
        // 0x3FE; camera MODE_AIMWEAPON_FROMCAR 55 with a crosshair) is only given to the driver by CTaskSimpleCarDrive::ProcessPed
        // (0x42F350) while the "full weapon aiming while driving" cheat byte (0x88D749, toggled by the cheat at 0x59F9A0) is set,
        // the SMG slot (ped +0x650 type, +0x65C ammo) is not empty and the vehicle allows drive-bys (0x17EDE0: not a helicopter,
        // plane, boat or train). The task then follows the camera all the way round: 0x411630 turns the camera's heading
        // relative to the vehicle into one of four arm animations (front / left / back / right, ids 0xE7..0xEE), and the
        // camera (mode 55, CCam::Process_AimWeapon) turns freely. So: while the aim button is held in a car / on a bike with
        // an SMG, the host sets that byte; the mouse turns the mode-55 camera directly (directLook, like aiming on foot) and
        // the fire button (Circle) shoots. On release the byte is cleared again and the task is ended (endDriveByTask; clearing
        // the byte alone leaves the task running). A cheat the player
        // entered (byte already set) is left alone. controls.mouse_driveby 0 (SA_MOUSE_DRIVEBY=0): the aim button is L1, as
        // before.
        using addr::kDriveByCheat; // byte: CCheat "full weapon aiming while driving"
        using addr::kDriveByVtbl;  // CTaskSimpleGangDriveBy vtable
        constexpr uint32_t kPedIntel = 0x4B4u;            // CPed: CPedIntelligence *; +4 = CTaskManager (5 primary + 6 secondary)
        constexpr uint32_t kVehDriver = 0x468u;           // CVehicle: driver ped
        bool g_dbSetFlag = false;                         // the byte is set by us (not by the cheat)
        std::atomic<int> g_dbState{0};                    // diagnostics: 0 off, 1 the byte held by us, 2 the cheat's own
        std::atomic<int> g_dbStarts{0}, g_dbEnds{0};
        bool driveByOptionOn() { return settings::value("controls.mouse_driveby") != 0; }
        // the player drives (not a passenger) and the SMG slot has a weapon with ammo: what the game's path asks for
        bool driveBySmgReady()
        {
            uint32_t ped = 0, veh = 0, drv = 0, type = 0, ammo = 0;
            return rd32(kPlayersPed, ped) && inRam(ped, 0x800) && rd32(ped + kPedVehicle, veh) && inRam(veh, 0x800) &&
                   rd32(veh + kVehDriver, drv) && drv == ped && rd32(ped + 0x650u, type) && type != 0 && rd32(ped + 0x65Cu, ammo) &&
                   static_cast<int32_t>(ammo) > 0;
        }
        // [sa] free drive-by with the equipped weapon: the pistols (slot 2: 9mm, silenced, Desert Eagle) and the SMGs (slot 4:
        // Micro SMG, MP5, Tec-9) are the one-handed weapons of the game's drive-by (the game's own gang drive-bys use them);
        // shotguns, rifles, heavy weapons and throwables are not. The game's gate only reads the SMG slot, so with a pistol
        // equipped and nothing in the SMG slot the slot holds a placeholder (a Micro SMG with one bullet) until the drive-by
        // task exists, then the slot is put back byte for byte (the task fires the equipped weapon, not the slot's).
        constexpr uint32_t kWeaponSize = 0x1Cu, kPedActiveSlot = 0x758u;
        constexpr uint32_t kSlotSmg = 0x650u;
        uint8_t g_dbSaved[kWeaponSize] = {};
        bool g_dbFake = false; // the SMG slot holds the placeholder
        std::atomic<int> g_dbFakes{0};
        uint32_t playerTask(uint32_t vtable) // the player's running task of this class, 0: none
        {
            uint32_t ped = 0, intel = 0;
            if (!rd32(kPlayersPed, ped) || !inRam(ped, 0x800) || !rd32(ped + kPedIntel, intel) || !inRam(intel, 0x40))
                return 0;
            for (int i = 0; i < 11; ++i)
            {
                uint32_t t = 0, vt = 0;
                if (rd32(intel + 4 + 4 * i, t) && inRam(t, 0x44) && rd32(t, vt) && vt == vtable)
                    return t;
            }
            return 0;
        }
        bool driveByTaskRunning() { return playerTask(kDriveByVtbl) != 0; }
        void driveByRestoreSlot()
        {
            uint32_t ped = 0;
            if (g_dbFake && rd32(kPlayersPed, ped) && inRam(ped, 0x800))
                std::memcpy(g_ram + ped + kSlotSmg, g_dbSaved, kWeaponSize);
            g_dbFake = false;
        }
        // 0 = no drive-by weapon equipped, 1 = the SMG slot's gate is met as is, 2 = needs the placeholder
        int driveByWeaponKind()
        {
            uint32_t ped = 0, veh = 0, drv = 0;
            if (!rd32(kPlayersPed, ped) || !inRam(ped, 0x800) || !rd32(ped + kPedVehicle, veh) || !inRam(veh, 0x800) ||
                !rd32(veh + kVehDriver, drv) || drv != ped)
                return 0;
            if (g_dbFake)
                return 2;
            const uint8_t slot = g_ram[ped + kPedActiveSlot];
            if (slot != 2 && slot != 4)
                return 0;
            uint32_t type = 0, ammo = 0;
            if (!rd32(ped + kPedWeapons + kWeaponSize * slot, type) || !rd32(ped + kPedWeapons + kWeaponSize * slot + 0xC, ammo) ||
                static_cast<int32_t>(ammo) <= 0)
                return 0;
            if (slot == 4)
                return type != 0 ? 1 : 0;
            if (type < 22 || type > 24)
                return 0;
            return driveBySmgReady() ? 1 : 2;
        }
        // [sa] The player's running drive-by task(s) are ended through their own abort (CTaskSimpleGangDriveBy::MakeAbortable,
        // urgent), on the game thread: it blends the arm animation out before it marks the task finished (+8). Setting that
        // byte alone left the animation on CJ at full weight: after the aim button was let go he stayed hanging out of the
        // window, or sitting outside it, until he changed seats. SA_DRIVEBY_ABORT=0: the byte alone.
        void endDriveByTask()
        {
            static const bool abortOn = sa_env::defaultOn("SA_DRIVEBY_ABORT");
            uint32_t ped = 0, intel = 0;
            if (!rd32(kPlayersPed, ped) || !inRam(ped, 0x800) || !rd32(ped + kPedIntel, intel) || !inRam(intel, 0x40))
                return;
            for (int i = 0; i < 11; ++i)
            {
                uint32_t t = 0, vt = 0;
                if (rd32(intel + 4 + 4 * i, t) && inRam(t, 0x44) && rd32(t, vt) && vt == kDriveByVtbl)
                {
                    const uint32_t slot = intel + 4 + 4 * i;
                    const bool queued = abortOn && trainer::postGuest([ped, slot, t](uint32_t, uint32_t, int stage) {
                        trainer::GuestStep s;
                        uint32_t now = 0, nowVt = 0;
                        // the same task still there, and the aim not taken up again meanwhile
                        if (stage == 0 && rd32(slot, now) && now == t && rd32(t, nowVt) && nowVt == kDriveByVtbl && !g_ram[kDriveByCheat])
                        {
                            s.done = false;
                            s.addr = addr::kFnDriveByMakeAbortable;
                            s.a[0] = t;
                            s.a[1] = ped;
                            s.a[2] = 1; // ABORT_PRIORITY_URGENT
                        }
                        return s;
                    });
                    if (!queued) // SA_TRAINER=0: no game-thread queue
                        g_ram[t + 8] = 1;
                    g_dbEnds.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        // called every pad poll; returns true while the aim button belongs to the drive-by (it is not L1 then)
        bool driveBy(bool want)
        {
            if (!g_ram || !inRam(kDriveByCheat, 1))
                return false;
            uint8_t &flag = g_ram[kDriveByCheat];
            if (g_dbFake && (!want || driveByTaskRunning()))
                driveByRestoreSlot();
            if (want)
            {
                if (!g_dbFake && !g_dbSetFlag && driveByWeaponKind() == 2)
                {
                    uint32_t ped = 0;
                    if (rd32(kPlayersPed, ped) && inRam(ped, 0x800) && !driveByTaskRunning())
                    {
                        std::memcpy(g_dbSaved, g_ram + ped + kSlotSmg, kWeaponSize);
                        const uint32_t ph[3] = {28u, 0u, 1u}; // type, state, clip
                        std::memcpy(g_ram + ped + kSlotSmg, ph, 12);
                        const uint32_t one = 1;
                        std::memcpy(g_ram + ped + kSlotSmg + 0xC, &one, 4);
                        g_dbFake = true;
                        g_dbFakes.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                if (!g_dbSetFlag && flag == 0)
                {
                    flag = 1;
                    g_dbSetFlag = true;
                    g_dbStarts.fetch_add(1, std::memory_order_relaxed);
                }
                g_dbState.store(g_dbSetFlag ? 1 : 2, std::memory_order_relaxed);
                return true;
            }
            driveByRestoreSlot();
            if (g_dbSetFlag)
            {
                flag = 0;
                g_dbSetFlag = false;
                endDriveByTask();
            }
            g_dbState.store(flag ? 2 : 0, std::memory_order_relaxed);
            return false;
        }

        // [sa] W-CTRL3: the mouse wheel changes the radio station in a vehicle (wheel up = D-pad up = next station, down =
        // previous; on foot the wheel stays weapon cycling). The platform plays each wheel notch as a 50 ms press + 50 ms
        // release; a smooth-scrolling mouse or a trackpad sends a notch for every small scroll event, so a step is taken at
        // most once per g_radioWheelMs (SA_RADIO_WHEEL_MS, default 180; edges inside it are dropped). controls.radio_wheel
        // 0 (SA_RADIO_WHEEL=0): the wheel does nothing in a vehicle (the old behaviour).
        std::atomic<int> g_radioWheelMs{sa_env::intClamped("SA_RADIO_WHEEL_MS", 180, 0, 2000)};
        std::atomic<int> g_radioSteps[2] = {}; // diagnostics: steps passed on (next, previous)
        struct RadioWheel
        {
            bool prev[2] = {false, false}, active[2] = {false, false};
            std::chrono::steady_clock::time_point last{};
        } g_rw;
        // [sa] weapons in a vehicle: the game ignores the weapon-cycle buttons (L2 / R2 are the look buttons there), so the weapon in hand
        // is the one it had at the wheel. With the aim button held the mouse wheel steps the drive-by weapon: the next / previous
        // slot of the pistol (2) and SMG (4) slots that holds a weapon with ammo (what PC drive-bys use); the wheel does not change
        // the radio then. SA_CAR_WEAPON_WHEEL=0: off (the old behaviour: the weapon is locked in).
        std::atomic<int> g_carWeaponSteps{0};
        bool carWeaponWheelOn()
        {
            static const bool env = sa_env::defaultOn("SA_CAR_WEAPON_WHEEL");
            return env;
        }
        void carWeaponStep(bool wheelUp, bool wheelDown)
        {
            static bool prev[2] = {false, false};
            static std::chrono::steady_clock::time_point last{};
            const bool in[2] = {wheelUp, wheelDown};
            const auto now = std::chrono::steady_clock::now();
            for (int d = 0; d < 2; ++d)
            {
                if (in[d] && !prev[d] && now - last >= std::chrono::milliseconds(150) && g_ram)
                {
                    uint32_t ped = 0;
                    if (rd32(kPlayersPed, ped) && inRam(ped, 0x800))
                    {
                        const int cur = g_ram[ped + kPedWeaponSlot];
                        const int order[2] = {2, 4};
                        for (int n = 1; n <= 2; ++n)
                        {
                            const int slot = order[((cur == 4 ? 1 : 0) + (d == 0 ? n : -n) % 2 + 2) % 2];
                            uint32_t type = 0, ammo = 0;
                            if (rd32(ped + kPedWeapons + 0x1Cu * slot, type) && type && rd32(ped + kPedWeapons + 0x1Cu * slot + 0xCu, ammo) &&
                                static_cast<int32_t>(ammo) > 0)
                            {
                                if (slot != cur)
                                {
                                    g_ram[ped + kPedWeaponSlot] = static_cast<uint8_t>(slot);
                                    g_carWeaponSteps.fetch_add(1, std::memory_order_relaxed);
                                    last = now;
                                }
                                break;
                            }
                        }
                    }
                }
                prev[d] = in[d];
            }
        }
        void radioWheel(bool inVehicle, bool wheelUp, bool wheelDown, bool &next, bool &prevStation)
        {
            const bool in[2] = {wheelUp, wheelDown};
            const bool on = inVehicle && settings::value("controls.radio_wheel") != 0;
            const auto now = std::chrono::steady_clock::now();
            for (int d = 0; d < 2; ++d)
            {
                if (!in[d])
                    g_rw.active[d] = false;
                else if (!g_rw.prev[d] && on && !g_rw.active[d] && !g_rw.active[1 - d] &&
                         now - g_rw.last >= std::chrono::milliseconds(g_radioWheelMs.load(std::memory_order_relaxed)))
                {
                    g_rw.active[d] = true; // held for this notch's press half (the game reads D-pad up / down on the edge)
                    g_rw.last = now;
                    g_radioSteps[d].fetch_add(1, std::memory_order_relaxed);
                }
                g_rw.prev[d] = in[d];
            }
            if (!on)
                g_rw.active[0] = g_rw.active[1] = false;
            next = g_rw.active[0];
            prevStation = g_rw.active[1];
        }

        // [sa] PADMAP: the pad's button remap (Settings > Controls > Gamepad > Button remap, controls.padmap_<button>): each PS2 button
        // can be pressed by another button of the player's pad, or by none. The 16 PS2 buttons in the order of platform::GamepadButton
        // (0..13) then L2 / R2 (the triggers); only the real pad is remapped (the touch controls keep their own meaning).
        // SA_PADMAP=0: off. A remap row at Default is the pad as it is.
        struct PadMapEntry { const char *key, *label; uint16_t mask; };
        constexpr PadMapEntry kPadMap[16] = {
            {"controls.padmap_cross", "Cross (A)", 0x4000u},     {"controls.padmap_circle", "Circle (B)", 0x2000u},
            {"controls.padmap_square", "Square (X)", 0x8000u},   {"controls.padmap_triangle", "Triangle (Y)", 0x1000u},
            {"controls.padmap_select", "Select (View)", 0x0001u}, {"controls.padmap_start", "Start (Menu)", 0x0008u},
            {"controls.padmap_l3", "L3 (left stick click)", 0x0002u}, {"controls.padmap_r3", "R3 (right stick click)", 0x0004u},
            {"controls.padmap_l1", "L1 (left bumper)", 0x0400u}, {"controls.padmap_r1", "R1 (right bumper)", 0x0800u},
            {"controls.padmap_up", "D-pad up", 0x0010u},         {"controls.padmap_down", "D-pad down", 0x0040u},
            {"controls.padmap_left", "D-pad left", 0x0080u},     {"controls.padmap_right", "D-pad right", 0x0020u},
            {"controls.padmap_l2", "L2 (left trigger)", 0x0100u}, {"controls.padmap_r2", "R2 (right trigger)", 0x0200u},
        };
        bool realPadSource(int i)
        {
            if (i < 14)
                return platform::realGamepadButton(static_cast<platform::GamepadButton>(i));
            return platform::realGamepadAxis(i == 14 ? platform::AXIS_LEFT_TRIGGER : platform::AXIS_RIGHT_TRIGGER) > 0.3f;
        }
        bool padMapOn()
        {
            static const bool on = sa_env::defaultOn("SA_PADMAP");
            return on;
        }
        // the report rebuilt from the touch controls' pad and the real pad through the remap (btns: active low)
        void applyPadMap(uint16_t &btns)
        {
            if (!padMapOn() || !(ps2control::physicalInputOn() || platform::testGamepadOn()) || !platform::gamepadConnected())
                return;
            int map[16];
            bool any = false;
            for (int i = 0; i < 16; ++i)
            {
                const int v = settings::value(kPadMap[i].key);
                map[i] = v <= 0 ? i : v - 1; // 0 Default, 1..16 a source, 17 nothing (16)
                any = any || v != 0;
            }
            if (!any)
                return;
            btns = 0xFFFFu;
            auto press = [&btns](bool down, uint16_t mask) {
                if (down)
                    btns &= ~mask;
            };
            const input::VirtualPad vp = input::virtualPad();
            for (int i = 0; i < 14; ++i)
                press(vp.on && (vp.buttons >> i & 1u) != 0, kPadMap[i].mask);
            press(vp.on && vp.axes[platform::AXIS_LEFT_TRIGGER] > 0.3f, kPadMap[14].mask);
            press(vp.on && vp.axes[platform::AXIS_RIGHT_TRIGGER] > 0.3f, kPadMap[15].mask);
            for (int i = 0; i < 16; ++i)
                press(map[i] < 16 && realPadSource(map[i]), kPadMap[i].mask);
        }

        // [sa] PADLAYOUT: controls.pad_layout Modern (sa_padlayout_core.h has the table). After the remap and the menus, so those keep their
        // buttons; before everything that reads the PS2 buttons (aiming, the gyroscope, the sprint click). Classic while a script holds the
        // controls: garages, shops and most minigames choose with Cross and name the PS2's buttons. A bicycle is pedalled with Cross.
        std::atomic<padlayout::Kind> g_padKind{padlayout::Kind::Classic}; // of the last pad poll
        padlayout::Kind padKind(Context ctx)
        {
            using padlayout::Kind;
            if (settings::value("controls.pad_layout") != 1 || controlsDisabledByGame() || gtasa::tuning::inputActive() || gtasa::trainer::freecamActive())
                return Kind::Classic;
            switch (ctx)
            {
            case Context::OnFoot:
            {
                if (playerTask(addr::kJetPackVtbl))
                    return Kind::Fly;
                uint32_t veh = 0, type = 0;
                const uint32_t in = playerTask(addr::net::kEnterAsDriverVtbl);
                const bool drives = in && rd32(in + addr::net::kEnterVehicle, veh) && inRam(veh, 0x700) && rd32(veh + kVehSubClass, type) && (type & 0xFFu) != 10u;
                return drives ? Kind::GettingIn : Kind::Foot;
            }
            case Context::Car: case Context::Boat: return Kind::Drive;
            case Context::Bike: return g_bicycle.load(std::memory_order_relaxed) ? Kind::Classic : Kind::Drive;
            case Context::Aircraft: return Kind::Fly;
            case Context::Menu: break;
            }
            return Kind::Classic;
        }
        void applyPadLayout(uint16_t &btns, Context ctx)
        {
            static padlayout::Layout layout; // the pad poll's thread
            uint16_t touch = 0;
            if (const input::VirtualPad vp = input::virtualPad(); vp.on)
            {
                for (const auto &[button, mask] : {std::pair{platform::GAMEPAD_SOUTH, PAD_CROSS}, {platform::GAMEPAD_EAST, PAD_CIRCLE}, {platform::GAMEPAD_WEST, PAD_SQUARE},
                                                   {platform::GAMEPAD_LEFT_SHOULDER, PAD_L1}, {platform::GAMEPAD_RIGHT_SHOULDER, PAD_R1}})
                    if (vp.buttons >> button & 1u)
                        touch |= mask;
                if (vp.axes[platform::AXIS_LEFT_TRIGGER] > 0.3f)
                    touch |= PAD_L2;
                if (vp.axes[platform::AXIS_RIGHT_TRIGGER] > 0.3f)
                    touch |= PAD_R2;
            }
            const padlayout::Kind kind = padKind(ctx);
            g_padKind.store(kind, std::memory_order_relaxed);
            btns = layout.apply(btns, kind, touch, sa_clock::nowMs(), kind == padlayout::Kind::Classic ? uint16_t{0} : gtasa::glyphs::namedBumpers());
        }

        // [sa] STICKSPRINT: controls.pad_l3 Sprint: a click of the left stick while CJ moves sprints (Cross held for the game, at full speed:
        // sa_sprint.h) until the stick comes back or he aims. Standing still, in a vehicle and with other buttons down L3 is the game's.
        // After the menu chord (Select + L3 is a quick save) and the menus, so those keep it. The touch controls' L3 always crouches.
        void applyStickSprint(uint16_t &btns, float lx, float ly, Context ctx, bool blocked)
        {
            static core::input::StickSprint stick; // the pad poll's thread
            const input::VirtualPad vp = input::virtualPad();
            const uint16_t touch = vp.on && (vp.buttons >> platform::GAMEPAD_LEFT_STICK & 1u) ? PAD_L3 : 0;
            const bool usable = settings::value("controls.pad_l3") == 1 && ctx == Context::OnFoot && !blocked && !controlsDisabledByGame() &&
                                (btns & PAD_R1) != 0 && !gtasa::tuning::inputActive() && !gtasa::trainer::freecamActive() &&
                                !gtasa::trainer::noclipActive();
            const bool sprint = stick.step(btns, lx, ly, usable, touch);
            gtasa::sprint::stickSprint(sprint);
            if (sprint)
                btns &= static_cast<uint16_t>(~PAD_CROSS);
        }

        // [sa] WALKKEY: controls.k_walk (Left Alt as on the PC), controls.walk_mode Hold / Toggle: the movement keys push the stick halfway, so
        // CJ walks. The game sees nothing up to 33 % of the stick, walks up to 65 % and runs above; 50 % on both axes is still a walk.
        // Sprint wins, aiming keeps its own pace, and a jetpack or a script that holds the controls gets the whole stick.
        constexpr float kWalkStick = 0.5f;
        bool walkKeyHeld(bool down, bool blocked)
        {
            const bool toggles = !blocked && settings::value("controls.walk_mode") == 1;
            return g_walkKey.step(down, toggles) && !blocked && !controlsDisabledByGame() && playerTask(addr::kJetPackVtbl) == 0;
        }

        // [sa] BIKESTICK: controls.bike_stick: pedalling along with the stick pushed forward (sa_bikestick_core.h). The pad's and the touch
        // controls' stick; the keys that lean (Arrow up, keypad 8) come after it and stay whole.
        float bikeStick(float ly, uint16_t btns, Context ctx)
        {
            static bikestick::Stick stick; // the pad poll's thread
            const auto down = [btns](uint16_t mask) { return (btns & mask) == 0; };
            uint32_t ped = 0, veh = 0;
            bool ground = ctx == Context::Bike && g_bicycle.load(std::memory_order_relaxed) && settings::value("controls.bike_stick") != 0 &&
                          rd32(kPlayersPed, ped) && inRam(ped, 0x600) && rd32(ped + kPedVehicle, veh) && inRam(veh, 0x800);
            for (uint32_t wheel = 0; ground && wheel < 4; ++wheel) // four contacts: two of the front wheel, two of the rear
            {
                uint32_t bits = 0;
                ground = rd32(veh + addr::kBikeContacts + 4u * wheel, bits) && std::bit_cast<float>(bits) > 0.0f;
            }
            return stick.step(ly, ground, down(PAD_CROSS), down(PAD_SQUARE) || down(PAD_L1), sa_clock::nowNs() / 1000000);
        }

        // [sa] DANCEKEYS: while a dance reads its beats the D-pad, the arrow keys and (`moves`: the PC layout) the movement keys press the
        // button that stands in the arrow's direction on the pad: up Triangle, down Cross, left Square, right Circle. The dance shows arrows
        // then (timing::danceShowsArrows). True: the keys are the dance's.
        bool danceArrows(uint16_t &btns, Context ctx, bool keys, bool moves)
        {
            if (ctx == Context::Menu || !timing::danceTakesArrows()) // the pause menu stops the game with the dance's last frame still fresh
                return false;
            constexpr struct
            {
                uint16_t from, to;
                int arrow, move;
            } kSteps[4] = {{PAD_UP, PAD_TRIANGLE, platform::KEY_UP, A_FORWARD}, {PAD_DOWN, PAD_CROSS, platform::KEY_DOWN, A_BACK},
                           {PAD_LEFT, PAD_SQUARE, platform::KEY_LEFT, A_LEFT}, {PAD_RIGHT, PAD_CIRCLE, platform::KEY_RIGHT, A_RIGHT}};
            const uint16_t was = btns;
            for (const auto &s : kSteps)
            {
                const auto held = [&](int k) { return k != 0 && keys && !gtasa::trainer::menuTakesKey(k) && !ui::askcard::takesKey(k) && ps2control::keyDown(k); };
                if (!(was & s.from) || held(s.arrow) || (moves && held(settings::value(settingKey(s.move)))))
                    btns = static_cast<uint16_t>((btns | s.from) & ~s.to);
            }
            return true;
        }

        bool mapper(uint16_t &btns, float &lx, float &ly, float &rx, float &ry)
        {
            if (legacyKeymap())
            {
                const Context ctx = readContext();
                const bool blocked = ps2control::gameInputBlocked() || gtasa::trainer::locksGame();
                danceArrows(btns, ctx, !blocked, false); // [sa] DANCEKEYS
                const auto key = [blocked](int k) {
                    return !blocked && !gtasa::trainer::menuTakesKey(k) && !ui::askcard::takesKey(k) && ps2control::keyDown(k);
                };
                const bool alt = key(platform::KEY_LEFT_ALT) || key(platform::KEY_RIGHT_ALT);
                const bool enter = !alt && (key(platform::KEY_ENTER) || key(platform::KEY_KP_ENTER));
                const bool shift = key(platform::KEY_LEFT_SHIFT) || key(platform::KEY_RIGHT_SHIFT);
                const bool scene = ctx != Context::Menu && sceneskip::sceneKind() != sceneskip::Kind::None;
                if (scene && (enter || shift))
                    btns &= static_cast<uint16_t>(~PAD_CROSS);
                sceneskip::padPolled(!(btns & PAD_CROSS) || (!blocked && shift));
                gtasa::stickwalk::noteStick(lx, ly); // [sa] STICKWALK
                if (scene && enter)
                    return true; // the built-in Enter is Start; during a scene it is Cross instead
                return false;
            }
            applyPadMap(btns); // [sa] PADMAP, before the chord layer and the menus read the pad
            gtasa::padchord::apply(btns); // [sa] the pad's menu chord (Select + Start), before any menu reads the pad
            ui::askcard::takePad(btns); // [sa] a question over the game: D-pad right / left answer it
            gtasa::trainer::padFilter(btns, lx, ly, rx, ry); // [sa] the F5 menu takes the D-pad / Cross / Circle / Triangle / L1 / R1 / Start while it is open (all of the pad with ui.menu_locks_input)
            const bool blocked = core::padlock::inputLocked(ps2control::gameInputBlocked(), gtasa::trainer::locksGame()); // [sa] + the F5 menu's lock (keys, mouse look)
            const Context ctx = readContext();
            g_context.store(static_cast<int>(ctx), std::memory_order_relaxed);
            applyPadLayout(btns, ctx); // [sa] PADLAYOUT
            applyStickSprint(btns, lx, ly, ctx, blocked); // [sa] STICKSPRINT
            readOnFoot(ctx); // [sa] TOUCHICONS
            // physical mouse buttons only count while the mouse is captured (the click that captures is not a shot);
            // in hidden / injected-input runs the injected ones do
            const bool mouseOn = platform::mouseCaptured() || !ps2control::physicalInputOn();
            gtasa::yesno::apply(g_ram, btns, ctx == Context::Menu, blocked); // [sa] YESNO: Y / N answer the game's own yes / no questions
            auto key = [&](int k) {
                if (blocked || gtasa::trainer::menuTakesKey(k) || ui::askcard::takesKey(k) || gtasa::yesno::answersKey(k)) // [sa] the trainer's menu keeps its navigation keys; a question's answers are its own
                    return false;
                if (k >= platform::KEY_MOUSE_LEFT && k <= platform::KEY_WHEEL_DOWN && !mouseOn)
                    return false;
                return ps2control::keyDown(k);
            };
            std::array<bool, A_COUNT> a{};
            for (int i = 0; i < A_COUNT; ++i)
            {
                const int k = settings::value(settingKey(i));
                a[i] = k != 0 && key(k);
            }
            // [sa] controls.auto_lock Auto: which kind of input was used last (keyboard / mouse or pad / touch)
            {
                bool kbmUsed = g_injFrames.load(std::memory_order_relaxed) > 0, padUsed = g_forceBtns.load(std::memory_order_relaxed) != 0;
                for (int i = 0; i < A_COUNT && !kbmUsed; ++i)
                    kbmUsed = a[i];
                if (const input::VirtualPad vp = input::virtualPad(); vp.on)
                {
                    const bool touchUsed = vp.buttons != 0 || std::fabs(vp.axes[platform::AXIS_LEFT_X]) > 0.3f ||
                                           std::fabs(vp.axes[platform::AXIS_LEFT_Y]) > 0.3f || vp.axes[platform::AXIS_LEFT_TRIGGER] > 0.3f ||
                                           vp.axes[platform::AXIS_RIGHT_TRIGGER] > 0.3f;
                    padUsed = padUsed || touchUsed;
                    if (touchUsed)
                        g_lastTouchNs.store(sa_clock::nowNs(), std::memory_order_relaxed); // [sa] TOUCHCAM
                }
                if (kbmUsed)
                    g_lastKbmNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
                if (padUsed)
                    g_lastPadNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
            }
            // [sa] A3/W-CTRL3: the aim button is held to aim (default; released = the game leaves aim at once, as the pad's R1).
            // "Aim: toggle" (controls.aim_mode 1): one press on, the next off, for mice / trackpads that cannot hold the right
            // button while the left one is pressed. The toggle forgets itself whenever aiming cannot go on (a menu, another
            // context, the player not under control), so it never comes back by itself.
            const bool aimEff = g_aimKey.step(a[A_AIM], ctx == Context::OnFoot && !blocked && aimToggleOn());
            auto press = [&](bool down, uint16_t mask) {
                if (down)
                    btns &= ~mask;
            };
            auto axis = [](float current, bool neg, bool pos) { return neg != pos ? (neg ? -1.0f : 1.0f) : current; };
            bool up = key(platform::KEY_UP), down = key(platform::KEY_DOWN), left = key(platform::KEY_LEFT), right = key(platform::KEY_RIGHT);
            const bool esc = key(platform::KEY_ESCAPE);
            const bool enter = key(platform::KEY_ENTER) || key(platform::KEY_KP_ENTER);
            const bool altHeld = key(platform::KEY_LEFT_ALT) || key(platform::KEY_RIGHT_ALT); // Alt+Enter: full screen
            const bool wheelUp = key(platform::KEY_WHEEL_UP), wheelDown = key(platform::KEY_WHEEL_DOWN);
            const bool mmb = key(platform::KEY_MOUSE_MIDDLE);
            const bool ctrl = key(platform::KEY_LEFT_CONTROL) || key(platform::KEY_RIGHT_CONTROL);
            // [sa] Vehicle equipment uses the right stick. Its keyboard directions can be rebound in Vehicles.
            // On foot the camera directions have their own bindings. Contests also accept the arrows below.
            const bool vehicleStick = ctx == Context::Car || ctx == Context::Bike || ctx == Context::Boat || ctx == Context::Aircraft;
            static const bool bindableKeys = sa_env::defaultOn("SA_BINDABLE_GAMEPLAY_KEYS"); // [sa] 0: fixed camera and tilt keys
            bool lookIJKL[4] = {vehicleStick ? a[A_VEH_STICK_LEFT] : (bindableKeys ? a[A_CAM_LEFT] : key(platform::KEY_J)),
                                vehicleStick ? a[A_VEH_STICK_RIGHT] : (bindableKeys ? a[A_CAM_RIGHT] : key(platform::KEY_L)),
                                vehicleStick ? a[A_VEH_STICK_UP] : (bindableKeys ? a[A_CAM_UP] : key(platform::KEY_I)),
                                vehicleStick ? a[A_VEH_STICK_DOWN] : (bindableKeys ? a[A_CAM_DOWN] : key(platform::KEY_K))};
            bool leanForward = bindableKeys ? a[A_LEAN_FORWARD] : up, leanBack = bindableKeys ? a[A_LEAN_BACK] : down;
            if (danceArrows(btns, ctx, !blocked, true)) // [sa] DANCEKEYS: the arrow keys and the movement keys are the four steps
            {
                up = down = left = right = a[A_FORWARD] = a[A_BACK] = a[A_LEFT] = a[A_RIGHT] = false;
                leanForward = leanBack = false;
            }
            else if (ctx != Context::Menu && timing::hopWantsStick()) // [sa] the lowrider contest shows arrows: the arrow keys are its right stick, not the radio
            {
                const bool arrows[4] = {left, right, up, down};
                for (int i = 0; i < 4; ++i)
                    lookIJKL[i] = lookIJKL[i] || arrows[i];
                up = down = left = right = false;
                leanForward = leanBack = false;
            }

            bool radioNext = false, radioPrev = false;
            const bool carOrBike = (ctx == Context::Car || ctx == Context::Bike) && !remoteVehicle(); // a toy car has no drive-by
            // [sa] AIMPAD: L1 held in a car / on a bike is the aim button of a gamepad and of the touch controls' AIM button (the
            // mouse's right button has no pad twin otherwise): the free drive-by, the right stick / the camera drag turns the aim; the
            // game's own L1 is held back while it runs (L1 itself fires the old fixed drive-by). With the aim held the D-pad's left /
            // right change the weapon (PC: aim + wheel), up / down stay the radio. SA_PAD_DRIVEBY=0: L1 stays the game's
            static const bool padDriveBy = sa_env::defaultOn("SA_PAD_DRIVEBY");
            bool padAim = false;
            if (carOrBike && padDriveBy && !blocked)
            {
                const input::VirtualPad vp = input::virtualPad();
                padAim = (btns & PAD_L1) == 0 || (vp.on && (vp.buttons & (1u << platform::GAMEPAD_LEFT_SHOULDER)) != 0);
            }
            // [sa] controls.vehicle_weapon_keys: Shift + wheel and the vehicle weapon keys step the weapon without aiming
            const bool vehCycle = carOrBike && !blocked && settings::value("controls.vehicle_weapon_keys") != 0;
            const bool shiftHeld = key(platform::KEY_LEFT_SHIFT) || key(platform::KEY_RIGHT_SHIFT);
            const bool carWeaponWheel = carOrBike && !blocked && ((a[A_AIM] && carWeaponWheelOn()) || (vehCycle && shiftHeld));
            static bool padPrevL = false, padPrevR = false;
            const bool padDl = (btns & PAD_LEFT) == 0, padDr = (btns & PAD_RIGHT) == 0;
            const bool padWeapon = padAim && carWeaponWheelOn();
            if (carOrBike)
                carWeaponStep((carWeaponWheel && wheelUp) || (vehCycle && a[A_VEHW_NEXT]) || (padWeapon && padDr && !padPrevR),
                              (carWeaponWheel && wheelDown) || (vehCycle && a[A_VEHW_PREV]) || (padWeapon && padDl && !padPrevL));
            padPrevL = padDl, padPrevR = padDr;
            radioWheel(ctx != Context::OnFoot && ctx != Context::Menu && !carWeaponWheel, wheelUp, wheelDown, radioNext, radioPrev);
            const bool driveByAim = driveBy(carOrBike && (a[A_AIM] || padAim) && !blocked &&
                                            driveByOptionOn() && driveByWeaponKind() != 0);
            if (driveByAim)
            {
                const input::VirtualPad vp = input::virtualPad(); // [sa] CARAIM3: not a pad's L1
                g_keep.pointer = (a[A_AIM] || (vp.on && (vp.buttons & (1u << platform::GAMEPAD_LEFT_SHOULDER)) != 0));
            }

            // the touch controls' pad in hidden test runs (synthetic touches: the `touch` command). Those runs ignore the
            // physical pad, which carries it otherwise (platform_sdl3.cpp merges it with the real gamepad).
            if (!blocked && !ps2control::physicalInputOn() && input::virtualPadInjected())
            {
                const input::VirtualPad vp = input::virtualPad();
                static constexpr uint16_t kMap[platform::GAMEPAD_BUTTON_COUNT] = {
                    PAD_CROSS, PAD_CIRCLE, PAD_SQUARE, PAD_TRIANGLE, PAD_SELECT, PAD_START, PAD_L3,
                    PAD_R3,    PAD_L1,     PAD_R1,     PAD_UP,       PAD_DOWN,   PAD_LEFT,  PAD_RIGHT,
                };
                for (int b = 0; vp.on && b < platform::GAMEPAD_BUTTON_COUNT; ++b)
                    press((vp.buttons >> b & 1u) != 0, kMap[b]);
                press(vp.on && vp.axes[platform::AXIS_LEFT_TRIGGER] > 0.3f, PAD_L2);
                press(vp.on && vp.axes[platform::AXIS_RIGHT_TRIGGER] > 0.3f, PAD_R2);
                if (vp.on && std::fabs(vp.axes[platform::AXIS_LEFT_X]) > std::fabs(lx))
                    lx = vp.axes[platform::AXIS_LEFT_X];
                if (vp.on && std::fabs(vp.axes[platform::AXIS_LEFT_Y]) > std::fabs(ly))
                    ly = vp.axes[platform::AXIS_LEFT_Y];
            }
            press(esc, PAD_START); // pause / back out, in every context
            if (ctx != Context::Menu && sceneskip::sceneKind() != sceneskip::Kind::None) // [sa] a scene: Enter, Space and Shift are Cross, in a vehicle too
                press((enter && !altHeld) || a[A_JUMP] || a[A_SPRINT], PAD_CROSS);
            {
                // [sa] the map key: a game action bound to the same key keeps it
                const int mk = settings::value("controls.map_key");
                bool taken = false;
                for (int i = 0; i < A_COUNT && !taken; ++i)
                    taken = settings::value(settingKey(i)) == mk;
                const bool held = mk > 0 && !taken && key(mk);
                const bool letter = gtasa::typedcheats::takesMapKey(mk, held); // [sa] TYPEDCHEATS: the M of a word being typed
                gtasa::mapmenu::hotkey(g_ram, btns, held && !letter, !gtasa::bootMovieActive());
            }
            switch (ctx)
            {
            case Context::Menu:
                // arrows and WASD = D-pad, Enter / Space / Shift = Cross (select), Backspace / F = Triangle (back)
                press(up || a[A_FORWARD], PAD_UP);
                press(down || a[A_BACK], PAD_DOWN);
                press(left || a[A_LEFT], PAD_LEFT);
                press(right || a[A_RIGHT], PAD_RIGHT);
                press((enter && !altHeld) || a[A_JUMP] || a[A_SPRINT], PAD_CROSS);
                press(key(platform::KEY_BACKSPACE) || a[A_USE], PAD_TRIANGLE);
                press(a[A_CAMERA], PAD_SELECT);
                if (!blocked) // [sa] the map screen: zoom, marker, blip menu, mouse pointing (sa_mapmenu.h); every other page: the mouse (sa_menumouse.h)
                {
                    // the map page entered is the zoomed map (the entered flag is the same byte the map reads)
                    const bool onMap = g_ram && g_ram[addr::kMenuPage] == 5u;
                    if (!(onMap && gtasa::mapmenu::apply(g_ram, btns, lx, ly, &ps2control::keyDown)))
                        gtasa::menumouse::apply(g_ram, btns, settings::value("controls.menu_mouse") != 0, &ps2control::keyDown);
                }
                break;
            case Context::OnFoot:
                {
                    // [sa] STICKWALK: a movement key takes its axis over, so the keys walk him
                    const bool keys = a[A_LEFT] || a[A_RIGHT] || a[A_FORWARD] || a[A_BACK];
                    const input::VirtualPad vp = input::virtualPad();
                    const bool touch = vp.on && (vp.axes[platform::AXIS_LEFT_X] != 0.0f || vp.axes[platform::AXIS_LEFT_Y] != 0.0f);
                    gtasa::stickwalk::noteStick(keys ? 0.0f : lx, keys ? 0.0f : ly, touch);
                }
                lx = axis(lx, a[A_LEFT], a[A_RIGHT]);
                ly = axis(ly, a[A_FORWARD], a[A_BACK]); // up is negative
                if (walkKeyHeld(a[A_WALK], blocked) && !a[A_SPRINT] && !aimEff && (btns & PAD_R1) != 0)
                {
                    if (a[A_LEFT] != a[A_RIGHT])
                        lx *= kWalkStick;
                    if (a[A_FORWARD] != a[A_BACK])
                        ly *= kWalkStick;
                }
                press(a[A_SPRINT], PAD_CROSS);
                press(a[A_JUMP], PAD_SQUARE);
                press(a[A_USE], PAD_TRIANGLE);
                press(a[A_FIRE] || ctrl, PAD_CIRCLE);
                press(aimEff, PAD_R1);
                press(a[A_L1], PAD_L1);
                press(a[A_LOOKL] || wheelUp, PAD_L2);
                press(a[A_LOOKR] || wheelDown, PAD_R2);
                press(a[A_CROUCH], PAD_L3);
                press(a[A_BEHIND] || mmb, PAD_R3);
                press(a[A_CAMERA], PAD_SELECT);
                press(up || a[A_GROUP_FORWARD], PAD_UP); // [sa] GANGKEYS
                press(down || a[A_GROUP_BACK], PAD_DOWN);
                press(left, PAD_LEFT);
                press(right, PAD_RIGHT);
                break;
            default: // a vehicle
                lx = axis(lx, a[A_LEFT], a[A_RIGHT]);
                press(a[A_FORWARD], PAD_CROSS);   // accelerate; bike pedal; boat / plane thrust; heli ascend
                press(a[A_BACK], PAD_SQUARE);     // brake / reverse; helicopter descend
                press(a[A_HANDBRAKE], PAD_R1);
                press(a[A_HORN], PAD_L3);
                press(a[A_SUBMISSION], PAD_R3);   // taxi / vigilante / paramedic / firefighter ...
                press(a[A_USE], PAD_TRIANGLE);    // exit
                const bool aircraft = ctx == Context::Aircraft;
                const bool airPrimary = aircraft && settings::value(settingKey(A_AIR_PRIMARY)) != 0;
                const bool airSecondary = aircraft && settings::value(settingKey(A_AIR_SECONDARY)) != 0;
                bool primaryAlias = aircraft && !airPrimary && key(platform::KEY_X);
                bool secondaryAlias = aircraft && !airSecondary && shiftHeld;
                if (primaryAlias || secondaryAlias)
                {
                    const int aircraftActions[] = {A_FORWARD, A_BACK, A_LEFT, A_RIGHT, A_HANDBRAKE, A_HORN, A_SUBMISSION,
                        A_USE, A_BEHIND, A_LOOKL, A_LOOKR, A_CAMERA, A_LEAN_FORWARD, A_LEAN_BACK, A_VEH_STICK_UP,
                        A_VEH_STICK_LEFT, A_VEH_STICK_DOWN, A_VEH_STICK_RIGHT,
                        airPrimary ? A_AIR_PRIMARY : A_FIRE, airSecondary ? A_AIR_SECONDARY : A_AIM};
                    using namespace core::toolkeys;
                    const Mode mode = toolMode();
                    const bool toolsActive = fires(mode, chord(), {ctrl, shiftHeld, altHeld}, true, true);
                    const auto aliasFree = [&](int code) {
                        if (portKey(code, settings::value("controls.menu_key"), settings::value("controls.trainer_key")))
                            return false;
                        if (toolsActive)
                            for (int i = 0; i < kToolCount; ++i)
                                if (toolKey(static_cast<Tool>(i)) == code)
                                    return false;
                        return std::none_of(std::begin(aircraftActions), std::end(aircraftActions), [&](int action) {
                            return settings::value(settingKey(action)) == code;
                        });
                    };
                    primaryAlias = primaryAlias && aliasFree(platform::KEY_X);
                    secondaryAlias = secondaryAlias && ((key(platform::KEY_LEFT_SHIFT) && aliasFree(platform::KEY_LEFT_SHIFT)) ||
                                                        (key(platform::KEY_RIGHT_SHIFT) && aliasFree(platform::KEY_RIGHT_SHIFT)));
                }
                const bool primary = keymap::aircraftWeapon(aircraft, airPrimary, a[A_AIR_PRIMARY], a[A_FIRE] || ctrl, primaryAlias);
                const bool secondary = keymap::aircraftWeapon(aircraft, airSecondary, a[A_AIR_SECONDARY], a[A_AIM], secondaryAlias);
                const bool toyGuns = primary && remoteBaronFlies();
                press(primary && !toyGuns, PAD_CIRCLE);
                press((secondary && !driveByAim) || toyGuns, PAD_L1); // the free drive-by keeps L1 up
                // [sa] In mouse-flight mode Look behind frees the camera without also yawing the aircraft.
                const bool flyCamera = ctx == Context::Aircraft && settings::value("controls.fly_mouse") != 0;
                press(a[A_LOOKL] || (!flyCamera && (a[A_BEHIND] || mmb)), PAD_L2);
                press(a[A_LOOKR] || (!flyCamera && (a[A_BEHIND] || mmb)), PAD_R2);
                press(a[A_CAMERA], PAD_SELECT);
                press(radioNext, PAD_UP); // the wheel: radio station (debounced, radioWheel)
                press(radioPrev, PAD_DOWN);
                // [sa] the left stick's up and down: an aircraft's nose, the weight of who rides a bike (wheelie, stoppie), a car's nose in the
                // air. The lean bindings and keypad 8 / 2. A car on its wheels keeps the radio on the arrows; the wheel has it always
                const bool arrowsTilt = ctx == Context::Aircraft || ctx == Context::Bike || (ctx == Context::Car && carInAir());
                ly = bikeStick(ly, btns, ctx); // [sa] BIKESTICK
                ly = axis(ly, (arrowsTilt && leanForward) || key(platform::KEY_KP_8), (arrowsTilt && leanBack) || key(platform::KEY_KP_2));
                if (!arrowsTilt)
                {
                    press(up, PAD_UP); // next radio station
                    press(down, PAD_DOWN); // previous radio station
                }
                press(left, PAD_LEFT);
                press(right, PAD_RIGHT);
                if (padAim && driveByAim) // the aim is the host's: L1 stays up for the game, the D-pad's sides are the weapon change
                    btns = static_cast<uint16_t>(btns | PAD_L1 | (padWeapon ? (PAD_LEFT | PAD_RIGHT) : 0));
                break;
            }

            // mouse: on foot the mouse turns the camera itself (directLook; free aim with the aim button held); in a vehicle, or with
            // SA_MOUSELOOK=legacy, it is the right stick: counts since the last poll, smoothed, with a short step past the dead zone
            const bool legacyLook = legacyMouseLook() || !g_origCam; // no camera hook: the stick fallback
            const bool injActive = g_injHold.load(std::memory_order_relaxed) > 0;
            if (injActive)
                g_injHold.fetch_sub(1, std::memory_order_relaxed);
            // [sa] cutscene / scripted scene: no mouse camera (the trainer's free camera keeps the mouse)
            const bool gameLocked = controlsDisabledByGame() && !gtasa::trainer::freecamActive();
            if (gameLocked)
                g_ho.on = false; // and no hand-over turning the game's scripted view back to where the mouse left it
            // [sa] GYRO: the pad's / the phone's gyroscope as mouse counts (gyro_aim.h), taken every poll so none piles up; the
            // aim held (on foot R1 / the aim key / the touch AIM button, in a vehicle the drive-by aim) lets While aiming turn it
            float gyroDx = 0.0f, gyroDy = 0.0f;
            {
                const int mode = std::clamp(settings::value("controls.gyro_mode"), 0, 2);
                platform::setGyroWanted(mode != gyro::Off);
                if (mode != gyro::Off)
                {
                    float yaw = 0.0f, pitch = 0.0f;
                    platform::takeGyro(yaw, pitch);
                    const bool aiming = ctx == Context::OnFoot ? (aimEff || (btns & PAD_R1) == 0) : driveByAim;
                    if (gyro::turnsNow(mode, aiming) && !gameLocked && !gtasa::tuning::inputActive())
                        gyro::toCounts(yaw, pitch, static_cast<float>(std::clamp(settings::value("controls.gyro_sens"), 1, 20)) * 0.2f,
                                       // the mouse's own invert is applied to all counts further down: taken out here
                                       (settings::value("controls.gyro_invert_y") != 0) != (settings::value("controls.mouse_invert_y") != 0),
                                       0.0005f * static_cast<float>(std::clamp(settings::value("controls.mouse_sens"), 1, 20)), gyroDx, gyroDy);
                }
            }
            const bool hopFlick = !gameLocked && ctx != Context::Menu && !blocked && !gtasa::tuning::inputActive() && gtasa::timing::hopWantsStick();
            static float flyX = 0.0f, flyY = 0.0f;
            static uint32_t flyVehicle = 0;
            const bool flyMouse = ctx == Context::Aircraft && !blocked && !gameLocked && platform::mouseCaptured() &&
                                  settings::value("controls.fly_mouse") != 0;
            bool flyHeli = false, flyRemote = false;
            const uint32_t vehicle = flyMouse ? flying(flyHeli, flyRemote) : 0;
            if (vehicle != flyVehicle || !vehicle || !platform::mouseCaptured() || a[A_BEHIND] || mmb)
                flyX = flyY = 0.0f;
            flyVehicle = vehicle;
            if (ctx != Context::Menu && !blocked && !gameLocked && !hopFlick && (settings::value("controls.mouse_look") != 0 || flyMouse))
            {
                float dx = 0.0f, dy = 0.0f;
                bool touchLook = false; // the touch controls' camera drag (input_router.h)
                if (platform::mouseCaptured())
                    platform::takeMouseMotion(dx, dy); // the drags included
                else
                {
                    touchLook = input::takeLook(dx, dy);
                    if (touchLook)
                    {
                        g_lastPadNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
                        g_lastTouchNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
                    }
                }
                // [sa] FLYMOUSE: captured relative motion moves a bounded virtual left stick. Mouse-look
                // remains available while Look behind is held. Never consume a touch or gyro camera drag.
                if (vehicle && platform::mouseCaptured() && !touchLook && !gtasa::trainer::freecamActive() &&
                    !gtasa::tuning::inputActive())
                {
                    if (!a[A_BEHIND] && !mmb)
                    {
                        const float gain = 0.006f * static_cast<float>(std::clamp(settings::value("controls.mouse_sens"), 1, 20)) / 5.0f;
                        flyX = std::clamp(flyX + dx * gain, -1.0f, 1.0f);
                        flyY = std::clamp(flyY + dy * gain * (settings::value("controls.mouse_invert_y") ? -1.0f : 1.0f), -1.0f, 1.0f);
                        dx = dy = 0.0f;
                    }
                    // Direct keyboard or physical stick input takes over that axis and recenters the yoke.
                    if (a[A_LEFT] || a[A_RIGHT] || std::fabs(lx) > 0.1f)
                        flyX = 0.0f;
                    else
                        lx = flyX;
                    if (leanForward || leanBack || std::fabs(ly) > 0.1f)
                        flyY = 0.0f;
                    else
                        ly = flyY;
                }
                // [sa] GYRO: the turn joins the mouse's counts; the camera stays held for a moment after it, as after a touch drag
                static int64_t lastGyroNs = 0;
                if (gyroDx != 0.0f || gyroDy != 0.0f)
                {
                    dx += gyroDx;
                    dy += gyroDy;
                    lastGyroNs = sa_clock::nowNs();
                }
                const bool gyroHeld = lastGyroNs && sa_clock::nowNs() - lastGyroNs < 300000000;
                if (int n = g_injFrames.load(std::memory_order_relaxed); n > 0)
                {
                    g_injFrames.store(n - 1, std::memory_order_relaxed);
                    dx += g_injDx.load(std::memory_order_relaxed);
                    dy += g_injDy.load(std::memory_order_relaxed);
                }
                injectRate(dx, dy);
                g_dlTouch = touchLook;
                if (gtasa::trainer::freecamActive()) // [sa] trainer free camera: raw counts, up positive (sign as directLook)
                    gtasa::trainer::freecamMouse(dx, -dy * (settings::value("controls.mouse_invert_y") != 0 ? -1.0f : 1.0f));
                if (gtasa::tuning::inputActive()) // [sa] tuning garage: the mouse turns the orbit camera
                {
                    gtasa::tuning::mouseInput(dx, -dy * (settings::value("controls.mouse_invert_y") != 0 ? -1.0f : 1.0f));
                    dx = dy = 0.0f;
                }
                camLog(dx, dy);
                bool stickInput = std::fabs(rx) > 0.05f || std::fabs(ry) > 0.05f || lookIJKL[0] || lookIJKL[1] || lookIJKL[2] || lookIJKL[3];
                // [sa] CARAIM3: the right stick (or its keys) turns an aim that the mouse or touch began as the mouse does
                static int64_t lastStickNs = 0;
                const int64_t stickNs = sa_clock::nowNs();
                if (g_keep.on && stickInput)
                {
                    const float counts = 2.0f * std::clamp(static_cast<float>(stickNs - lastStickNs) * 1e-9f, 0.0f, 0.05f) /
                                         (0.0005f * static_cast<float>(std::clamp(settings::value("controls.mouse_sens"), 1, 20))); // 2 radians a second
                    dx += axis(rx, lookIJKL[0], lookIJKL[1]) * counts;
                    dy += axis(ry, lookIJKL[2], lookIJKL[3]) * counts * (settings::value("controls.mouse_invert_y") != 0 ? -1.0f : 1.0f);
                    stickInput = false;
                }
                lastStickNs = stickNs;
                // [sa] A2: in a vehicle the third-person camera (mode 18) is turned by the mouse directly as well
                bool vehCam = false, aimFromCar = false;
                if (!legacyLook && ctx != Context::OnFoot && g_ram && g_ram[kTheCamera + 0x59u] <= 2 && vehicleMouseOn())
                {
                    int16_t m = 0;
                    std::memcpy(&m, g_ram + kTheCamera + kCamArray + kCamStride * g_ram[kTheCamera + 0x59u] + kCamMode, 2);
                    vehCam = vehicleCamMode(m);
                    // [sa] W-CTRL3: the drive-by aim camera is turned like the on-foot aim camera (no re-centring)
                    aimFromCar = m == kModeAimFromCar && driveByMouseOn();
                }
                if (!legacyLook && (ctx == Context::OnFoot || vehCam || aimFromCar))
                {
                    // [sa] a touch drag stays "in use" for a moment after its last counts: a finger's moves do not arrive every
                    // poll (a slow drag, the touchscreen's own rate), and a poll without counts used to drop the direct look's
                    // state - the camera then lost most of the drag (SA_TOUCH_LOOK_FIXED=1: as before)
                    static int64_t lastTouchLookNs = 0;
                    static const bool oldTouch = sa_env::is1("SA_TOUCH_LOOK_FIXED");
                    if (touchLook)
                        lastTouchLookNs = sa_clock::nowNs();
                    const bool touchHeld = touchLook || (!oldTouch && lastTouchLookNs && sa_clock::nowNs() - lastTouchLookNs < 300000000);
                    // [sa] TOUCHCAM: the touch controls hold the camera between drags as the captured mouse does (no swing
                    // behind the player while walking sideways; touch.cam_follow On / SA_TOUCH_CAM_HOLD=0: the game's swing)
                    const bool inUse = platform::mouseCaptured() || injActive || touchHeld || touchHoldsCamera() || gyroHeld || g_keep.on;
                    if (!(inUse && !stickInput && !gtasa::trainer::noclipActive() && !gtasa::trainer::freecamActive() &&
                          directLook(dx, dy, ctx != Context::OnFoot && !aimFromCar)))
                        dropLook();
                    g_lookX = g_lookY = 0.0f;
                }
                else
                {
                    dropLook();
                    const int sens = std::clamp(settings::value("controls.mouse_sens"), 1, 20);
                    float full = 40.0f / static_cast<float>(sens); // counts per poll that tilt the stick fully
                    // [sa] a touch drag as the stick: counts per poll scaled to a 30 Hz poll, so the turn for a drag is the
                    // same at 30 and 60 game frames a second (the stick turns the camera per second; SA_TOUCH_LOOK_FIXED=1: as before)
                    static int64_t lastPollNs = 0;
                    const int64_t nowNs = sa_clock::nowNs();
                    const float pollDt = lastPollNs ? static_cast<float>(nowNs - lastPollNs) * 1e-9f : 1.0f / 30.0f;
                    lastPollNs = nowNs;
                    static const bool fixedTouch = sa_env::is1("SA_TOUCH_LOOK_FIXED");
                    if (touchLook && !fixedTouch)
                        full *= std::clamp(pollDt * 30.0f, 0.25f, 2.0f);
                    // the game's stick up moves the camera up and over (looks down): mouse up = look up needs the stick down
                    const float invert = settings::value("controls.mouse_invert_y") != 0 ? 1.0f : -1.0f;
                    g_lookX = g_lookX * 0.5f + mouseCurve(dx, full) * 0.5f; // halves each poll once the mouse stops
                    g_lookY = g_lookY * 0.5f + mouseCurve(dy * invert, full) * 0.5f;
                    auto shape = [](float v) { // out of the game's dead zone as soon as it moves, exactly zero once decayed
                        const float m = std::fabs(v);
                        return m < 0.03f ? 0.0f : std::copysign(0.15f + 0.85f * m, v);
                    };
                    const float sx = shape(g_lookX), sy = shape(g_lookY);
                    rx = std::fabs(sx) > std::fabs(rx) ? sx : rx;
                    ry = std::fabs(sy) > std::fabs(ry) ? sy : ry;
                }
            }
            else
            {
                g_lookX = g_lookY = 0.0f;
                dropLook();
                camLog(0.0f, 0.0f);
            }
            // [sa] the lowrider contest: a flick of the mouse or of a finger is a push of the right stick that way (sa_timing_rhythm.cpp)
            static gtasa::timing::rhythm::Flick flick;
            if (hopFlick)
            {
                float dx = 0.0f, dy = 0.0f;
                if (platform::mouseCaptured())
                    platform::takeMouseMotion(dx, dy);
                else if (input::takeLook(dx, dy))
                {
                    g_lastPadNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
                    g_lastTouchNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
                }
                injectRate(dx, dy);
                flick.move(dx, dy, 300.0f / static_cast<float>(std::clamp(settings::value("controls.mouse_sens"), 1, 20)), sa_clock::nowNs());
                rx = std::fabs(flick.x) > std::fabs(rx) ? flick.x : rx;
                ry = std::fabs(flick.y) > std::fabs(ry) ? flick.y : ry;
            }
            else
                flick = {};
            // [sa] a script holds the controls: the mouse is its right stick (pool: pull back, push forward)
            if (gameLocked && ctx != Context::Menu && !blocked && !gtasa::tuning::inputActive() && settings::value("controls.mouse_look") != 0)
            {
                float dx = 0.0f, dy = 0.0f;
                if (platform::mouseCaptured())
                    platform::takeMouseMotion(dx, dy);
                else
                    input::takeLook(dx, dy); // the touch controls' camera drag
                injectRate(dx, dy);
                g_scriptStick.move(dx, dy, std::clamp(settings::value("controls.mouse_sens"), 1, 20), sa_clock::nowNs());
                rx = std::fabs(g_scriptStick.x) > std::fabs(rx) ? g_scriptStick.x : rx;
                ry = std::fabs(g_scriptStick.y) > std::fabs(ry) ? g_scriptStick.y : ry;
            }
            else
                g_scriptStick = {};
            // [sa] A3: aim held on foot with a firearm: no auto lock-on, the mouse aims (the lock is cleared before the game's own
            // ped update of this frame reads the pad)
            const bool aimOnFoot = ctx == Context::OnFoot && (aimEff || (btns & PAD_R1) == 0) && !blocked;
            g_aimHeldFoot.store(aimOnFoot, std::memory_order_relaxed);
            const bool freeAimNow = ctx == Context::OnFoot && aimEff && !blocked && freeAimOn();
            g_clearLock.store(freeAimNow, std::memory_order_relaxed);
            uint32_t me = 0;
            g_freeAimFirearm.store(freeAimNow && rd32(kPlayersPed, me) && firearmInHand(me), std::memory_order_relaxed);
            if (freeAimNow)
                clearLockOn();
            if (g_keep.on) // [sa] CARAIM3: taken above
                rx = ry = 0.0f;
            else
            {
                rx = axis(rx, lookIJKL[0], lookIJKL[1]);
                ry = axis(ry, lookIJKL[2], lookIJKL[3]);
            }

            if (gtasa::tuning::inputActive()) // [sa] tuning garage: the right stick / L2 / R2 turn and zoom the orbit camera, the game gets an idle pad
            {
                gtasa::tuning::padInput(rx, ry, !(btns & PAD_L2), !(btns & PAD_R2));
                btns |= static_cast<uint16_t>(~PAD_START);
                lx = ly = rx = ry = 0.0f;
            }
            else if (gtasa::trainer::freecamActive()) // [sa] trainer free camera: the keys fly the camera, the game gets an idle pad
            {
                gtasa::trainer::freecamInput(a[A_FORWARD], a[A_BACK], a[A_LEFT], a[A_RIGHT], a[A_JUMP], a[A_CROUCH], a[A_SPRINT],
                                             (lookIJKL[1] ? 1.0f : 0.0f) - (lookIJKL[0] ? 1.0f : 0.0f),
                                             (lookIJKL[2] ? 1.0f : 0.0f) - (lookIJKL[3] ? 1.0f : 0.0f));
                btns |= static_cast<uint16_t>(~PAD_START);
                lx = ly = rx = ry = 0.0f;
            }
            else if (gtasa::trainer::noclipActive()) // [sa] G2: free flight takes the movement keys, the game gets a idle pad
            {
                gtasa::trainer::noclipInput(a[A_FORWARD], a[A_BACK], a[A_LEFT], a[A_RIGHT], a[A_JUMP], a[A_CROUCH], a[A_SPRINT], rx);
                btns |= static_cast<uint16_t>(~PAD_START);
                lx = ly = rx = ry = 0.0f;
            }
            btns &= static_cast<uint16_t>(~g_forceBtns.load(std::memory_order_relaxed));
            if (uint32_t held = 0; gtasa::timing::padScript(held, lx, ly))
                btns &= static_cast<uint16_t>(~held);
            if (uint32_t held = 0; gtasa::timing::rhythmPad(held, rx, ry))
                btns &= static_cast<uint16_t>(~held);
            gtasa::net::watch::noteGetOut(!(btns & PAD_TRIANGLE));
            if (gtasa::net::watch::holdsPad()) // [sa] multiplayer: another player is watched, the buttons are the script's
            {
                btns |= static_cast<uint16_t>(~PAD_START);
                lx = ly = rx = ry = 0.0f;
            }
            else if (gtasa::net::watch::takesGetOut()) // who has finished a race: that button is for watching
                btns |= PAD_TRIANGLE;
            // [sa] the boot movies: the player skips on Cross only (the logos too: the first press ends them and the
            // intro starts); Start and Enter press Cross for it
            if (gtasa::bootMovieActive())
            {
                if (!(btns & PAD_START) || !(btns & PAD_CROSS) || enter)
                    gtasa::movieSkipPressed(); // a stalled movie is ended from the host (sa_overrides.cpp, movie watchdog)
                if (!(btns & PAD_START) || enter)
                    btns &= static_cast<uint16_t>(~PAD_CROSS);
            }
            sceneskip::padPolled(!(btns & PAD_CROSS));
            steerLog(lx);
            // [sa] Reflex / PCL: the input sample marker, where the pad / keyboard / mouse is read (the first read of a game frame counts)
            present::latencyMark(platform::gamepadConnected() ? rhi::LatencyMark::InputSampleController : rhi::LatencyMark::InputSample);
            g_lastButtons.store(btns, std::memory_order_relaxed);
            const float st[4] = {lx, ly, rx, ry};
            for (int i = 0; i < 4; ++i)
                g_lastSticks[i].store(static_cast<int>(std::lround(std::clamp(st[i], -1.0f, 1.0f) * 100.0f)), std::memory_order_relaxed);
            return true;
        }

        // ---- mouse capture (main thread; the state machine: mouse_capture.h) ----
        core::mousecap::State g_cap;
        std::mutex g_capMutex; // `mouse capture` reads it from the control channel's thread
    }

    bool bicycle() { return g_bicycle.load(std::memory_order_relaxed); }

    Context context() { return static_cast<Context>(g_context.load(std::memory_order_relaxed)); }
    padlayout::Kind padKindNow() { return legacyKeymap() ? padlayout::Kind::Classic : g_padKind.load(std::memory_order_relaxed); }
    bool modernLayout() { return !legacyKeymap() && settings::value("controls.pad_layout") == 1; }
    uint16_t remappedFrom(uint16_t mask)
    {
        if (!padMapOn() || legacyKeymap()) // [sa] same bypasses as mapper and applyPadMap
            return mask;
        for (const PadMapEntry &e : kPadMap)
            if (e.mask == mask)
                if (const int v = settings::value(e.key); v >= 1 && v <= 16)
                    return kPadMap[v - 1].mask;
        return mask;
    }
    int weaponInHand() { return g_weaponInHand.load(std::memory_order_relaxed); }
    bool helpTextUp()
    {
        uint32_t state = 0;
        return g_ram && inRam(addr::kHelpMessage, 1) && g_ram[addr::kHelpMessage] != 0 && rd32(addr::kHelpMessageState, state) && state != 0;
    }
    bool vehicleNear() { return g_vehicleNear.load(std::memory_order_relaxed); }
    int mouseLookState() { return g_camState.load(std::memory_order_relaxed); }
    void setTouchDragLook(bool on) { g_touchDragLook.store(on, std::memory_order_relaxed); }
    void cameraCutStats(uint64_t &updates, uint64_t &cut, uint64_t &cutMouse)
    {
        updates = g_camUpdates.load(std::memory_order_relaxed);
        cut = g_camCut.load(std::memory_order_relaxed);
        cutMouse = g_camCutMine.load(std::memory_order_relaxed);
    }
    bool heldByScene() { return controlsDisabledByGame(); }
    bool sceneSkippable()
    {
        namespace a = gtasa::addr;
        if (gtasa::bootMovieActive())
            return true;
        if (!g_ram || g_ram[kMenuActive] != 0)
            return false;
        uint32_t v = 0;
        if (rd32(a::kCutsceneLoadStatus, v) && v == 2u && g_ram[a::kCutsceneRunning] && g_ram[a::kCutsceneCamLoaded])
        {
            const uint8_t cam = g_ram[a::kActiveCamIndex];
            int16_t mode = 0;
            if (cam < 3)
                std::memcpy(&mode, g_ram + a::kActiveCamModes + a::kActiveCamStride * cam, 2);
            const auto text = [](uint32_t at) { return reinterpret_cast<const char *>(g_ram + at); };
            return mode == a::kCamModeScene && std::strncmp(text(a::kCutsceneName), text(a::kCutsceneNoSkipName), 8) != 0;
        }
        if (!controlsDisabledByPad()) // a scene has taken the controls; a script that can be skipped while CJ plays keeps the buttons he plays with
            return false;
        uint32_t s = 0;
        rd32(a::kActiveScripts, s);
        for (int n = 0; s && n < 256 && inRam(s, 0xE0); ++n)
        {
            if (rd32(s + a::kScriptSceneSkipIp, v) && v)
                return true;
            if (!rd32(s, s)) // the next one
                break;
        }
        return false;
    }
    uint32_t flying(bool &helicopter, bool &remote)
    {
        uint32_t veh = remoteVehicle(), ped = 0, type = 0;
        remote = veh != 0;
        if (context() != Context::Aircraft || (!veh && (!rd32(kPlayersPed, ped) || !rd32(ped + kPedVehicle, veh))) || !rd32(veh + kVehSubClass, type))
            return 0;
        helicopter = (type & 0xFFu) == 3u || (type & 0xFFu) == 7u;
        return veh;
    }
    bool padUsedLast()
    {
        const int64_t kbm = std::max(platform::lastKeyboardMouseNs(), g_lastKbmNs.load(std::memory_order_relaxed));
        const int64_t pad = std::max(platform::lastGamepadUseNs(), g_lastPadNs.load(std::memory_order_relaxed));
        if (kbm == 0 && pad == 0)
            return input::virtualPad().on; // nothing used yet: the touch controls are shown = a touch device
        return pad > kbm;
    }
    bool driveByHeld() { return g_dbState.load(std::memory_order_relaxed) != 0; }
    bool driveByRunning() { return driveByTaskRunning(); }
    bool aimHeldOnFoot() { return g_aimHeldFoot.load(std::memory_order_relaxed); }
    bool freeAimHeld() { return g_clearLock.load(std::memory_order_relaxed); }
    bool freeAimActive() { return freeAimHeld() && g_freeAimFirearm.load(std::memory_order_relaxed); }
    bool freeAimTargetHeld()
    {
        uint32_t ped = 0;
        return freeAimHeld() && rd32(kPlayersPed, ped) && lockClearAllowed(ped);
    }
    bool legacyKeymap()
    {
        static const auto v = sa_env::equalsAny("SA_KEYMAP", {"legacy", "ps2", "1"}); // asked many times a frame
        if (v)
            return *v;
        return settings::value("controls.keymap") == 1;
    }

    const char *contextName(Context c)
    {
        switch (c)
        {
        case Context::OnFoot: return "foot";
        case Context::Car: return "car";
        case Context::Bike: return "bike";
        case Context::Boat: return "boat";
        case Context::Aircraft: return "aircraft";
        case Context::Menu: return "menu";
        }
        return "?";
    }

    void registerSettings()
    {
        using namespace settings;
        const char *page = "Keyboard & mouse";
        Rows{page, "Layout"}.choice(
            "controls.keymap", "Key layout",
            "Modern PC uses WASD and mouse look. PS2 layout maps keys to pad buttons.",
            {{"Modern PC", 0}, {"PS2 layout", 1}}, 0);

        for (int i = 0; i < A_COUNT; ++i)
        {
            Spec s = Rows{page, kBindings[i].section}.spec(settingKey(i), kBindings[i].label, kBindings[i].help, Type::Key,
                                                          kBindings[i].def);
            s.optional = true;
            s.locked = [] { return legacyKeymap(); }; // [uipolish2]
            s.lockedValueFn = [i] { return legacyKeyOf(i); };
            s.lockedNote = "The PS2 layout is on (Key layout above): this action uses the key shown and cannot be rebound; "
                           "switch Key layout to Modern PC to bind your own.";
            s.yieldsDefault = i == A_WALK || i >= A_VEH_STICK_UP; // newer than players' sa.ini files
            // [sa] Camera and vehicle-stick directions occupy different contexts. Keep their shared defaults.
            if (i >= A_VEH_STICK_UP && i <= A_VEH_STICK_RIGHT)
                s.sharesWith.push_back(settingKey(A_CAM_UP + (i - A_VEH_STICK_UP)));
            if (i >= A_CAM_UP && i <= A_CAM_RIGHT)
                s.sharesWith.push_back(settingKey(A_VEH_STICK_UP + (i - A_CAM_UP)));
            if (i == A_AIR_PRIMARY || i == A_AIR_SECONDARY)
            {
                s.displayValue = [](int v) { return std::string(v == 0 && !legacyKeymap() ? TR_NOOP("Default") : ""); };
                for (int on : {A_FIRE, A_AIM, A_L1, A_BEHIND, A_LOOKL, A_LOOKR, A_HANDBRAKE, A_HORN, A_SUBMISSION})
                    s.sharesWith.push_back(settingKey(on)); // aircraft overrides share keys with other contexts
            }
            if (i == A_LEAN_FORWARD || i == A_LEAN_BACK)
                for (int on : {A_FORWARD, A_BACK, A_LEFT, A_RIGHT, A_SPRINT, A_JUMP, A_CROUCH, A_WALK, A_GROUP_FORWARD, A_GROUP_BACK})
                    s.sharesWith.push_back(settingKey(on)); // on-foot movement is separate
            if (i == A_SUBMISSION) // the same: a '2' they already bound keeps its one job
            {
                s.yieldsDefault = true;
                for (int on : {A_SPRINT, A_JUMP, A_CROUCH, A_L1, A_BEHIND}) // on-foot only: no clash in a vehicle
                    s.sharesWith.push_back(settingKey(on));
            }
            if (i == A_GROUP_FORWARD || i == A_GROUP_BACK) // [sa] GANGKEYS: newer as well; on foot only, so the horn's H is no clash
            {
                s.yieldsDefault = true;
                for (int on : {A_HANDBRAKE, A_HORN, A_SUBMISSION, A_VEHW_PREV, A_VEHW_NEXT})
                    s.sharesWith.push_back(settingKey(on));
                for (const char *signal : {"controls.k_signal_left", "controls.k_signal_right", "controls.k_hazard"})
                    s.sharesWith.push_back(signal);
            }
            settings::add(s);
        }

        // [sa] WALKKEY
        Rows{page, "Movement"}.choice("controls.walk_mode", "Walk key", "Hold the walk key, or press once to walk and again to run.",
                                      {{"Hold", 0}, {"Toggle", 1}}, 0, "SA_WALK_TOGGLE");

        // [sa] controls.pad_roles (Controller mode) lives on the Controllers page now: sa_coop.cpp

        // [sa] PADLAYOUT
        // New installs use Modern. Existing settings files without an explicit layout keep Classic.
        {
            Spec s = Rows{page, "Gamepad"}.spec("controls.pad_layout", "Gamepad layout",
                                                "Modern: the triggers aim and fire on foot, and are gas and brake in vehicles. LB and RB change the weapon.",
                                                Type::Choice, 1, "SA_PAD_LAYOUT");
            s.choices = {{"Classic", 0}, {"Modern", 1}};
            s.legacyDefault = 0, s.changedIn = 7;
            settings::add(s);
        }

        gtasa::sprint::registerSettings(page); // [sa] SPRINTHOLD
        gtasa::stickwalk::registerSettings(page); // [sa] STICKWALK
        // [sa] STICKSPRINT
        Rows{page, "Gamepad"}.choice(
            "controls.pad_l3", "Left stick click on foot",
            "Sprint: click while CJ moves. Standing still, the click still crouches.",
            {{"Crouch", 0}, {"Sprint", 1}}, 0, "SA_PAD_L3");

        // [sa] BIKESTICK
        Rows{page, "Vehicles"}.toggle("controls.bike_stick", "Easier bicycles",
                                      "On: CJ keeps pedalling with the stick pushed forward. Off: he stops, as on the PS2.", true, "SA_BIKE_STICK");

        // [sa] PADMAP: one row per PS2 button: which button of your pad presses it (Default: the pad as it is)
        {
            const Rows remap{page, "Gamepad"}; // the F2 layout puts the rows on Controls > Gamepad (settings_layout.cpp)
            std::vector<settings::Choice> sources = {{"Default", 0}};
            for (int i = 0; i < 16; ++i)
                sources.push_back({kPadMap[i].label, i + 1});
            sources.push_back({"Nothing", 17});
            static const char *const targets[16] = {"Cross", "Circle", "Square", "Triangle", "Select", "Start", "L3", "R3", "L1", "R1",
                                                    "D-pad up", "D-pad down", "D-pad left", "D-pad right", "L2", "R2"};
            static std::string labels[16];
            for (int i = 0; i < 16; ++i)
            {
                labels[i] = std::string("Remap ") + targets[i];
                remap.choice(kPadMap[i].key, labels[i],
                             "The pad button that presses this PS2 button in the game.",
                             sources, 0);
            }
        }

        const Rows mouse{page, "Mouse"};
        mouse.toggle("controls.mouse_look", "Mouse looks around",
                     "Click the window to capture the mouse. Esc lets it go.",
                     1);

        // [sa] Optional aircraft yoke. Other vehicles, on-foot aim and touch camera drags are unchanged.
        mouse.toggle("controls.fly_mouse", "Fly with mouse",
                     "Move the captured mouse to roll and pitch an aircraft. Hold Look behind to move the camera instead. "
                     "Keyboard and gamepad flight controls still work.", 0);

        Spec s = mouse.spec("controls.mouse_sens", "Mouse sensitivity",
                            "How fast the camera turns with the mouse.",
                            Type::Integer, 5, "SA_MOUSE_SENS");
        s.min = 1;
        s.max = 20;
        settings::add(s);

        // a new key on purpose: the old "controls.aim_toggle" is not read, so everyone starts with hold-to-aim again
        mouse.choice("controls.aim_mode", "Aim",
                     "Hold the aim button, or press once to aim and again to stop.",
                     {{"Hold", 0}, {"Toggle", 1}}, 0, "SA_AIM_TOGGLE");

        s = mouse.spec("controls.auto_lock", "Auto lock-on",
                       "Off is free aim. On is the PS2 lock-on. Auto locks on for pad and touch only.",
                       Type::Choice,
        // [sa] new installs: free aim on a computer, the game's lock-on on a phone or tablet; players with an sa.ini keep Auto
#if defined(__ANDROID__) || defined(SA_IOS)
                       1,
#else
                       0,
#endif
                       "SA_AUTO_LOCK");
        s.choices = {{"Off", 0}, {"On", 1}, {"Auto", 2}};
        s.legacyDefault = 2;
        settings::add(s);

        // [sa] the game marks only a lock-on target; in free aim the host draws a bar over the ped under the crosshair (sa_aimbar.cpp)
        s = mouse.spec("controls.aim_health_bar", "Health bar on aimed ped",
                       "Shows the health of the person you are free aiming at.",
                       Type::Toggle, 1, "SA_AIM_HEALTHBAR");
        s.legacyDefault = 0;
        settings::add(s);

        // [sa] AIMSTYLE. Arrow since 2026-12-22, also for a player whose sa.ini names no style (no legacyDefault on purpose)
        mouse.choice("controls.aim_bar_style", "Aimed ped's health",
                     "Choose the health indicator shown while free aiming.",
                     {{"Bar", 0}, {"Arrow", 1}, {"PS2 arrows", 2}}, 1, "SA_AIM_BAR_STYLE");
        mouse.toggle("controls.mouse_driveby", "Free drive-by aiming",
                     "Aim drive-bys with the mouse or right stick. Off is the PS2 way.",
                     1, "SA_MOUSE_DRIVEBY");
        mouse.toggle("controls.radio_wheel", "Wheel changes radio in vehicles",
                     "The mouse wheel changes the radio station in a vehicle.",
                     1, "SA_RADIO_WHEEL");
        mouse.toggle("controls.vehicle_weapon_keys", "Change weapon in vehicles",
                     "Z / X and Shift + wheel switch drive-by weapons.",
                     1, "SA_VEH_WEAPON_KEYS");
        mouse.toggle("controls.mouse_recapture", "Take the mouse back after menus", // [sa] MOUSESTUCK (mouse_capture.h)
                     "Take the mouse back by itself after a menu or another window.",
                     1, "SA_MOUSE_RECAPTURE");
        mouse.toggle("controls.menu_mouse", "Mouse in the game's menus", // [sa] MENUMOUSE (sa_menumouse.h)
                     "Point and click in the pause menu, the start menu and the lists of the game. Right click goes back.",
                     1, "SA_MENU_MOUSE");
        mouse.toggle("controls.camera_centre", "Camera centres behind CJ", // [sa] CAMCENTRE
                     "On foot the camera swings back behind CJ as he runs, a moment after you stop moving the mouse or touch.",
                     0, "SA_CAMERA_CENTRE");
        mouse.toggle("controls.mouse_invert_y", "Invert vertical look", "Moving the mouse up looks down.", 0, "SA_MOUSE_INVERT_Y");
        // [sa] GYRO: aiming with a pad's gyroscope (DualSense, DualShock 4, Switch Pro, Steam Deck) or a phone's own; the same camera path as the mouse
        {
            const Rows gyroRows{page, "Gamepad"};
            gyroRows.choice("controls.gyro_mode", "Gyro aiming",
                            "Turn the controller to aim. Needs a pad with a gyro, or a phone.",
                            {{"Off", 0}, {"While aiming", 1}, {"Always", 2}}, 0, "SA_GYRO_MODE");
            Spec g = gyroRows.spec("controls.gyro_sens", "Gyro sensitivity", "How far the camera turns for a turn of the controller. 5 is one to one.",
                                   Type::Integer, 5, "SA_GYRO_SENS");
            g.min = 1;
            g.max = 20;
            settings::add(g);
            gyroRows.toggle("controls.gyro_invert_y", "Invert gyro vertical", "Tilting the controller up looks down.", 0, "SA_GYRO_INVERT_Y");
        }
        core::steadycam::registerSettings(page); // [sa] STEADYCAM: the row every game shares
    }

    bool steadyCameraOn() { return core::steadycam::holdsView(); }

    void install(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        // the camera hook goes in before the trainer's (its free camera wraps whatever it finds at this address)
        if (sa_env::defaultOn("SA_CAMHOOK"))
        {
            if (!core::hook::tryReplace(runtime, kFnCamProcess, &camHook, g_origCam))
                std::fprintf(stderr, "[sa-controls] cannot hook CCam::Process; mouse look off\n");
        }
        if (g_origCam)
        {
            if (!core::hook::tryReplace(runtime, kFnCamCollision, &colHook, g_origCol))
                std::fprintf(stderr, "[sa-controls] cannot hook the follow camera's collision step; zoom-pulse fix off\n");
        }
        // [sa] A2/C3: free aim refuses the lock-on search itself (SA_LOCK_SEARCH=1 = the old after-the-fact clear only)
        if (!sa_env::is1("SA_LOCK_SEARCH"))
        {
            g_origFindLock = runtime.lookupFunction(kFnFindLockOn);
            g_origFindNext = runtime.lookupFunction(kFnFindNextLockOn);
            if (!g_origFindLock || !g_origFindNext || !runtime.replaceFunction(kFnFindLockOn, &findLockHook) ||
                !runtime.replaceFunction(kFnFindNextLockOn, &findNextLockHook))
                std::fprintf(stderr, "[sa-controls] cannot hook the lock-on search\n");
        }
        gtasa::stickwalk::install(runtime); // [sa] STICKWALK
        gtasa::sprint::install(runtime); // [sa] SPRINTHOLD
        gtasa::gang::install(runtime); // [sa] GANGKEYS
        gtasa::trainer::install(runtime); // [sa] G2 trainer (F5)
        gtasa::hotreload::install(runtime); // [sa] data mods read again while playing (needs the trainer's game-thread jobs)
        PSPadBackend::setKeyboardMapper(&mapper);
        // ctx -> ok <foot|car|bike|boat|aircraft|menu> <ped> <vehicle>
        gtasa::mapmenu::install(); // [sa] `map`, `mapmouse`
        ps2control::addCommand("ctx", [](const std::string &, ps2control::Reply reply) {
            uint32_t ped = 0, veh = 0;
            rd32(kPlayersPed, ped);
            if (inRam(ped, 0x600))
                rd32(ped + kPedVehicle, veh);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "ok %s %08x %08x menu=%u", contextName(readContext()), ped, veh,
                          g_ram ? static_cast<unsigned>(g_ram[kMenuActive]) : 0u);
            reply(buf);
        });
        gtasa::yesno::install(); // [sa] YESNO: the `yesno` command
        // pad -> ok <context> <buttons hex, active low> <lx> <ly> <rx> <ry in percent>: the last report the game read
        ps2control::addCommand("pad", [](const std::string &, ps2control::Reply reply) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ok %s %04x %d %d %d %d", contextName(context()), g_lastButtons.load(),
                          g_lastSticks[0].load(), g_lastSticks[1].load(), g_lastSticks[2].load(), g_lastSticks[3].load());
            reply(buf);
        });
        // mlook -> ok <camera mode> <alpha x1000> <beta x1000> <lock targets cleared> <lock searches refused>: what the direct
        // mouse look last wrote
        ps2control::addCommand("mlook", [](const std::string &, ps2control::Reply reply) {
            // [sa] TOUCHCAM: ms since an input kind was last used (-1: never)
            auto ago = [](int64_t ns) { return ns ? static_cast<long long>((sa_clock::nowNs() - ns) / 1000000) : -1LL; };
            char buf[384];
            // [sa] then the active camera's mode, angles now (x1000) and source, the player's position and the controls context
            int16_t m = -1;
            float a = 0.0f, b = 0.0f, src[3] = {}, pp[3] = {}, fov = 0.0f;
            const uint8_t act = g_ram ? g_ram[kTheCamera + 0x59u] : 0xFF;
            if (act <= 2)
            {
                const uint32_t cam = kTheCamera + kCamArray + kCamStride * act;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                rdf(cam + kCamAlpha, a);
                rdf(cam + kCamBeta, b);
                rdf(cam + kCamFov, fov);
                for (int i = 0; i < 3; ++i)
                    rdf(cam + 0x19Cu + 4 * i, src[i]);
            }
            uint32_t ped = 0, mat = 0;
            if (rd32(kPlayersPed, ped) && inRam(ped, 0x100))
            {
                const uint32_t at = rd32(ped + 0x14u, mat) && mat && inRam(mat, 0x40) ? mat + 0x30u : ped + 0x4u;
                for (int i = 0; i < 3; ++i)
                    rdf(at + 4 * i, pp[i]);
            }
            std::snprintf(buf, sizeof(buf), "ok %d %d %d %d %d cam=%d mode=%d a=%d b=%d fov=%.1f src=%.1f,%.1f,%.1f cj=%.1f,%.1f,%.1f ctx=%s held=%d touchhold=%d touch_ms=%lld pad_ms=%lld kbm_ms=%lld",
                          g_cdbg[0].load(), g_cdbg[1].load(), g_cdbg[2].load(), g_cdbg[3].load(), g_lockRefused.load(), act, m,
                          static_cast<int>(std::lround(a * 1000.0f)), static_cast<int>(std::lround(b * 1000.0f)), fov, src[0], src[1], src[2],
                          pp[0], pp[1], pp[2], contextName(context()), g_camState.load() & 1, touchHoldsCamera() ? 1 : 0,
                          ago(g_lastTouchNs.load()), ago(platform::lastGamepadUseNs()), ago(std::max(platform::lastKeyboardMouseNs(), g_lastKbmNs.load())));
            reply(buf);
        });
        // ramdump <path> <hex addr> <hex len> (SA_CTRL_LOG=1): raw guest RAM to a file, read on the control thread (diagnostics)
        ps2control::addCommand("ramdump", [](const std::string &args, ps2control::Reply reply) {
            char path[512];
            unsigned a = 0, n = 0;
            if (!sa_env::isSet("SA_CTRL_LOG") || std::sscanf(args.c_str(), "%511s %x %x", path, &a, &n) != 3 || !g_ram || !inRam(a, n))
                return reply("error usage: ramdump <path> <addr> <len> (SA_CTRL_LOG=1)");
            std::vector<uint8_t> copy(g_ram + a, g_ram + a + n);
            FILE *f = std::fopen(path, "wb");
            if (!f)
                return reply("error open");
            std::fwrite(copy.data(), 1, copy.size(), f);
            std::fclose(f);
            reply("ok");
        });
        ps2control::addCommand("aimw", [](const std::string &args, ps2control::Reply reply) {
            if (!sa_env::isSet("SA_CTRL_LOG"))
                return reply("error needs SA_CTRL_LOG=1");
            unsigned off = 0;
            float v = 0.0f;
            char rel[8] = {};
            if (args.rfind("off", 0) == 0)
                g_aimwOff.store(0);
            else if (std::sscanf(args.c_str(), "%x %f %7s", &off, &v, rel) >= 2)
            {
                g_aimwVal.store(v);
                g_aimwRel.store(rel[0] == 'r');
                g_aimwHold.store(rel[0] == 'h');
                g_aimwOff.store(off);
            }
            else
                return reply("error usage: aimw <hex offset> <float> [rel] | aimw off");
            reply("ok");
        });
        ps2control::addCommand("wabs", [](const std::string &args, ps2control::Reply reply) {
            if (!sa_env::isSet("SA_CTRL_LOG"))
                return reply("error needs SA_CTRL_LOG=1");
            unsigned a, v;
            if (args.rfind("off", 0) == 0)
                g_wabsN.store(0);
            else if (std::sscanf(args.c_str(), "%x %x", &a, &v) == 2 && g_wabsN.load() < 8)
            {
                const int n = g_wabsN.load();
                g_wabsA[n].store(a);
                g_wabsV[n].store(v);
                g_wabsN.store(n + 1);
            }
            else
                return reply("error usage: wabs <addr> <word> | wabs off");
            reply("ok");
        });
        // findw <hex word> -> ok <addresses> (SA_CTRL_LOG=1): scan RAM for a word
        ps2control::addCommand("findw", [](const std::string &args, ps2control::Reply reply) {
            unsigned w = 0;
            if (!sa_env::isSet("SA_CTRL_LOG") || std::sscanf(args.c_str(), "%x", &w) != 1 || !g_ram)
                return reply("error usage: findw <word> (SA_CTRL_LOG=1)");
            std::string out = "ok";
            for (uint32_t a = addr::kGuestRamLow; a + 4 <= kRamSize && out.size() < 900; a += 4)
            {
                uint32_t v;
                std::memcpy(&v, g_ram + a, 4);
                if (v == w)
                    out += " " + [&] { char b[12]; std::snprintf(b, sizeof b, "%x", a); return std::string(b); }();
            }
            reply(out);
        });
        ps2control::addCommand("freeaim", [](const std::string &args, ps2control::Reply reply) {
            if (!sa_env::isSet("SA_CTRL_LOG"))
                return reply("error needs SA_CTRL_LOG=1");
            g_freeAimCmd.store(std::atoi(args.c_str()));
            reply("ok");
        });
        // fpaim [0|1] -> ok <0|1>: the mouse turns the sniper / rocket launcher / first-person camera (SA_FPAIM_MOUSE)
        ps2control::addCommand("fpaim", [](const std::string &args, ps2control::Reply reply) {
            if (hasArgs(args))
                g_fpAimCmd.store(std::atoi(args.c_str()) != 0 ? 1 : 0);
            reply(std::string("ok ") + (fpAimMouseOn() ? "1" : "0"));
        });
        // carcam [ms] -> ok <ms>: in a vehicle, how long the mouse keeps the camera before the game re-centres it (0 = keeps it)
        ps2control::addCommand("carcam", [](const std::string &args, ps2control::Reply reply) {
            if (hasArgs(args))
                g_carRecenterMs.store(std::clamp(std::atoi(args.c_str()), 0, 60000));
            reply("ok " + std::to_string(g_carRecenterMs.load()));
        });
        // caraim [0|1] -> ok <0|1> carried=<n> heading=<x1000> now=<x1000 | none>: the drive-by aim camera starts at the vehicle
        // camera's heading (SA_CARAIM_CARRY, CARAIM); the aim starts carried so far, the last carried heading and the active
        // camera's heading now (atan2 of its Front, radians x1000), then ret=<0|1> returned=<n> retheading=<x1000> mode=<n | none>.
        // caraim ret [0|1]: the way back (SA_CARAIM_RETURN, CARAIM2): the vehicle camera after the aim starts at the aim's
        // heading; returned = how often so far, retheading = the last one; mode = the active camera's mode.
        // caraim keep [0|1]: the aim stays on the vehicle's camera (SA_CARAIM_KEEP, CARAIM3); kept = how many aims did.
        ps2control::addCommand("caraim", [](const std::string &args, ps2control::Reply reply) {
            const size_t ret = args.find("ret"), keep = args.find("keep");
            if (keep != std::string::npos)
            {
                if (hasArgs(args.substr(keep + 4)))
                    g_carKeepOn.store(std::atoi(args.c_str() + keep + 4) != 0);
            }
            else if (ret != std::string::npos)
            {
                if (hasArgs(args.substr(ret + 3)))
                    g_carAimReturn.store(std::atoi(args.c_str() + ret + 3) != 0);
            }
            else if (hasArgs(args))
                g_carAimCarry.store(std::atoi(args.c_str()) != 0);
            std::string now = "none", mode = "none";
            float h = 0.0f;
            if (g_ram && g_ram[kTheCamera + 0x59u] <= 2)
            {
                const uint32_t cam = kTheCamera + kCamArray + kCamStride * g_ram[kTheCamera + 0x59u];
                if (camHeading(cam, h))
                    now = std::to_string(static_cast<int>(std::lround(h * 1000.0f)));
                int16_t m = 0;
                std::memcpy(&m, g_ram + cam + kCamMode, 2);
                mode = std::to_string(m);
            }
            reply(std::string("ok ") + (g_carAimCarry.load() ? "1" : "0") + " carried=" + std::to_string(g_carAimCarried.load()) +
                  " heading=" + std::to_string(g_carAimLast.load()) + " now=" + now + " ret=" + (g_carAimReturn.load() ? "1" : "0") +
                  " returned=" + std::to_string(g_carAimReturned.load()) + " retheading=" + std::to_string(g_carAimRetLast.load()) +
                  " mode=" + mode + " keep=" + (g_carKeepOn.load() ? "1" : "0") + " kept=" + std::to_string(g_carKept.load()));
        });
        // aimstart [0|1] -> ok <0|1> turned=<n> last=<degrees>: a new aim camera's first update turned whole onto the mouse's view
        // (SA_AIM_START_HOLD, AIMSTART); turned = how many of them were more than ~37 degrees off, last = the last one's angle
        // aimease [0|1] -> ok <0|1> eased=<n> last_mm=<n>: the camera's place over the cut into / out of the aim (SA_AIM_EASE, AIMEASE)
        static const struct AimSwitch
        {
            const char *name, *count, *last;
            std::atomic<bool> &on;
            std::atomic<int> &n, &of;
        } kAimSwitches[] = {{"aimstart", " turned=", " last=", g_aimStartHold, g_aimStartTurned, g_aimStartLast},
                            {"aimease", " eased=", " last_mm=", g_aimEaseOn, g_aimEaseCount, g_aimEaseLast}};
        for (const AimSwitch &w : kAimSwitches)
            ps2control::addCommand(w.name, [&w](const std::string &args, ps2control::Reply reply) {
                if (hasArgs(args))
                    w.on.store(std::atoi(args.c_str()) != 0);
                reply((w.on.load() ? "ok 1" : "ok 0") + (w.count + std::to_string(w.n.load())) + w.last + std::to_string(w.of.load()));
            });
        // camexact [0|1] -> ok <0|1>:the mouse view turned onto the wanted angles after each camera update (SA_CAM_EXACT)
        ps2control::addCommand("camexact", [](const std::string &args, ps2control::Reply reply) {
            if (hasArgs(args))
                g_camExact.store(std::atoi(args.c_str()) != 0);
            reply(std::string("ok ") + (g_camExact.load() ? "1" : "0") + " " + std::to_string(g_exactCount.load()));
        });
        // camcol [0|1] -> ok <0|1> aimed=<n>: the follow camera's collision step runs on the mouse's view (SA_CAM_COLAIM, CAMFEEL)
        ps2control::addCommand("camcol", [](const std::string &args, ps2control::Reply reply) {
            if (hasArgs(args))
                g_colAim.store(std::atoi(args.c_str()) != 0);
            reply(std::string("ok ") + (g_colAim.load() ? "1" : "0") + " aimed=" + std::to_string(g_colAimCount.load()) +
                  (g_origCol ? "" : " (no hook)"));
        });
        // camatomic [0|1] -> ok <0|1> updates=<n> cut=<n> cut_mouse=<n>: checkpoints deferred while the game's camera update runs
        // (SA_CAM_ATOMIC); updates cut short by a checkpoint, all / while the mouse look held the camera
        ps2control::addCommand("camatomic", [](const std::string &args, ps2control::Reply reply) {
            if (hasArgs(args))
                g_camAtomic.store(std::atoi(args.c_str()) != 0);
            reply(std::string("ok ") + (g_camAtomic.load() ? "1" : "0") + " updates=" + std::to_string(g_camUpdates.load()) +
                  " cut=" + std::to_string(g_camCut.load()) + " cut_mouse=" + std::to_string(g_camCutMine.load()));
        });
        // driveby [on|off] -> ok state=<0 off|1 held by the aim button|2 the cheat's own> starts=<n> ends=<n> task=<0|1> cam=<mode>
        // radio=<next> <previous> opt=<0|1> kind=<0 none|1 gate met|2 placeholder> slot=<active slot> fakes=<n>: the free drive-by
        // (on / off = the "Free drive-by aiming" setting, live) and the wheel radio steps (diagnostics)
        ps2control::addCommand("driveby", [](const std::string &args, ps2control::Reply reply) {
            if (args.find("off") != std::string::npos)
                settings::set("controls.mouse_driveby", 0);
            else if (args.find("on") != std::string::npos)
                settings::set("controls.mouse_driveby", 1);
            uint32_t ped = 0, intel = 0;
            int task = 0;
            if (rd32(kPlayersPed, ped) && inRam(ped, 0x800) && rd32(ped + kPedIntel, intel) && inRam(intel, 0x40))
                for (int i = 0; i < 11; ++i)
                {
                    uint32_t t = 0, vt = 0;
                    if (rd32(intel + 4 + 4 * i, t) && inRam(t, 0x44) && rd32(t, vt) && vt == kDriveByVtbl)
                        task = 1;
                }
            int16_t mode = -1;
            if (g_ram && g_ram[kTheCamera + 0x59u] <= 2)
                std::memcpy(&mode, g_ram + kTheCamera + kCamArray + kCamStride * g_ram[kTheCamera + 0x59u] + kCamMode, 2);
            char buf[220];
            int slot = -1;
            if (rd32(kPlayersPed, ped) && inRam(ped, 0x800))
                slot = g_ram[ped + kPedActiveSlot];
            std::snprintf(buf, sizeof(buf), "ok state=%d starts=%d ends=%d task=%d cam=%d radio=%d %d opt=%d kind=%d slot=%d fakes=%d wsteps=%d",
                          g_dbState.load(), g_dbStarts.load(), g_dbEnds.load(), task, mode, g_radioSteps[0].load(), g_radioSteps[1].load(),
                          driveByOptionOn() ? 1 : 0, driveByWeaponKind(), slot, g_dbFakes.load(), g_carWeaponSteps.load());
            reply(buf);
        });
        // padhold <hex mask of report bits, 0 = release> -> ok: those buttons stay pressed (R1 0800, L1 0400, Circle 2000 ...)
        ps2control::addCommand("padhold", [](const std::string &args, ps2control::Reply reply) {
            g_forceBtns.store(static_cast<uint32_t>(std::strtoul(args.c_str(), nullptr, 16)));
            reply("ok");
        });
        // mouse <dx> <dy> [polls=1] -> ok: counts per pad poll for the next polls (hidden runs have no real mouse)
        // mouse rate <counts/s x> <counts/s y> <ms> -> ok t0=<steady ns>: a mouse at a constant speed, whole counts (CAMFEEL)
        // mouse smooth [on|off|<tau ms, 0 = one camera update>] -> ok smooth=<0|1> tau_ms=<n> dt_ms=<n> updates=<n> wait_ms=<n>:
        // the sub-count smoothing (SA_MOUSE_SMOOTH); wait_ms = the mean extra delay of the counts so far (queue / rate)
        // mouse capture -> ok want=.. captured=.. ... last=<why>@-<ms>,...: the capture state machine (mouse_capture.h; F9 state.txt)
        ps2control::addCommand("mouse", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("capture", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_capMutex);
                return reply("ok " + core::mousecap::captureLine(g_cap, platform::mouseCaptured(), platform::windowFocused(),
                                                        ps2control::gameInputBlocked() || context() == Context::Menu,
                                                        settings::value("controls.mouse_recapture") != 0, sa_clock::nowNs() / 1000000));
            }
            if (args.rfind("smooth", 0) == 0)
            {
                const std::string a = args.substr(6);
                if (a.find("off") != std::string::npos)
                    g_smoothOn.store(0);
                else if (a.find("on") != std::string::npos)
                    g_smoothOn.store(1);
                else if (a.find_first_of("0123456789") != std::string::npos)
                    g_smoothMs.store(std::clamp(static_cast<float>(std::atof(a.c_str())), 0.0f, 50.0f));
                if (a.find("reset") != std::string::npos)
                    g_ms.waitSum = g_ms.inSum = 0.0, g_ms.updates = 0;
                char buf[200];
                const float fixed = g_smoothMs.load();
                std::snprintf(buf, sizeof(buf), "ok smooth=%d tau_ms=%.2f dt_ms=%.2f updates=%llu wait_ms=%.2f", g_smoothOn.load(),
                              fixed > 0.0f ? fixed : std::clamp(g_ms.dtAvg, 1.0f, 10.0f), g_ms.dtAvg,
                              static_cast<unsigned long long>(g_ms.updates), g_ms.inSum > 0.0 ? g_ms.waitSum / g_ms.inSum : 0.0);
                return reply(buf);
            }
            if (args.rfind("rate", 0) == 0)
            {
                float vx = 0, vy = 0, ms = 0;
                if (std::sscanf(args.c_str() + 4, "%f %f %f", &vx, &vy, &ms) < 3)
                    return reply("error usage: mouse rate <counts/s x> <counts/s y> <ms>");
                std::lock_guard<std::mutex> lock(g_injRateMutex);
                const int64_t now = sa_clock::nowNs();
                g_injRate = {ms > 0.0f, vx, vy, now, now + static_cast<int64_t>(ms * 1e6f), 0, 0};
                const int polls = static_cast<int>(ms / 4.0f) + 240; // polls run at least every ~8 ms: hold "in use" past the end
                g_injHold.store(std::max(polls, g_injHold.load()));
                return reply("ok t0=" + std::to_string(now));
            }
            float dx = 0, dy = 0;
            int n = 1;
            if (std::sscanf(args.c_str(), "%f %f %d", &dx, &dy, &n) < 2)
                return reply("error usage: mouse <dx> <dy> [polls]");
            g_injDx.store(dx);
            g_injDy.store(dy);
            g_injFrames.store(std::max(n, 0));
            g_injHold.store(std::max(n, 0) + 240); // the mouse counts as in use for a few seconds (directLook holds the camera)
            reply("ok");
        });
    }

    // [android] No mouse to click with: the camera drag of the on-screen controls (touch_controls.h) is the mouse, wanted
    // whenever the game is played (no menu), so the capture starts without a click. The desktop keeps the click.
#if defined(__ANDROID__)
    constexpr bool kTouchCamera = true;
#else
    constexpr bool kTouchCamera = false;
#endif

    void frame()
    {
        // Esc: let go (it is also Start for the game); a lost focus, the settings menu, the pause menu or the window
        // being hidden: let go; a click in the focused window: capture; [sa] MOUSESTUCK: back by itself when the
        // focus / menu cause ends (mouse_capture.h, controls.mouse_recapture)
        core::mousecap::In in;
        in.hidden = ps2control::hiddenMode();
        in.focused = platform::windowFocused();
        in.menu = ps2control::gameInputBlocked() || context() == Context::Menu;
        in.allowed = !legacyKeymap() && (settings::value("controls.mouse_look") != 0 ||
                                        (context() == Context::Aircraft && settings::value("controls.fly_mouse") != 0));
        in.escPressed = platform::keyPressed(platform::KEY_ESCAPE);
        in.leftPressed = platform::keyPressed(platform::KEY_MOUSE_LEFT);
        in.buttonsHeld = platform::mouseDown(platform::MOUSE_LEFT) || platform::mouseDown(platform::MOUSE_RIGHT);
        in.touchCamera = kTouchCamera;
        in.recapture = settings::value("controls.mouse_recapture") != 0;
        in.nowMs = sa_clock::nowNs() / 1000000;
        std::lock_guard<std::mutex> lock(g_capMutex);
        if (!platform::mouseCaptured() && (platform::keyPressed(platform::KEY_WHEEL_UP) || platform::keyPressed(platform::KEY_WHEEL_DOWN)))
            ++g_cap.wheelIgnored; // the mapper drops the wheel while not captured
        core::mousecap::captureStep(g_cap, in);
        platform::setMouseCaptured(g_cap.want);
    }
}
