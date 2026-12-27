// [sa] The rows of F2 > Overrides for San Andreas (the page itself: core/settings/env_page.h).
#include "game/sa_envpage.h"

namespace gtasa::envpage
{
    namespace
    {
        using core::envpage::Kind;
        using core::envpage::Row;

        const std::vector<Row> &rows()
        {
            static const std::vector<Row> r = {
                {"SA_STREAM_CAP", "Memory", "Stream cap",
                 "Limit model streaming by free memory.", Kind::OnOff, {}},
                {"SA_HOST_TEX_DROP", "Memory", "Drop texture pixels",
                 "Free mod texture memory once the graphics card has it.",
                 Kind::OnOff, {}},
                {"SA_TEX_ARENA", "Memory", "Texture arena",
                 "Separate memory for textures.", Kind::OnOff, {}},
                {"SA_TEX_ARENA_STREAM", "Memory", "Arena streaming",
                 "Count texture memory against model streaming.", Kind::OnOff, {}},
                {"SA_MEMPROBE", "Memory", "Memory probe",
                 "Collect memory details for bug reports.",
                 Kind::OnOff, {}},
                {"SA_TXD_DEDUPE", "Slots and lists", "Dedupe texture dictionaries",
                 "Reuse identical texture files to save slots.", Kind::OnOff, {}},
                {"SA_NEWIDS_TXD_SHARE", "Slots and lists", "Shared object dictionary",
                 "New mod objects share texture slots.", Kind::OnOff, {}},
                {"SA_ALPHA_EXTRA", "Slots and lists", "Extra alpha lists",
                 "Longer draw lists for busy city areas.", Kind::OnOff, {}},
                {"SA_MODDRAW_BUDGET_AUTO", "Mod drawing", "Budget follows RAM",
                 "Size mod model memory to this computer.", Kind::OnOff, {}},
                {"SA_MODDRAW_BUDGET_MB", "Mod drawing", "Budget in MB",
                 "Fixed memory for mod models, in MB.", Kind::Number,
                 {768, 1536, 2048, 4096, 8192}},
                {"SA_MODDRAW_WORKERS", "Mod drawing", "Loader threads",
                 "How many threads load mod models.", Kind::Number,
                 {1, 2, 3, 4, 6, 8}},
                {"SA_MODDRAW_MATLIT", "Mod drawing", "Vehicle lighting",
                 "Better lighting on HD vehicle parts.", Kind::OnOff, {}},
                {"SA_MODDRAW_CHASSIS_VLO", "Mod drawing", "Vehicle far chassis",
                 "Draw the low detail chassis of HD vehicles.", Kind::OnOff, {}},
                {"SA_MODDRAW_ENV_TME", "Mod drawing", "Vehicle env texture fix",
                 "Fixes dark bonnets and doors on some HD cars.",
                 Kind::OnOff, {}},
                {"SA_MENU_COMPACT", "Menus", "Compact menus",
                 "Smaller menus on short screens.", Kind::OnOff, {}},
            };
            return r;
        }
    }

    void registerSettings(const std::filesystem::path &envFile) { core::envpage::registerSettings(envFile, rows()); }
}
