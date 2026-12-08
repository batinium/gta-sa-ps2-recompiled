// The overlay UI's font (menus, toasts, the touch controls' labels): Inter, compiled in, set as Dear ImGui's default
// font. Dear ImGui (1.92) rasterises it on demand at each size the UI draws, times the window's pixel density, so text
// is drawn at the screen's own pixels at any menu size.
#pragma once

namespace platform
{
    // After ImGui::CreateContext (platform::init). Falls back to Dear ImGui's scalable default font without Inter.
    void installUiFont();
}
