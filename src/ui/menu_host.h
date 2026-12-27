// What the settings menu (ui/settings_menu.cpp) asks of the game it is in. Each game defines these once: San Andreas in
// game/sa_menu_host.cpp, Bully in games/bully/menu_host.cpp. Main thread.
#pragma once

#include "settings/settings.h"

#include <string>
#include <vector>

namespace ui::host
{
    void say(const std::string &text); // a toast (ui/toast.h); the text may be a tagged one (ui/gametext.h)
    void drawOthers();                 // the game's other menus, pages and messages, before the settings menu
    bool othersOpen();                 // one of them is open and the game gets no input
    bool typing();                     // text goes into one of them: no shortcuts
    bool onSecondScreen();             // the menus belong on the second screen now (platform/second_screen.h)
    // The first page's "Session" group: these rows, then Exit.
    std::vector<const settings::Spec *> sessionRows();
    const char *exitHelp(bool launcher); // what Exit does here; launcher: the launcher comes back
    // The game's tab menu (F5) open at `tab` again: a page opened from that tab (ui/row_page.h showFromTab) goes back there when it closes.
    void returnToTab(const std::string &tab);
}
