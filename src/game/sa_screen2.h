// [sa] The second screen of a two-screen handheld (docs/ANDROID.md "A second screen"): what San Andreas has for it. The page itself, its
// settings, the test display and the `screen2` command are every game's: ui/second_screen_page.h.
#pragma once

#include "ui/second_screen_page.h"

namespace gtasa::screen2
{
    void registerSettings(); // Display > Second screen, with San Andreas' parts and buttons
    using ui::secondpage::frame;
    using ui::secondpage::install;
    using ui::secondpage::menusThere;
}
