// [sa] Native water: the detailed sea / lake water program (VU1 microcode from ELF 0x5e3820, 0x1a50 bytes at VU 0x0000)
// run in C++ instead of on the emulated VU1. docs/PERFORMANCE.md "Water".
#pragma once

#include "runtime/ps2_hle_survey.h"

namespace sa::hlewater
{
    // Called first from the MSCAL hook (sa_hle_world.cpp). True = the batch was done here (the VU1 run is skipped).
    bool beforeMscal(const ps2hle::MscalContext &c);
    // After a VU1 run that was not skipped (verify / dump modes).
    void afterMscal(const ps2hle::MscalContext &c);
}
