// See ui_font.h. The font file is launcher/fonts/Inter-Regular.ttf (Inter 4.001, SIL Open
// Font License 1.1; THIRD_PARTY_NOTICES.md), embedded by embed_font.cmake.
#include "platform/ui_font.h"

#include "imgui.h"

#include <cstdio>

#include "ui_font_inter.inc"

namespace platform
{
    void installUiFont()
    {
        if (!ImGui::GetCurrentContext())
            return;
        ImGuiIO &io = ImGui::GetIO();
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false; // the array is static
        cfg.OversampleH = 2;              // sub-pixel placement along a line; no hinting (stb_truetype has none)
        cfg.OversampleV = 1;
        cfg.PixelSnapH = false;           // fractional advances: sizes scale smoothly
        cfg.RasterizerMultiply = 1.12f;   // a touch heavier: light text on the dark panels stays solid at small sizes
        ImFont *font = nullptr;
#if SA_UI_FONT_EMBEDDED
        std::snprintf(cfg.Name, sizeof cfg.Name, "Inter");
        font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char *>(kUiFont), static_cast<int>(sizeof kUiFont), 0.0f, &cfg);
#endif
        if (!font)
        {
            ImFontConfig vec;
            vec.PixelSnapH = false;
            font = io.Fonts->AddFontDefaultVector(&vec);
        }
        if (font)
            io.FontDefault = font;
        std::fprintf(stderr, "[ui] font: %s\n", font ? font->GetDebugName() : "Dear ImGui's default");
    }
}
