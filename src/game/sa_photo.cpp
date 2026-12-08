// [sa] See sa_photo.h.
#include "game/sa_photo.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "util/clock.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_trainer.h"
#include "ps2_runtime.h"
#include "runtime/ps2_control.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

namespace gtasa::photo
{
    namespace
    {
        // CPed (SLUS_209.46 v1.03): the weapon slots (stride 0x1C: type +0, state +4, clip +8, total ammo +0xC), the active slot
        using addr::kPlayersPed; // sa_addr.h
        constexpr uint32_t kPedWeapons = 0x5E0u, kPedActiveSlot = 0x758u, kWeaponStride = 0x1Cu;
        constexpr uint32_t kCameraSlot = 9, kCameraType = 43;

        using sa_guest::inRam, sa_guest::rd32; // guest RAM readers: sa_guest.h

        bool enabled()
        {
            static const bool on = sa_env::defaultOn("SA_PHOTO_SAVE");
            return on;
        }

        // the last frame's camera ammo (-1: the camera is not the weapon in hand / no player), and the last shutter's time
        int g_lastAmmo = -1;
        std::chrono::steady_clock::time_point g_lastShot{};
        int g_photos = 0;
    }

    void frame(const std::filesystem::path &settingsDir)
    {
        if (!enabled())
            return;
        const uint32_t ped = rd32(kPlayersPed);
        int ammo = -1;
        if (inRam(ped, 0x800))
        {
            const uint32_t slot = trainer::guestRam()[ped + kPedActiveSlot];
            const uint32_t w = ped + kPedWeapons + kWeaponStride * kCameraSlot;
            if (slot == kCameraSlot && rd32(w) == kCameraType)
                ammo = static_cast<int>(rd32(w + 0xC));
        }
        const int before = g_lastAmmo;
        g_lastAmmo = ammo;
        // the shutter: the film count dropped while the camera stayed in hand (switching weapons or a refill is never a drop)
        if (before < 0 || ammo < 0 || ammo >= before)
            return;
        const auto now = std::chrono::steady_clock::now();
        if (now - g_lastShot < std::chrono::milliseconds(300))
            return;
        g_lastShot = now;

        const char *env = sa_env::nonEmpty("SA_PHOTO_DIR");
        const std::filesystem::path dir = env ? std::filesystem::path(env) : settingsDir / "photos";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string stamp = sa_clock::localStamp("camera_%Y-%m-%d_%H-%M-%S");
        std::filesystem::path path = dir / (stamp + ".png");
        for (int n = 2; std::filesystem::exists(path, ec); ++n) // several in one second
            path = dir / (stamp + "_" + std::to_string(n) + ".png");
        ++g_photos;
        std::fprintf(stderr, "[photo] shutter (film %d -> %d): %s\n", before, ammo, path.string().c_str());
        ps2control::requestScreenshot(path.string(), [path](const std::string &size) {
            if (size.empty())
            {
                std::fprintf(stderr, "[photo] could not write %s\n", path.string().c_str());
                return;
            }
            std::fprintf(stderr, "[photo] saved %s (%s)\n", path.string().c_str(), size.c_str());
            trainer::showToast("Photo saved");
        });
    }
}
