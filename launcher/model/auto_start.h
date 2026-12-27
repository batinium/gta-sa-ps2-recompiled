// A launcher opening can make one automatic play decision. Setup and updates never re-arm it.
#pragma once

namespace launcher::autostart
{
    enum class Action { Wait, Skip, Play };

    class Once
    {
        bool decided = false;

      public:
        Action consider(bool allowed, bool enabled, bool checking, bool ready)
        {
            if (decided)
                return Action::Skip;
            if (!allowed || !enabled)
            {
                decided = true;
                return Action::Skip;
            }
            if (checking)
                return Action::Wait;
            decided = true;
            return ready ? Action::Play : Action::Skip;
        }
    };
}
