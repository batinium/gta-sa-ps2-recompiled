// [sa] See sa_touch.h.
#include "game/sa_touch.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_debugcap.h"
#include "game/sa_diag.h"
#include "game/sa_keymap_view.h"
#include "core/achievements/page.h"
#include "core/input/touch_command.h"
#include "core/net/multiplayer_page.h"
#include "ui/saves_page.h"
#include "game/sa_controls.h"
#include "game/sa_modmgr.h"
#include "game/sa_net.h"
#include "game/sa_net_create.h"
#include "game/sa_sceneskip.h"
#include "game/sa_timing.h"
#include "game/sa_trainer.h"
#include "ui/prompts_menus.h"
#include "ui/touch_settings.h"
#include "platform/platform.h"
#include "platform/touch/touch.h"
#include "platform/touch/weapon_icon.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "ui/settings_menu.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace gtasa::touchui
{
    namespace
    {
        // what CJ holds (eWeaponType); what is not here: the fist
        constexpr touch::WeaponIcon kWeaponIcons[] = {
            {1, 1, "fire_knuckles"}, {3, 3, "fire_baton"}, {4, 4, "fire_knife"}, {6, 6, "fire_shovel"}, {8, 8, "fire_katana"}, {9, 9, "fire_chainsaw"},
            {14, 14, "fire_flowers"}, {2, 15, "fire_melee"}, {16, 16, "fire_thrown"}, {17, 17, "fire_gas"}, {18, 18, "fire_molotov"},
            {22, 24, "fire_gun"}, {25, 27, "fire_shotgun"}, {28, 29, "fire_smg"}, {32, 32, "fire_smg"}, {30, 31, "fire_rifle"}, {33, 34, "fire_sniper"},
            {35, 36, "fire_heavy"}, {37, 37, "fire_flame"}, {38, 38, "fire_minigun"}, {39, 39, "fire_dynamite"}, {40, 40, "fire_detonator"},
            {41, 41, "fire_spray"}, {42, 42, "fire_extinguisher"}, {43, 43, "fire_camera"}, {44, 45, "fire_goggles"}, {46, 46, "fire_parachute"}};
    }

    void registerSettings()
    {
        ui::touchsettings::registerSettings([](const settings::Rows &cameraDrag) {
            // [sa] TOUCHCAM: a plain sa.ini setting (the camera is the game's, not the controls' layout); read by sa_controls.cpp
            const settings::Spec s = cameraDrag.spec("touch.cam_follow", "Camera follows the player",
                                "The camera swings behind you while walking, as on the PS2.",
                                settings::Type::Toggle, 0, "SA_TOUCH_CAM_FOLLOW");
            settings::add(s);
        });
    }

    // [exit] Once, on a device whose primary input is touch: where the settings and the layout editor are. Kept in sa.ini's state
    // (never in a test run unless SA_TOUCH_HINT=1 asks).
    static void firstRunHint()
    {
        static int frames = 0;
        static bool done = false;
        const bool forced = sa_env::is1("SA_TOUCH_HINT"); // a test, or a desktop player who wants to see it
        if (done || (!touch::touchPrimary() && !forced))
            return;
        if (ps2control::hiddenMode() && !forced)
        {
            done = true;
            return;
        }
        if (!forced && !settings::state("touch.hint_seen").empty())
        {
            done = true;
            return;
        }
        const controls::Context c = controls::context();
        if (c == controls::Context::Menu || ps2control::gameInputBlocked() || touch::editing())
            return;
        if (++frames < 600) // about ten seconds of play first
            return;
        done = true;
        trainer::notify("Tap the gear at the top for settings. Customize screen moves the buttons.");
        std::fprintf(stderr, "[touch] first-run hint shown\n");
        if (!forced)
            settings::setState({{"touch.hint_seen", "1"}});
    }

    void frame()
    {
        using controls::Context;
        ui::touchsettings::frame();
        firstRunHint();
        controls::setTouchDragLook(touch::settings().look); // [sa] TOUCHCAM: the pad poll reads it there
        touch::GameState g;
        g.game = true;
        switch (controls::context())
        {
        case Context::Car: g.context = touch::GameContext::Car; break;
        case Context::Bike: g.context = sa_env::defaultOn("SA_TOUCH_BICYCLE") && controls::bicycle() ? touch::GameContext::Bicycle : touch::GameContext::Bike; break; // [sa] pedal bikes have no burnout
        case Context::Boat: g.context = touch::GameContext::Boat; break;
        case Context::Aircraft: g.context = touch::GameContext::Aircraft; break;
        case Context::Menu: g.context = touch::GameContext::Menu; break;
        default: g.context = touch::GameContext::OnFoot; break;
        }
        // [sa] the lowrider contest and dancing: only the buttons that work there (layouts/default.json "hop", "dance")
        static const bool gamesOn = sa_env::defaultOn("SA_TOUCH_GAMES");
        // [sa] TOUCHSKIP: a cutscene, a scripted scene or a boot movie that Cross skips: the Skip button ("scene"). SA_TOUCH_SKIP=0: the buttons
        // for walking or driving stay
        static const bool skipOn = sa_env::defaultOn("SA_TOUCH_SKIP");
        const bool skip = skipOn && controls::sceneSkippable();
        const bool fast = skipOn && !skip && sceneskip::sceneKind() == sceneskip::Kind::Fast; // the game has no skip: it can run faster
        const bool runningFast = fast && sceneskip::fast();
        g.layoutContext = skip ? "scene" : fast ? (runningFast ? "scene_fast_active" : "scene_fast") : !gamesOn ? nullptr : timing::hopWantsStick() ? "hop" : timing::danceRuns() ? "dance" : nullptr;
        g.layoutFallback = runningFast ? "scene_fast" : nullptr;
        g.fast = runningFast;
        g.weaponIcon = touch::weaponIcon(kWeaponIcons, controls::weaponInHand());
        g.vehicleNear = controls::vehicleNear();
        g.settingsMenu = ui::settingsMenuOpen();
        // the trainer, Mod Bay or CLEO list: their rows take the fingers (no stick / camera drag under them), the menu buttons show
        g.trainer = trainer::panelOpen() || modmgr::isOpen() || diag::pageOpen() || keymap::view::pageIsOpen() || ui::achpage::pageShown() || ui::mppage::multiplayerShown() || ui::savespage::savesShown() || net::create::createShown(); // [exit] the report page too: its X is a tap
        g.trainerMenu = ui::prompts::trainerMenuOn(); // [sa] off: no trainer button in the top row
        g.multiplayer = net::withOthers(); // [sa] the button to the Multiplayer page
        g.inputBlocked = ps2control::gameInputBlocked() || debugcap::popupOpen(); // [sa] the Debug capture window takes the fingers
        g.pictureAspect = present::displayAspect(true);
        // the mouse look's radians per count (sa_controls: 0.0005 x Mouse sensitivity): the drag turns by its own setting
        g.lookRadPerCount = 0.0005f * static_cast<float>(std::clamp(settings::value("controls.mouse_sens"), 1, 20));
        touch::setGameState(g);
    }

    void install(PS2Runtime &)
    {
        ui::touchsettings::install();
        core::touchcmd::install();
    }
}
