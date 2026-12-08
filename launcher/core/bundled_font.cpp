// See bundled_font.h. The bytes come from the repository's font file through the same CMake script the game uses
// (src/platform/embed_font.cmake), generated into the build folder as launcher_font_inter.inc.
#include "core/bundled_font.h"

#ifndef SA_LAUNCHER_NO_BUNDLED_FONT
#include "launcher_font_inter.inc"
#endif

namespace core
{
    const unsigned char *bundledUiFont(size_t &size)
    {
#ifndef SA_LAUNCHER_NO_BUNDLED_FONT
#if SA_UI_FONT_EMBEDDED
        size = sizeof(kUiFont);
        return kUiFont;
#endif
#endif
        size = 0;
        return nullptr;
    }
}
