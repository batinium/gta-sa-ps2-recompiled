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
    // [sa] run-time switches for tests (-1 = the environment's): `hle vehclip 0|1|env` the cars' clip loops as native draws
    // (SA_NATIVE_VEHICLES_CLIP), `hle vehsimd 0|1|2|env` the host shading (SA_NATIVE_VEHICLES_SIMD; 2 = compared)
    void setVehicleClip(int on);
    void setShadeMode(int mode);
    void setStripMode(int mode); // likewise for the strips and the ped back-face test (SA_NATIVE_VEHICLES_STRIP)
    void setIndexedStrips(int mode); // and for the strips sent with indices (SA_INDEXED_STRIPS)
    void pokeZbuf2(uint64_t value);
    // [sa] CARSHINE: CVCarPipe's (ce54) extra passes from data[969].w: the EE flag (bit0 env A, bit2 spec B, flag 2 / 6: env C
    // instead of A) or the loop address the VU1 setup block stored (1505 / 1507 / 1517 / 1527 / 1537 / 1557). -1: not a flag
    // the program knows. Shared by the native car path and the host drawer of PC vehicle models (sa_moddraw.cpp)
    inline int ce54PassFlags(uint32_t raw)
    {
        switch (raw)
        {
        case 1505: return 0;
        case 1507: return 1;
        case 1517: return 2;
        case 1527: return 4;
        case 1537: return 5;
        case 1557: return 6;
        default: return raw > 7 ? -1 : int(raw);
        }
    }
    inline bool ce54EnvA(int f) { return f >= 0 && (f & 1) != 0; }
    inline bool ce54EnvC(int f) { return f >= 0 && (f & 1) == 0 && f != 0 && f != 4; }
    inline bool ce54Spec(int f) { return f >= 0 && (f & 4) != 0; }
}
