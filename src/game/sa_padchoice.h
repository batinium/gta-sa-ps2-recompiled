// [sa] PADASSIGN: the player's choice of which connected controller plays player 1 / player 2 and which are ignored
// (platform/pad_assign.h decides, platform::setGamepadChoices applies; docs/CONTROLS.md "Which controller is which
// player"). F2 > Controllers > "Which controller": one row per connected controller (Auto / Player 1 / Player 2 /
// Ignored) and Forget. Kept in sa.ini as the state line `controls.pad_choices` (a stable id per controller: vendor:product
// and name). Control channel: `pads` (list), `pads set <n> p1|p2|ignore|auto`, `pads forget`, `pads choices <text>`.
#pragma once

namespace gtasa::padchoice
{
    void registerSettings(); // main thread, with the other add()s (after the Two players rows)
    void install();          // main thread: the `pads` command
    void frame();            // main thread, each host frame: the saved choices at the first frame, the rows' names, saving
}
