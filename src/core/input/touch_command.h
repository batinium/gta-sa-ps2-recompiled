// The control channel's `touch` command (tests and problem reports): the on-screen controls' state, synthetic fingers, their settings and the
// layout editor. The verbs are listed in touch_command.cpp. A game that wants it calls install() once at its start.
#pragma once

namespace core::touchcmd
{
    void install();
}
