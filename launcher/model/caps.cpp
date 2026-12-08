#include "caps.h"

namespace launcher
{
    namespace
    {
        Caps g_caps;
    }

    const Caps &caps() { return g_caps; }

    void setCaps(const Caps &c) { g_caps = c; }

    bool capsByName(std::string_view name, Caps &out)
    {
        if (name == "desktop")
            out = Caps::desktop();
        else if (name == "mobile")
            out = Caps::mobile();
        else if (name == "ios")
            out = Caps::ios();
        else
            return false;
        return true;
    }
}
