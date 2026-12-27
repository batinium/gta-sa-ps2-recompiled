// See menu_settings.h.
#include "ui/menu_settings.h"

#include "platform/platform.h"
#include "ui/gametext.h"
#include "ui/prompts_menus.h"
#include "util/settings_rows.h"

namespace ui::menusettings
{
    void registerSize(const std::string &help)
    {
        const settings::Rows menus{"Display", "Menus"};
        // ui/theme.h: the text size of every overlay menu. SA_UI_SCALE: tests
        menus.choice("ui.scale", "Menu size", help,
                     {{"50 %", 50}, {"60 %", 60}, {"70 %", 70}, {"80 %", 80}, {"90 %", 90}, {"100 %", 100},
                      {"110 %", 110}, {"125 %", 125}, {"150 %", 150}, {"175 %", 175}, {"200 %", 200},
                      {"250 %", 250}, {"300 %", 300}},
                     100, "SA_UI_SCALE");

        // [uipolish2] ui/theme.h helpPanel: the focused row's long description beside the menu
        // SA_UI_HELP_PANEL: tests
        menus.toggle("ui.help_panel", "Help panel", "Shows longer help beside the menu.",
                     0, "SA_UI_HELP_PANEL"); // [sa] docs/UX_MENUS.md: one place for the help (was 1; SA_UI_HELP_PANEL=1 brings the card back)
    }

    void registerKeys()
    {
        const settings::Rows keys{"Keyboard & mouse", "Menus"};
        settings::Spec s = keys.spec("controls.menu_key", "Settings menu", "Opens and closes this menu.", settings::Type::Key,
                                     platform::KEY_F2);
        s.group = "keys";
        settings::add(s);

        s = keys.spec("controls.trainer_key", "Trainer menu", "Opens and closes the trainer menu. Insert always does too.",
                      settings::Type::Key, platform::KEY_F5);
        s.group = "keys";
        s.helpExtra = [] { return prompts::trainerMenuOn() ? std::string() : std::string(TR_NOOP("The trainer menu is switched off (General > Interface), so this key does nothing.")); };
        settings::add(s);
    }
}
