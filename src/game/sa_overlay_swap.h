// [sa] One of the disc's code overlays (INIT.NM, MC.NM) laid over the overlay area for a guest call while the game plays, and the
// bytes that were there put back after it. All eight overlays share that area (sa_addr.h hotreload::kOverlayBase); the one the game
// uses meanwhile is not running: the call is made from the game thread, between two frames. Game thread only.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gtasa
{
    class OverlaySwap
    {
    public:
        // `name` as the game asks for it ("mc.nm"); false with the reason in `why`. The file is read once and kept.
        bool in(const char *name, std::string &why);
        void out(bool keep = false); // nothing when it is not in. keep: the next in() of this name goes on with the overlay as it was left, not with the file
        void forget() { m_kept.clear(); }
        bool active() const { return m_in; }

    private:
        bool read(const char *name, std::string &why);

        std::string m_name;          // the file in m_file
        std::vector<uint8_t> m_file; // as on the disc
        std::vector<uint8_t> m_saved; // the overlay area as it was
        std::vector<uint8_t> m_kept;  // the area as out(true) left it
        std::string m_before;        // the overlay the game had active ("" none)
        bool m_in = false;
    };
}
