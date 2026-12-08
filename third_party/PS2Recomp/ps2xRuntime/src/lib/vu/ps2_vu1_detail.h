#ifndef PS2_VU1_DETAIL_H
#define PS2_VU1_DETAIL_H

#include <cstdint>
#include <cstring>

// Instruction field extraction helpers
static inline uint8_t DEST(uint32_t i) { return (uint8_t)((i >> 21) & 0xF); }
static inline uint8_t FT(uint32_t i) { return (uint8_t)((i >> 16) & 0x1F); }
static inline uint8_t FS(uint32_t i) { return (uint8_t)((i >> 11) & 0x1F); }
static inline uint8_t FD(uint32_t i) { return (uint8_t)((i >> 6) & 0x1F); }
static inline uint8_t BC(uint32_t i) { return (uint8_t)(i & 0x3); }

// Lower instruction field helpers
static inline uint8_t LIT(uint32_t i) { return (uint8_t)((i >> 16) & 0x1F); }
static inline uint8_t LIS(uint32_t i) { return (uint8_t)((i >> 11) & 0x1F); }
static inline uint8_t LID(uint32_t i) { return (uint8_t)((i >> 6) & 0x1F); }
static inline uint8_t VIT(uint32_t i) { return (uint8_t)((i >> 16) & 0xF); }
static inline uint8_t VIS(uint32_t i) { return (uint8_t)((i >> 11) & 0xF); }
static inline uint8_t VID(uint32_t i) { return (uint8_t)((i >> 6) & 0xF); }
static inline int16_t IMM11(uint32_t i) { return (int16_t)(int32_t)((int32_t)(i << 21) >> 21); }
static inline int16_t IMM15(uint32_t i)
{
    uint32_t lo11 = i & 0x7FF;
    uint32_t hi4 = (i >> 21) & 0xF;
    uint32_t raw = (hi4 << 11) | lo11;
    return (int16_t)(int32_t)((int32_t)(raw << 17) >> 17);
}

// [sa] MAX / MINI (and their bc / I forms) compare the registers' raw bits as the VU does (PCSX2's fp_max / fp_min: signed
// integer order, reversed when both are negative): no operand clamping, so integer data moved with MAX vfA, vfB, vfB (SA's
// PostFX / shadow program copies its unpacked colours and fixed-point UVs that way) keeps its value; the old way flushed
// those "denormal" integers to zero. SA_VU_MINMAX_RAW=0: the old (clamped float compare) behaviour.
extern bool g_vuMinMaxRaw;
static inline float vuMaxBits(float a, float b)
{
    int32_t x, y;
    std::memcpy(&x, &a, 4);
    std::memcpy(&y, &b, 4);
    const int32_t r = (x < 0 && y < 0) ? (x < y ? x : y) : (x > y ? x : y);
    float out;
    std::memcpy(&out, &r, 4);
    return out;
}
static inline float vuMinBits(float a, float b)
{
    int32_t x, y;
    std::memcpy(&x, &a, 4);
    std::memcpy(&y, &b, 4);
    const int32_t r = (x < 0 && y < 0) ? (x > y ? x : y) : (x < y ? x : y);
    float out;
    std::memcpy(&out, &r, 4);
    return out;
}

#endif
