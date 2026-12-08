// [sa] The setup the SA VU1 world / vehicle / ped programs share (microcode 0x00..0x138) and the constants block of a
// VcsWorld native draw (runtime/gs gs_draw.hlsl cbuffer Native), for the native renderers: sa_hle_world.cpp (buildings,
// world batches), sa_hle_vehicles.cpp (cars, peds), sa_moddraw.cpp (PC models drawn in their place). One copy of the
// window-matrix fold, the strip back-face determinant and the ADC strip bridging (dedup stage 3, 2026-11-28).
#pragma once

#include "runtime/gs/gs_backend.h"

#include <cstdint>
#include <cstring>
#include <vector>

namespace sa::vu1win
{
    // The resident VU1 program, told apart by its microcode words at code + 0x1038 and code + 0x00b0 (instruction words of the
    // disc's programs, not guest addresses). dup-ok: microcode words; the address lint matches their hex form only
    constexpr uint32_t kCode1038CarCe54 = 0x11080000u;    // CVCarPipe (VU1 tag 0xce54)
    constexpr uint32_t kCode1038CarDa89 = 0x00280800u;    // CCustomCarEnvMapPipeline (0xda89) dup-ok: a microcode word, not an address
    constexpr uint32_t kCode1038PedDd4c = 0x8184f33cu;    // the skinned ped program (0xdd4c)
    constexpr uint32_t kCode1038BuildingDN = 0x811bdb3du; // the day / night building program (0xd806)
    constexpr uint32_t kCode1038Building = 0x8000033cu;   // CCustomBuildingPipeline (0xd59b)
    // the 2D / helper programs share the word at 0x1038 with the building programs: their word at 0x00b0 tells them apart
    inline bool helperProgram(uint32_t w00b0)
    {
        // dup-ok: VU1 microcode instruction words, not guest addresses
        return w00b0 == 0x802873fdu || w00b0 == 0x800206bcu || w00b0 == 0x01e92801u || w00b0 == 0x10020078u || w00b0 == 0x006503f6u;
    }

    // VU data quadword q (0..1023) as 4 floats
    inline const float *vuRow(const uint8_t *vuData, uint32_t q) { return reinterpret_cast<const float *>(vuData + q * 16u); }

    // GS window matrix k (rows by input component) from the view rows M[0..3] (data 1008..1011), the scale (1015) and the
    // offset (ox, oy) = (1016 + 1017).xy, oz = 1016.z
    inline void foldWindow(const float *const M[4], const float *scale, float ox, float oy, float oz, float *k)
    {
        for (int r = 0; r < 4; ++r)
        {
            k[r * 4 + 0] = (M[r][0] - 0.5f * M[r][3]) * scale[0] + ox * M[r][3];
            k[r * 4 + 1] = (M[r][1] - 0.5f * M[r][3]) * scale[1] + oy * M[r][3];
            k[r * 4 + 2] = (r == 3 ? scale[2] : 0.0f) + oz * M[r][3];
            k[r * 4 + 3] = M[r][3];
        }
    }

    // the setup read from VU data 1008..1017: writes the window matrix k[0..15]
    struct Setup
    {
        const float *clipZW; // data 1014 (.z = zs, .w = the fog's w offset)
        float ox, oy, oz;    // offset + extra offset (xy), offset z
    };
    inline Setup windowFromData(const uint8_t *vuData, float *k)
    {
        const float *M[4] = {vuRow(vuData, 1008), vuRow(vuData, 1009), vuRow(vuData, 1010), vuRow(vuData, 1011)};
        const float *offset = vuRow(vuData, 1016), *extraOff = vuRow(vuData, 1017);
        const Setup s{vuRow(vuData, 1014), offset[0] + extraOff[0], offset[1] + extraOff[1], offset[2]};
        foldWindow(M, vuRow(vuData, 1015), s.ox, s.oy, s.oz, k);
        return s;
    }

    // homogeneous (x, y, w) of a vertex through the window matrix k
    inline void homXYW(const float *k, float x, float y, float z, float *h)
    {
        h[0] = k[0] * x + k[4] * y + k[8] * z + k[12];
        h[1] = k[1] * x + k[5] * y + k[9] * z + k[13];
        h[2] = k[3] * x + k[7] * y + k[11] * z + k[15];
    }

    // det[a, b, c] of three (x, y, w) rows: the winding of a strip triangle (the back-face passes, e.g. world 0x770).
    // Not the Mat determinant (sa::rwpc::det3, sa_rwpc.h): that one multiplies in another order (other float rounding).
    inline float stripDet(const float *a, const float *b, const float *c)
    {
        return a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
    }

    // det of a 3 x 3 matrix in double (the fake-light solve, the mesh back-face plane factors)
    inline double det3d(const double m[3][3])
    {
        return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
               m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    }

    // One triangle strip from a VU strip whose vertices with ADC != 0 end no triangle: a gap is bridged by degenerate
    // vertices (the odd count keeps the strip's winding parity). adc(i): vertex i's ADC word, mk(i): the output vertex
    template <class V, class Adc, class Make>
    void bridgeStrip(std::vector<V> &out, uint32_t n, Adc adc, Make mk)
    {
        int last0 = -10, last1 = -10;
        for (uint32_t i = 2; i < n; ++i)
        {
            if (adc(i) != 0)
                continue;
            if (out.empty())
            {
                out.push_back(mk(i - 2)); out.push_back(mk(i - 1)); out.push_back(mk(i));
            }
            else if (last0 == static_cast<int>(i - 2) && last1 == static_cast<int>(i - 1))
                out.push_back(mk(i));
            else
            {
                out.push_back(out.back()); out.push_back(mk(i - 2)); out.push_back(mk(i - 2)); out.push_back(mk(i - 1)); out.push_back(mk(i));
            }
            last0 = static_cast<int>(i - 1);
            last1 = static_cast<int>(i);
        }
    }

    // a transient VcsWorld strip of 32-byte vertices
    inline void transientStrip(GSNativeDraw &d, const void *vertices, uint32_t count, uint64_t meshKey)
    {
        d.kind = GSNativeDraw::VcsWorld;
        d.vertexStride = 32;
        d.vertexCount = count;
        d.drawCount = count;
        d.transient = true;
        d.meshKey = meshKey;
        d.vertices = vertices;
    }

    // VcsWorld constants 0..27: the window matrix and the texture matrix (identity: u, v, 1)
    inline void windowTex(float *kk, const float *k)
    {
        std::memcpy(kk, k, 16 * sizeof(float));
        kk[16] = 1.0f; kk[17] = 0.0f; kk[18] = 0.0f; kk[19] = 0.0f;
        kk[20] = 0.0f; kk[21] = 1.0f; kk[22] = 0.0f; kk[23] = 0.0f;
        kk[24] = 0.0f; kk[25] = 0.0f; kk[26] = 1.0f; kk[27] = 0.0f;
    }

    // 28..39: colour = trunc(min(offs + c * scale, 255)) with scale = data 1019, offs = data 975.xyz * data 1020.x
    inline void colourScaled(float *kk, const float *scaleColor, const float *surfProps, const float *matColor)
    {
        kk[28] = scaleColor[0]; kk[29] = scaleColor[1]; kk[30] = scaleColor[2]; kk[31] = scaleColor[3];
        kk[32] = surfProps[0] * matColor[0];
        kk[33] = surfProps[1] * matColor[0];
        kk[34] = surfProps[2] * matColor[0];
        kk[35] = 0.0f;
        kk[36] = 255.0f; kk[37] = 255.0f; kk[38] = 255.0f; kk[39] = 255.0f;
    }
    // 28..39 when the vertex colour bytes are final: scale 1, offset 0
    inline void colourFinal(float *kk)
    {
        kk[28] = 1.0f; kk[29] = 1.0f; kk[30] = 1.0f; kk[31] = 1.0f;
        kk[32] = kk[33] = kk[34] = kk[35] = 0.0f;
        kk[36] = kk[37] = kk[38] = kk[39] = 255.0f;
    }

    // 40..43: fog F = clamp(zs * w - wOff * zs, 0, 255) (clipZW = data 1014)
    inline void fog(float *kk, const float *clipZW)
    {
        kk[40] = 1.0f;
        kk[41] = -clipZW[3] * clipZW[2];
        kk[42] = clipZW[2];
        kk[43] = 0.0f;
    }

    // the clip loops' clip-test rows (z, w of the 4 rows; x, y untouched): C.z = d1021.z + d1022.z * w against +-w
    // (near w = 0.1, far w = 400)
    inline void clipRowsZW(float *rows, const uint8_t *vuData, const float *k)
    {
        const float *c1021 = vuRow(vuData, 1021);
        const float *c1022 = vuRow(vuData, 1022);
        for (int r = 0; r < 4; ++r)
        {
            rows[r * 4 + 2] = c1022[2] * k[r * 4 + 3] + (r == 3 ? c1021[2] : 0.0f);
            rows[r * 4 + 3] = k[r * 4 + 3];
        }
    }
    // 44..59: the clip rows above for a clip loop; the plain loops do not clip (C = (0, 0, 0, 1): near / far open)
    inline void clip(float *kk, const uint8_t *vuData, const float *k, bool clipLoop)
    {
        if (clipLoop)
            clipRowsZW(kk + 44, vuData, k);
        else
            kk[44 + 12 + 3] = 1.0f;
    }

    // the PRIM of the batch (VU data 1018: GIF tag, PRIM at bit 47)
    inline uint64_t primOf(const uint8_t *vuData)
    {
        uint32_t d1018[4];
        std::memcpy(d1018, vuData + 1018 * 16, sizeof(d1018));
        return ((uint64_t(d1018[0]) | (uint64_t(d1018[1]) << 32)) >> 47) & 0x7FFu;
    }
}
