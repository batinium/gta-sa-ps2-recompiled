// [shared] Picture settings. Each game supplies the page and retains its own defaults where needed.
#pragma once

namespace settings
{
    struct Rows;
    struct Spec;
}

namespace core::display::rows
{
    // CRT filter and strength, with the same keys and live renderer callbacks on every port.
    void crtFilter(const settings::Rows &page, const char *lookEnv = "", const char *strengthEnv = "");
#if defined(__APPLE__)
    void macColour(const settings::Rows &page, const char *env = "");
#endif
    // display.vsync "V-sync" (SA_VSYNC): Off, On, Off with tearing for a VRR screen; applies at once (present::setPresentMode)
    settings::Spec vsync(const settings::Rows &page, int def);
    // display.aniso "Texture detail" (PS2X_HW_ANISO): bilinear or anisotropic 2x .. 16x; its default from the look table
    // (settings/look.h setDefaults); applies at once
    settings::Spec textureDetail(const settings::Rows &page);
    // [shared] graphics.dither "Dithering" (SA_DISPLAY_DITHER): Off, Smooth (the default), PS2 pattern; its default and variable from the look
    // table (settings/look.h); applies at once (gsHwSetDither). The 16-bit display frame's dither and 5-bit truncation, as the GS did it
    settings::Spec dithering(const settings::Rows &page);
}
