// DiscTailor's cross-title save catalogue. These are the same card identifiers,
// phone folders and slot formats the individual launchers use.
#pragma once
#include <cstddef>

namespace core::cards
{
    struct Title
    {
        const char *id, *title, *project, *data, *prefix, *folder, *archive;
        std::size_t size; // zero uses the default BLOCK save format
        const char *tag, *quickMark;
    };

    inline constexpr Title sanAndreas{"sa", "San Andreas", "sa", "userdata", "BASLUS-20946", "BASLUS-20946GTA50000", "GTASA", 0, "", nullptr};
    inline constexpr Title liberty{"lcs", "Liberty City Stories", "stories", "userdata-lcs", "BASLUS-21423", "BASLUS-21423GTA30001", "GTALCS", 102400, "SIMP", "\nLCS-QUICKSAVE 1\n"};
    inline constexpr Title vice{"vcs", "Vice City Stories", "stories", "userdata", "BASLUS-21590", "BASLUS-21590GTA40001", "GTAVCS", 98304, "SIMP", "\nVCS-QUICKSAVE 1\n"};
    inline constexpr const Title *all[] = {&sanAndreas, &liberty, &vice};
}
