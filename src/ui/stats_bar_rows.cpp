// The rows of the frame rate strip (stats_bar.h), without its drawing: tools/bully_settings_check.py builds this too.
#include "ui/stats_bar.h"

namespace ui::statsbar
{
    void registerSettings(const settings::Rows &at, bool detailed)
    {
        at.choice(kCorner, TR_NOOP("Show frame rate"),
                  TR_NOOP("A small line that shows how many pictures you see each second. If buttons or the game's own display are in its place, it moves to the next free place."),
                  {{"Off", Off}, {"Top left", TopLeft}, {"Top right", TopRight}, {"Bottom left", BottomLeft}, {"Bottom right", BottomRight}, {"Top centre", TopCentre}},
                  Off, "SA_FPS_COUNTER");
        at.choice(kStyle, TR_NOOP("What it shows"),
                  TR_NOOP("Simple: the frame rate. Detailed: also how long a frame takes and the longest one, on a phone how hot it is and its battery, and "
                          "with frame generation the game's real frame rate."),
                  {{"Simple", 0}, {"Detailed", 1}}, detailed ? 1 : 0, "SA_FPS_COUNTER_STYLE");
        at.choice(kSize, TR_NOOP("Size"), TR_NOOP("How large the frame rate is written."), {{"Small", Small}, {"Medium", Medium}, {"Large", Large}}, Medium,
                  "SA_FPS_COUNTER_SIZE");
    }
}
