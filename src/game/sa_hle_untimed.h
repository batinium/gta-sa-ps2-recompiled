// [sa] Untimed VU1 programs for the batches the native renderer leaves to the VU1: interior buildings, the
// 0x03e0f3f9 program, particle quads, and the vehicle / ped / world programs when their native paths decline.
// docs/PERFORMANCE.md "Untimed VU1 programs".
#pragma once

#include "runtime/ps2_hle_survey.h"

#include <cstdint>
#include <cstdio>
#include <vector>

struct VU1State;

namespace sa::hleuntimed
{
    // Called last from the MSCAL hook (sa_hle_world.cpp), after water, vehicles and the native world declined.
    // True = the batch was done here (the VU1 run is skipped).
    bool beforeMscal(const ps2hle::MscalContext &c);
    // Runtime switch (control command `untimed`): 0 = the VU1 runs these programs, 1 = untimed, -1 = as SA_UNTIMED says.
    void setEnabled(int on);
    int enabled();
    // Diagnostics (control command `untimed drop NAME|off`): the named program runs but its GS packets are not sent (what does it draw?)
    void setDrop(const char *name);
    // After a VU1 run that was not skipped (verify mode).
    void afterMscal(const ps2hle::MscalContext &c);
    // A verify mismatch dump (SA_UNTIMED_DUMP here, SA_WATER_DUMP in sa_hle_water.cpp): both kick lists (count, then size +
    // bytes each), scratch / VU data / input (0x4000 bytes each), the start pc and the VU1 state before the run
    void writeVerifyDump(std::FILE *f, const std::vector<std::vector<uint8_t>> &nativeKicks, const std::vector<std::vector<uint8_t>> &vuKicks,
                         const uint8_t *scratch, const uint8_t *vuData, const uint8_t *input, const uint32_t &startPc, const VU1State &before);
}
