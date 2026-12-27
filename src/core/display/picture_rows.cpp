// See picture_rows.h.
#include "core/display/picture_rows.h"

#include "render/presenter.h"
#include "render/crt.h"
#include "rhi/rhi.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/gs/gs_hw_host.h" // gsHwSetDither
#include "settings/look.h"
#include "settings/settings.h"
#include "util/settings_rows.h"

#include <string>

namespace core::display::rows
{
    void crtFilter(const settings::Rows &page, const char *lookEnv, const char *strengthEnv)
    {
        page.choice("graphics.crt_filter", "CRT filter", "Makes the game look like it does on an old TV. Menus stay sharp.",
                    {{"Off", 0}, {"Scan lines", 1}, {"Flat TV", 2}, {"Curved TV", 3}}, 0, lookEnv,
                    [](int v) { render::crt::setLook(v); });
        settings::Spec s = page.spec("graphics.filter_strength", "Filter strength", "How strong the filter is. 0 % looks like Off.",
                                    settings::Type::Integer, 100, strengthEnv);
        s.min = 0;
        s.max = 100;
        s.format = "%d%%";
        s.onChange = [](int v) { render::crt::setStrength(v / 100.0f); };
        s.locked = [] { return settings::value("graphics.crt_filter") == 0; };
        s.lockedValueFn = [] { return settings::value("graphics.filter_strength"); };
        s.lockedNote = "Switch a filter on first.";
        settings::add(s);
    }

#if defined(__APPLE__)
    void macColour(const settings::Rows &page, const char *env)
    {
        // The Metal layer can show the console's values directly or tag them as sRGB.
        page.choice("display.colour", "Mac colour", "Vivid shows the console's colours as they are. sRGB matches a standard monitor.",
                    {{"sRGB", 0}, {"Vivid (as PCSX2)", 1}}, 1, env,
                    [](int v) { rhi::tuning().displayNative.store(v != 0 ? 1 : 0, std::memory_order_relaxed); });
    }
#endif

    settings::Spec vsync(const settings::Rows &page, int def)
    {
        settings::Spec s = page.spec("display.vsync", "V-sync", "On avoids tearing. Off has less input delay.", settings::Type::Choice, def, "SA_VSYNC");
        s.choices = {{"Off", 0}, {"On", 1}, {"Off, allow tearing (VRR)", 2}};
        s.onChange = [](int v) { present::setPresentMode(v); };
        return s;
    }

    settings::Spec textureDetail(const settings::Rows &page)
    {
        settings::Spec s = page.spec("display.aniso", "Texture detail", "Keeps roads and walls sharp at a distance.", settings::Type::Choice);
        s.choices = {{"Bilinear (original)", 0}, {"Anisotropic 2x", 2}, {"Anisotropic 4x", 4}, {"Anisotropic 8x", 8}, {"Anisotropic 16x", 16}};
        settings::look::setDefaults(s); // the value and its variable (PS2X_HW_ANISO)
        // the renderer's live value only: written into PS2X_HW_ANISO it would lock the row at a later settings::load (an environment value)
        s.onChange = [](int v) { gsHwSetAnisotropy(v); };
        return s;
    }

    settings::Spec dithering(const settings::Rows &page)
    {
        settings::Spec s = page.spec("graphics.dither", "Dithering",
                                     "The PS2 drew its picture with a fine dot pattern. PS2 pattern shows it as the console did; Smooth keeps the same "
                                     "colours without the dots.",
                                     settings::Type::Choice);
        s.choices = {{"Off", 0}, {"Smooth", 2}, {"PS2 pattern", 1}};
        settings::look::setDefaults(s); // the value and its variable (SA_DISPLAY_DITHER, which also wins inside the renderer)
        s.onChange = [](int v) { gsHwSetDither(v); };
        return s;
    }
}
