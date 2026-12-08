// [sa] Native vehicle renderer: CVCarPipe (VU1 tag 0xce54) and CCustomCarEnvMapPipeline (0xda89). Cycle 20.
#pragma once

#include "runtime/ps2_hle_survey.h"

#include <cstdint>
#include <string>

namespace sa::hlevehicles
{
    // Called first from the MSCAL hook (sa_hle_world.cpp). Returns true when the resident VU1 program is a vehicle
    // pipeline and the hook has decided the batch (`handled`: true = done natively or deliberately dropped, VU1 skipped).
    bool tryHandle(const ps2hle::MscalContext &c, bool &handled);
    // SA_NATIVE_PEDS_VERIFY=1 only: compares the native ped vertices with the VU1 run that follows
    void afterMscal(const ps2hle::MscalContext &c);
    // [sa] batches per program / result / reason since the last reset (`gsdraws`, `hle vehicles`, F9 state.txt): why vehicle
    // and ped meshes left the native path. First line "vehicle path: ...", one indented line per reason
    std::string pathReport(bool reset);
    // [sa] SEETHRU2: the context-2 depth fix (SA_CTX2_DEPTH) on / off at run time (-1: the environment's); a ZBUF_2 value
    // written at the next car-pipeline mesh start (tests: the state the fix repairs)
    void setContext2Depth(int on);
    void pokeZbuf2(uint64_t value);
}
