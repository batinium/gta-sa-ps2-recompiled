// [sa] One GS register written from the host in the GS packet stream (shared by sa_moddraw / sa_hle_vehicles).
#pragma once

#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_hle_survey.h"

#include <cstdint>

namespace sa::gsreg
{
    // one GS register through A+D (PATH1), in order with the packets the HLE hooks send (processing thread)
    inline void writeAD(uint8_t reg, uint64_t value)
    {
        GS *gs = ps2hle::gs();
        if (!gs)
            return;
        uint64_t pkt[4];
        pkt[0] = 1ull | (1ull << 15) | (1ull << 60); // NLOOP 1, EOP, PACKED, NREG 1
        pkt[1] = 0xEull;                             // A+D
        pkt[2] = value;
        pkt[3] = reg;
        gsSetCurrentGifPath(1);
        gs->processGIFPacket(reinterpret_cast<const uint8_t *>(pkt), 32u);
    }
}
