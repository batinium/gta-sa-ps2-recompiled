// The UI font that travels inside the launcher (docs/LAUNCHER.md, "A bundled font"): Inter, SIL Open Font License 1.1
// (THIRD_PARTY_NOTICES.md), the file the game's menus use. A desktop finds its text font installed; a phone has no
// fontconfig (Android) or no say over the system font (a stable look), so its launcher carries one. Null when the build
// does not bundle it (LAUNCHER_BUNDLED_FONT=OFF, the desktop's default).
#pragma once

#include <cstddef>

namespace core
{
    // the TrueType file's bytes, valid for the whole run; null and 0 without a bundled font
    const unsigned char *bundledUiFont(size_t &size);
}
