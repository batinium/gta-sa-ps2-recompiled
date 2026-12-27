// [sa] SPRINTHOLD: holding the sprint button sprints at the speed of fast tapping, with tapping's use of stamina (controls.sprint_hold,
// env SA_SPRINT_HOLD, docs/CONTROLS.md "Sprinting"). The buttons the game and its scripts read are not touched: only the count of
// taps the game keeps. Works for every device, and for player 2.
#pragma once

class PS2Runtime;

namespace gtasa::sprint
{
    void registerSettings(const char *page);
    void install(PS2Runtime &runtime);
    void stickSprint(bool on); // the left stick's click sprints for player 1 now (sa_controls.cpp): full speed with Tap as well
}
