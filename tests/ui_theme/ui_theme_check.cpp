// The overlay menus' text size rule (src/ui/theme_size.h) on the screens it is meant for: run by tools/ui_theme_check.py.
#include "ui/theme_size.h"
#include "ui/theme_colors.h"
#include <algorithm>
#include <cmath>

#include <cstdio>

namespace
{
    int g_checks = 0, g_fails = 0;
    void check(bool ok, const char *what, float got)
    {
        ++g_checks;
        if (!ok)
        {
            ++g_fails;
            std::printf("FAIL %s (got %.2f)\n", what, got);
        }
    }
    double overlayLuminance(unsigned rgb)
    {
        auto channel = [](unsigned n) {
            const double x = n / 255.0;
            return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel((rgb >> 16) & 255) + 0.7152 * channel((rgb >> 8) & 255) + 0.0722 * channel(rgb & 255);
    }
    double overlayContrast(unsigned a, unsigned b)
    {
        const double x = overlayLuminance(a), y = overlayLuminance(b);
        return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
    }
    // Inter's em in millimetres for a line size in UI coordinates
    float emMm(float size, float dpi) { return size / 1.21f / dpi * 25.4f; }
}

int main()
{
    using namespace ui::theme;
    // a phone held sideways, 2420 x 1080 pixels at about 400 ppi (Android: UI coordinates are pixels)
    const Sizes phone = chooseSizes({1080.0f, 400.0f, true, 100, 1.0f});
    check(emMm(phone.body, 400.0f) >= 1.75f, "phone: em at least 1.75 mm", emMm(phone.body, 400.0f));
    check(phone.body <= 1080.0f / 13.0f, "phone: a few rows fit", phone.body);
    // a foldable's inner screen, 2172 x 2352 at about 372 ppi
    const Sizes fold = chooseSizes({2352.0f, 372.0f, true, 100, 1.0f});
    check(emMm(fold.body, 372.0f) >= 1.75f, "fold: em at least 1.75 mm", emMm(fold.body, 372.0f));
    // an iPad Pro 12.9 (1366 x 1024 points; the platform says 160 per inch, really 132)
    const Sizes ipad = chooseSizes({1024.0f, 160.0f, true, 100, 0.5f});
    check(emMm(ipad.body, 132.0f) >= 1.75f, "iPad: em at least 1.75 mm", emMm(ipad.body, 132.0f));
    check(ipad.body * 2.0f == static_cast<float>(static_cast<int>(ipad.body * 2.0f)), "iPad: whole pixels", ipad.body);
    // computers: in step with the window, never under 15 points
    const Sizes desk = chooseSizes({896.0f, 160.0f, false, 100, 0.5f});
    check(desk.body >= 15.0f && desk.body >= 896.0f / 58.0f - 0.5f, "1280x896 window: >= h / 58", desk.body);
    const Sizes small = chooseSizes({448.0f, 96.0f, false, 100, 1.0f});
    check(small.body >= 15.0f, "small window: at least 15", small.body);
    // ui.scale
    const Sizes big = chooseSizes({896.0f, 160.0f, false, 150, 0.5f});
    check(big.body > desk.body * 1.4f && big.scale == 1.5f, "150 %", big.body);
    const Sizes less = chooseSizes({896.0f, 160.0f, false, 75, 0.5f});
    check(less.body < desk.body * 0.9f, "75 %", less.body);
    const Sizes half = chooseSizes({896.0f, 160.0f, false, 50, 0.5f});
    check(half.body >= 8.0f && half.body < less.body && less.body < desk.body, "50 % < 75 % < 100 %", half.body);
    // a size set live is a different size at once (the menus read it every frame)
    check(chooseSizes({896.0f, 160.0f, false, 115, 0.5f}).body > chooseSizes({896.0f, 160.0f, false, 100, 0.5f}).body, "115 % > 100 %", 0.0f);
    const Sizes huge = chooseSizes({540.0f, 160.0f, false, 300, 1.0f});
    check(huge.body <= 540.0f / 13.0f + 0.5f, "300 % on a small window: capped so rows fit", huge.body);
    const Sizes odd = chooseSizes({896.0f, 160.0f, false, 7, 0.5f});
    check(odd.scale == 1.0f, "an unknown ui.scale is 100 %", odd.scale);
    for (std::size_t i = 0; i < std::size(kTitleAccents); ++i)
    {
        const auto &color = kTitleAccents[i];
        check(titleAccentIndex(color.id) == i, "title accent resolves", float(i));
        for (const unsigned ink : {color.accent, color.highlight})
        {
            const double onPanel = overlayContrast(ink, kOverlayPanelRgb);
            const double onControl = overlayContrast(ink, kOverlayControlRgb);
            const double onFill = overlayContrast(ink, color.onAccent);
            check(onPanel >= 4.5, "accent on panel >= 4.5:1", float(onPanel));
            check(onControl >= 4.5, "accent on control >= 4.5:1", float(onControl));
            check(onFill >= 4.5, "text on accent >= 4.5:1", float(onFill));
        }
        for (std::size_t j = 0; j < i; ++j)
            check(color.accent != kTitleAccents[j].accent, "distinct title accents", float(i));
    }
    check(titleAccentIndex("unknown") == 0, "unknown title uses sunset", 0.0f);
    // the derived sizes
    check(desk.small < desk.body && desk.title > desk.body, "small < body < title", desk.small);
    std::printf("ui theme check: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
