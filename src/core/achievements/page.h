// The Achievements page (docs/ACHIEVEMENTS.md "The page", docs/UX_MENUS.md "Achievements page"): the summary, the state of the
// session in one line, the list of the set (badge, title, description, points, progress, date), the filter All / Locked / Unlocked,
// and an Account view (on / off, sign in / out, pop-ups, pop-up sound). Reached from F2's first page ("Achievements") and from F5
// ("Achievements" on the rail): two steps from the game by keyboard, pad or touch. The second place to sign in: a small box with
// the user name and the password (hidden, with a Show button), the same states and messages as the launcher (they come from
// game.h, the one shared module).
//
// The page is an overlay screen like the keyboard map (ui/overlay_exit.h): Esc, B / Circle and Start close it, the header's X too.
// The list draws only the rows in view and loads a badge picture only when its row is in view (a placeholder until it arrives), so
// a set of 300 stays smooth. Every text that came from the website (titles, descriptions, user names) goes through the pop-ups'
// sanitiser (ui::achcard::sanitizeText) before it is measured or drawn.
//
// The PASSWORD: it lives in one fixed buffer of this file, handed to core::achievements::signIn (which wipes it), wiped on every
// path (sign-in, cancel, close, a lost focus) together with the copies Dear ImGui's text widget keeps; it is never logged, never sent
// over the control channel, never written to a settings file. While it is shown in clear text the box is left out of every capture (F8 / F9
// pictures, bug capture, recording): present::setCaptureHiddenList slot 1.
//
// Control channel: `achpage open|close|state|view all|locked|unlocked|account|sel N|scroll F|signin|cancel|dummy|show 0|1`
// (`dummy` types a placeholder "xxxxxxxxx", not a credential, so the masked box can be photographed).
#pragma once

#include "settings/settings.h"

#include <string>

namespace ui::achpage
{
    // Main thread, once per host frame inside the Dear ImGui frame (settings_menu.cpp drawSettingsMenu).
    void draw();
    bool pageShown();          // the page has the keyboard, the pad and the mouse (the game gets no input)
    bool typing();          // a field of the sign-in box has the keyboard: letters are text, the tool keys stay quiet
    void showAchievements(bool fromSettingsMenu); // closing restores the F2 page or search results when true
    void showAchievementsFromTab(const std::string &tab); // F5: closing opens that tab again
    void hideAchievements();
    settings::Spec settingsRow(); // the settings menu's row that opens it
    // Before the control channel starts: the `achpage` command.
    void install();
}
