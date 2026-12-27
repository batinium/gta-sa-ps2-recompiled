// [sa] STEADYCAM: the Steady camera row (steady_camera.h)
#include "core/input/steady_camera.h"

#include "settings/settings.h"
#include "util/settings_rows.h"

namespace core::steadycam
{
    void registerSettings(const std::string &page)
    {
        settings::Rows{page, "Camera"}.toggle(kKey, TR_NOOP("Steady camera"),
                                              TR_NOOP("For motion sickness: the camera turns only when you turn it. Cutscenes are unchanged."),
                                              0, "SA_STEADY_CAMERA");
    }

    bool holdsView() { return settings::value(kKey) != 0; }
}
