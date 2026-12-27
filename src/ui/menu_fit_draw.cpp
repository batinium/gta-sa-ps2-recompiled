// See menu_fit.h: the switches (settings) and the screen as the menus see it this frame (the theme's safe area, the game
// picture, touch mode).
#include "ui/menu_fit.h"

#include "platform/second_screen.h" // [sa] no game picture there to sit under
#include "util/env.h"
#include "util/settings_rows.h"

#include "render/presenter.h"
#include "ui/menu_touch.h"
#include "ui/theme.h"

#include "imgui.h"

#include <cmath>

namespace ui::menufit
{
    namespace
    {
        int g_style = -1, g_sheet = -1, g_help = -1; // setForTests: -1 = the setting
    } // namespace

    Style style()
    {
        const int v = g_style >= 0 ? g_style : settings::value("ui.menu_fit");
        return v == 1 ? Style::Roomy : Style::Compact;
    }
    bool sheetOn() { return g_sheet >= 0 ? g_sheet != 0 : settings::value("ui.menu_sheet") != 0; }
    bool responsiveOn()
    {
        static const bool on = sa_env::defaultOn("PS2X_UI_RESPONSIVE");
        return on;
    }
    bool helpPanelOn() { return g_help >= 0 ? g_help != 0 : settings::value("ui.help_panel") != 0; }
    bool tuneChipsOn() { return settings::value("ui.tune_chips") != 0; }
    bool railCloseOn()
    {
        static const bool on = sa_env::defaultOn("SA_MENU_RAIL_X");
        return on;
    }
    bool f2FitOn()
    {
        static const bool on = sa_env::defaultOn("SA_F2_FIT");
        return on;
    }
    bool fitFullOn()
    {
        static const bool on = sa_env::defaultOn("SA_MENU_FIT_FULL");
        return on;
    }
    bool rowsFirstOn()
    {
        static const bool on = sa_env::defaultOn("SA_MENU_ROWS_FIRST");
        return on;
    }
    void setForTests(int st, int sheet, int helpPanel)
    {
        g_style = st;
        g_sheet = sheet;
        g_help = helpPanel;
    }

    void registerSettings(bool tuningGarage)
    {
        const settings::Rows menus{"Display", "Menus"};
        menus.choice("ui.menu_fit", "Menu rows", "Compact fits more rows. Roomy spaces them out.",
                     {{"Roomy", 1}, {"Compact", 2}}, 2, "SA_MENU_FIT");
        menus.toggle("ui.menu_sheet", "Bottom sheet on phones", "On an upright phone, menus sit under the game picture.",
                     1, "SA_MENU_SHEET");
        if (tuningGarage)
            menus.toggle("ui.tune_chips", "Tuning categories", "The tuning garage shows one category at a time.", 1, "SA_TUNE_CHIPS");
    }

    float widthUnit(float fs) { return touchmenu::touchMode() ? std::max(fs, touchmenu::targetSize() / 2.6f) : fs; }

    Screen screenNow()
    {
        const theme::Metrics &m = theme::metrics();
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        Screen s;
        s.x0 = m.x0;
        s.y0 = m.y0;
        s.x1 = m.x1;
        s.y1 = m.y1;
        s.vpY0 = vp->Pos.y;
        s.topInset = touchmenu::topInset();
        s.touch = touchmenu::touchMode();
        s.target = s.touch ? touchmenu::targetSize() : 0.0f;
        s.responsive = responsiveOn();
        const float a = present::displayAspect(true);
        float px = 0.0f, py = 0.0f, pw = vp->Size.x, ph = vp->Size.y;
        present::fitRect(a, a, vp->Size.x, vp->Size.y, px, py, pw, ph);
        s.picX0 = vp->Pos.x + px;
        s.picX1 = s.picX0 + pw;
        s.picY1 = vp->Pos.y + py + ph;
        return s;
    }

    Box placeNow(float fs)
    {
        const Screen s = screenNow();
        if (!platform::second::inScope())
            return placeFor(s, fs, sheetOn());
        const float margin = std::round(fs * 0.3f);
        return {Place::Full, s.x0 + margin, s.y0 + margin, s.x1 - margin, s.y1 - margin};
    }
}
