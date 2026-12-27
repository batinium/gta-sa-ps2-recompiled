// [sa] See sa_screen2.h.
#include "game/sa_screen2.h"

#include "game/sa_hud.h"
#include "game/sa_hudplace.h"
#include "game/sa_quicksave.h"
#include "ui/gametext.h"
#include "ui/prompts_menus.h"
#include "util/settings_rows.h" // TR_NOOP

namespace gtasa::screen2
{
    void registerSettings()
    {
        // the parts are the blocks of the HUD layout, in its order (hud::setSecondScreen). Their boxes, with what reaches over the edges (the
        // blips on the radar's rim, the widest money), make up the cluster's 480..622 x 12..134
        static_assert(hudplace::Radar == 0 && hudplace::Weapon == 1 && hudplace::Bars == 2 && hudplace::Clock == 3 && hudplace::Money == 4 && hudplace::Wanted == 5);
        ui::secondpage::Game g;
        g.parts = {{"radar", TR_NOOP("Minimap there"), 0, {26.0f, 330.0f, 148.0f, 440.0f}},
                   {"weapon", TR_NOOP("Weapon there"), 1, {492.0f, 12.0f, 549.0f, 77.0f}},
                   {"bars", TR_NOOP("Health bars there"), 1, {494.0f, 39.0f, 613.0f, 85.0f}},
                   {"clock", TR_NOOP("Clock there"), 1, {540.0f, 12.0f, 622.0f, 48.0f}},
                   {"money", TR_NOOP("Money there"), 1, {480.0f, 76.0f, 622.0f, 109.0f}},
                   {"wanted", TR_NOOP("Wanted level there"), 1, {480.0f, 100.0f, 622.0f, 134.0f}}};
        g.buttons = ui::secondpage::usualButtons(&ui::prompts::trainerMenuOn, &quicksave::save, &quicksave::loadNewest, &quicksave::inUse);
        g.overlays = {"settings", "trainer", "modbay", "keymap", "textform", "achievements", "multiplayer", "saves", "report"};
        g.taken = &hud::setSecondScreen;
        ui::secondpage::setGameParts(std::move(g));
        ui::secondpage::registerSettings();
    }
}
