// [sa] CARLOGIC S2: serving the stand-in DFF (sa_carlogic.h) in place of the disc entry of a PC-format vehicle, the per-model
// record `carlogic dump` prints, and the control command. Public text: docs/MODS.md "Vehicle logic follows the PC model".
// Switch: SA_CARLOGIC=0 (the disc entry stays, as before).
#pragma once

#include "game/sa_carlogic.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sa::carlogic
{
    bool enabled(); // SA_CARLOGIC != 0

    // what was built for one model (host side; `carlogic dump` prints it next to what the guest made of it)
    struct Served
    {
        std::string name, mod, note; // note: Report::summary() or the reason the disc entry stays
        bool ok = false;             // the stand-in is served
        size_t bytes = 0;            // stand-in size (sector padded)
        int moved = 0, matched = 0;
        bool colReplaced = false;
        ColInfo discCol, outCol;
        // absolute positions of named frames in the stand-in (wheel_*_dummy, ped_frontseat, exhaust, engine, ...)
        std::vector<std::pair<std::string, std::array<float, 3>>> frames;
    };

    struct Built
    {
        bool ok = false;
        std::shared_ptr<const std::vector<uint8_t>> bytes; // the entry to serve
        Served info;
    };

    // The stand-in of the PC file `path` (size / stamp as the scan saw them) for the disc model `name`; cached per file path, size and
    // modification time. `discEntry` fills the disc's gta3.img entry bytes (only called on a cache miss). ok = false: keep the disc entry
    // (info.note says why).
    Built standInFor(const std::string &path, uint64_t size, int64_t stamp, const std::string &name, const std::string &mod,
                     const std::function<bool(std::vector<uint8_t> &)> &discEntry);

    // the models of the scan just finished (replaces the previous list), and the counters
    void publish(std::vector<Served> list);

    void install(); // gamectl: `carlogic`, `carlogic dump NAME|ID`
}
