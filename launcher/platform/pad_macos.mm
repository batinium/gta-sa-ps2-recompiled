// pad.h on a Mac: Apple's GameController framework (it only answers while our window is in front).
#include "pad.h"

#import <GameController/GameController.h>

namespace platform::pad
{
    unsigned gameControllerButtons()
    {
        unsigned out = 0;
        for (GCController *c in [GCController controllers])
        {
            GCExtendedGamepad *g = c.extendedGamepad;
            if (!g)
                continue;
            for (GCControllerDirectionPad *d in @[ g.dpad, g.leftThumbstick ])
                out |= (d.yAxis.value > 0.6f ? kUp : d.yAxis.value < -0.6f ? kDown : 0u) |
                       (d.xAxis.value < -0.6f ? kLeft : d.xAxis.value > 0.6f ? kRight : 0u);
            out |= (g.buttonA.pressed ? kA : 0u) | (g.buttonB.pressed ? kB : 0u) | (g.leftShoulder.pressed ? kPrevious : 0u) |
                   (g.rightShoulder.pressed ? kNext : 0u);
        }
        return out;
    }
}
