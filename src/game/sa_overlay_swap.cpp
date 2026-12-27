// [sa] See sa_overlay_swap.h.
#include "game/sa_overlay_swap.h"

#include "game/sa_addr.h"
#include "game/sa_mods.h"
#include "game/sa_overlays.h"
#include "game/sa_trainer.h"
#include "runtime/ps2_memory.h"
#include "runtime/ps2_disc_image.h"
#include "util/bytes.h"
#include "util/str.h"

#include <cstring>

namespace gtasa
{
    namespace
    {
        using namespace ::gtasa::addr::hotreload; // kOverlayBase, kOverlayEnd

        constexpr uint32_t kHeader = 0x40u; // the file starts with it, and file offset i is guest address kOverlayBase + i
        struct Sizes
        {
            uint32_t file, zeroed;
        };
        Sizes sizesOf(const std::vector<uint8_t> &f)
        {
            return {kHeader + sa_util::le32(&f[12]) + sa_util::le32(&f[16]), sa_util::le32(&f[20])};
        }

        // the disc's own file: the mods layer knows the disc behind its changes, without mods the image is the disc
        bool overlayFromDisc(const std::string &name, std::vector<uint8_t> &out)
        {
            if (auto *mods = ::gtasa::mods::current())
                return mods->discLooseFile(name, out);
            const IPS2DiscImage *disc = ps2_disc::image();
            uint32_t lsn = 0, size = 0;
            bool folder = false;
            if (!disc || !disc->findFile(name, lsn, size, folder) || folder)
                return false;
            out.resize(size);
            return disc->readBytes(uint64_t(lsn) * 2048u, size, out.data());
        }
    }

    bool OverlaySwap::read(const char *name, std::string &why)
    {
        if (m_name == name)
            return true;
        m_name.clear();
        const std::string disc = sa_util::upper(name);
        if (!overlayFromDisc(disc, m_file) || m_file.size() < 0x100)
            return why = disc + " could not be read from the disc", false;
        const Sizes s = sizesOf(m_file);
        if (sa_util::le32(&m_file[8]) != kOverlayBase || uint64_t(kOverlayBase) + s.file + s.zeroed > kOverlayEnd || m_file.size() < s.file)
            return why = disc + " is not the overlay this build knows", false;
        m_name = name;
        return true;
    }

    bool OverlaySwap::in(const char *name, std::string &why)
    {
        uint8_t *ram = trainer::guestRam();
        if (m_in || !ram)
            return why = "the game is not running", false;
        if (m_name != name)
            m_kept.clear();
        if (!read(name, why))
            return false;
        const Sizes s = sizesOf(m_file);
        m_saved.assign(ram + kOverlayBase, ram + kOverlayEnd);
        m_before = sa_overlays::activeName();
        if (m_kept.size() == m_saved.size())
            std::memcpy(ram + kOverlayBase, m_kept.data(), m_kept.size());
        else
        {
            std::memcpy(ram + kOverlayBase, m_file.data(), s.file);
            std::memset(ram + kOverlayBase + s.file, 0, s.zeroed);
        }
        m_kept.clear();
        sa_overlays::setActiveByName(name);
        return m_in = true;
    }

    void OverlaySwap::out(bool keep)
    {
        uint8_t *ram = trainer::guestRam();
        if (!m_in || !ram)
            return;
        if (keep)
            m_kept.assign(ram + kOverlayBase, ram + kOverlayEnd);
        std::memcpy(ram + kOverlayBase, m_saved.data(), m_saved.size());
        if (m_before.empty())
            sa_overlays::setActiveId(0);
        else
            sa_overlays::setActiveByName(m_before.c_str());
        m_in = false;
        m_saved.clear();
    }
}
