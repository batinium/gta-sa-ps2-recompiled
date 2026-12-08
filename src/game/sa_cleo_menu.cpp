// [sa] Whether the CLEO tab of the trainer menu is on (SA_CLEO_MENU=0 removes it). The tab's rows are in sa_menu_tabs.cpp; the
// separate F7 script list that stood here was removed.
#include "game/sa_cleo.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

namespace gtasa::cleo
{
    bool menuEnabled()
    {
        return enabled() && sa_env::defaultOn("SA_CLEO_MENU");
    }
}
