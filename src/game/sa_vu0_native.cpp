// [sa] Native versions of San Andreas's VU0 collision microprograms. SA keeps one VU0 overlay (the collision code
// at VU0 0x000, 245 pairs) and calls three programs in it: 0x3A0 sphere vs triangle, 0x020 segment vs triangle
// (fixed-point inputs) and 0x068 the same with float inputs - ~700,000 + ~200,000 calls per 5 s on foot downtown, a
// third of the game thread on the VU0 interpreter's exact path (they read MAC / clip flags). The overlay is
// byte-identical to Vice City Stories' (same code hash), so these are the VCS / LCS port's natives (GPL-3, this
// project's own code), transcribed pair by pair from the microcode with the compiled VU1 code's per-lane maths
// (runtime/ps2_vu1_compiled.h): results bit-identical to the interpreter. Registered by code hash: they only run
// while VU0 code memory holds exactly that overlay. SA_VU0_NATIVE=0 (or PS2X_VU0_NATIVE=0): interpreted, as before;
// PS2X_VU0_VERIFY=1 runs both and reports any difference in VF / VI / ACC / VU0 data.
#include "ps2_runtime.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "runtime/ps2_vu0_native.h"
#include "runtime/ps2_vu1_compiled.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace
{
    using vu1v::fused;
    using vu1v::load;
    using vu1v::operand;
    using vu1v::splat;
    using vu1v::store;


    // The program's view of VU0's registers. [gta-recomp] VF and ACC are the context's own (`__m128 vu0_vf[32]` has
    // this layout), worked on in place: copying the whole register file in and out was ~1 KB per call at ~3,100 calls
    // a frame. VF0 reads (0, 0, 0, 1) during the call and the context's own VF0 is put back after, as the copy left it
    // (writes to VF0 were never stored); VI is copied (VI0 reads 0; VI1..15 stored back by storeRegs).
    struct Vu0Regs
    {
        float (*vf)[4] = nullptr;
        float *acc = nullptr;
        int16_t vi[16] = {};
        R5900Context *ctx = nullptr;
        __m128 savedVf0 = _mm_setzero_ps();

        Vu0Regs() = default;
        Vu0Regs(const Vu0Regs &) = delete;
        Vu0Regs &operator=(const Vu0Regs &) = delete;
        ~Vu0Regs()
        {
            if (ctx)
                ctx->vu0_vf[0] = savedVf0;
        }
    };

    void loadRegs(R5900Context *ctx, Vu0Regs &r)
    {
        r.ctx = ctx;
        r.savedVf0 = ctx->vu0_vf[0];
        ctx->vu0_vf[0] = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f); // as copyVu0ContextToState
        r.vf = reinterpret_cast<float (*)[4]>(ctx->vu0_vf);
        r.acc = reinterpret_cast<float *>(&ctx->vu0_acc);
        for (int i = 0; i < 16; ++i)
            r.vi[i] = static_cast<int16_t>(ctx->vi[i]);
        r.vi[0] = 0;
    }

    void storeRegs(const Vu0Regs &r, R5900Context *ctx)
    {
        for (int i = 1; i < 16; ++i) // (VF / ACC were written in place)
            ctx->vi[i] = static_cast<uint16_t>(r.vi[i]);
    }

    // ---- the collision overlay (VU0 0x000, 245 pairs) ------------------------------------------------------------
    // 0x020 line segment vs triangle and 0x3A0 sphere vs triangle (with the subroutine at 0x228). Both read MAC / clip
    // flags, so the interpreter runs them on its exact path. Their code is padded with NOPs so that every flag read sees one known instruction: FMAND sees the MAC
    // flags of the FMAC 4 pairs before it, FCAND the CLIPs issued 4+ pairs before it, Q is read after WAITQ or 7+
    // pairs after the division; a pair's LOI sets I for the following pairs; a lower MOVE reads its source before the
    // same pair's upper write. Their I, Q and clip flags are left as the interpreter leaves them.
    struct CollisionVu
    {
        Vu0Regs r;
        float q, i;
        uint32_t clip;

        explicit CollisionVu(R5900Context *ctx) : q(ctx->vu0_q), i(ctx->vu0_i), clip(ctx->vu0_clip_flags) { loadRegs(ctx, r); }
        void finish(R5900Context *ctx) const
        {
            storeRegs(r, ctx);
            ctx->vu0_q = q;
            ctx->vu0_i = i;
            ctx->vu0_clip_flags = clip;
            ctx->vu0_clip_flags2 = clip;
        }

        vu1v::V vf(int n) const { return operand(load(r.vf[n])); }
        vu1v::V lane(int n, int c) const { return splat(vu1fast::operand(r.vf[n][c])); }
        vu1v::V acc() const { return operand(load(r.acc)); }
        static vu1v::V add(vu1v::V a, vu1v::V b) { return operand(vu1v::add(a, b)); }
        static vu1v::V sub(vu1v::V a, vu1v::V b) { return operand(vu1v::sub(a, b)); }
        static vu1v::V mul(vu1v::V a, vu1v::V b) { return operand(vu1v::mul(a, b)); }
        // (x, y, z) -> (y, z, x) and (z, x, y): OPMULA / OPMSUB operands
        static vu1v::V yzx(vu1v::V v) { return vu1v::yzx(v); }
        static vu1v::V zxy(vu1v::V v) { return vu1v::zxy(v); }

        void itof0(int n)
        {
            store<0xFu>(r.vf[n], vu1v::intToFloat(load(r.vf[n])));
        }
        // ACC.w / dest.w = the sum of v.xyz (MULAx.w, MADDAy.w, MADDz.w with vf0.w = 1)
        void dotW(int dest, int v)
        {
            store<0x8u>(r.acc, mul(vf(0), lane(v, 0)));
            store<0x8u>(r.acc, fused<0x8u, false>(acc(), vf(0), lane(v, 1)));
            store<0x8u>(r.vf[dest], fused<0x8u, false>(acc(), vf(0), lane(v, 2)));
        }
        // the MAC sign flags FMAND sees for a result written to `lanes` (bit 0 = x ... bit 3 = w): x 0x80 ... w 0x10
        uint16_t signs(int n, unsigned lanes) const
        {
            uint16_t m = 0;
            for (int c = 0; c < 4; ++c)
                if ((lanes & (1u << c)) && std::signbit(r.vf[n][c]))
                    m |= static_cast<uint16_t>(0x80 >> c);
            return m;
        }
        uint16_t accSigns(unsigned lanes) const
        {
            uint16_t m = 0;
            for (int c = 0; c < 4; ++c)
                if ((lanes & (1u << c)) && std::signbit(r.acc[c]))
                    m |= static_cast<uint16_t>(0x80 >> c);
            return m;
        }
        // CLIPw.xyz fs, ft.w (as VU1Interpreter: the bit patterns against |w|), shifted into the clip flags
        void clipW(int fs, int ft)
        {
            uint32_t wBits;
            std::memcpy(&wBits, &r.vf[ft][3], 4);
            const int32_t limit = (wBits & 0x7F800000u) != 0u ? static_cast<int32_t>(wBits & 0x7FFFFFFFu) : 0x007FFFFF;
            auto exceeds = [limit](float value, uint32_t signMask) {
                uint32_t bits;
                std::memcpy(&bits, &value, 4);
                bits ^= signMask;
                int32_t ordered;
                std::memcpy(&ordered, &bits, 4);
                return ordered > limit;
            };
            uint32_t flags = 0u;
            for (int c = 0; c < 3; ++c)
            {
                if (exceeds(r.vf[fs][c], 0x00000000u))
                    flags |= 1u << (2 * c);
                if (exceeds(r.vf[fs][c], 0x80000000u))
                    flags |= 2u << (2 * c);
            }
            clip = ((clip << 6) | flags) & 0xFFFFFFu;
        }
        int16_t fcand(uint32_t mask) const { return (clip & mask) != 0u ? 1 : 0; }
        static float maxSigned(bool negative) { return negative ? -std::numeric_limits<float>::max() : std::numeric_limits<float>::max(); }
        void div(int fs, int fsf, int ft, int ftf)
        {
            const float num = vu1fast::operand(r.vf[fs][fsf]), den = vu1fast::operand(r.vf[ft][ftf]);
            q = vu1fast::result(den == 0.0f ? maxSigned(std::signbit(num) != std::signbit(den)) : num / den);
        }
        void sqrtQ(int ft, int ftf) { q = vu1fast::result(std::sqrt(std::fabs(vu1fast::operand(r.vf[ft][ftf])))); }
        void rsqrt(int fs, int fsf, int ft, int ftf)
        {
            const float num = vu1fast::operand(r.vf[fs][fsf]), den = std::sqrt(std::fabs(vu1fast::operand(r.vf[ft][ftf])));
            q = vu1fast::result(den != 0.0f ? num / den : maxSigned(std::signbit(num)));
        }
        vu1v::V qv() const { return splat(vu1fast::operand(q)); }
        void move(int dst, int src) { std::memcpy(r.vf[dst], r.vf[src], 16); }

        // the triangle's edges and the point vf1 against its corners (upper halves of 0168..0190 / 0490..04b8, in program order):
        // vf5 / vf6 / vf7 = vf15 - vf14, vf16 - vf15, vf14 - vf16; vf8 / vf9 / vf10 = vf1 - vf14, vf1 - vf15, vf1 - vf16
        void edgeVectors()
        {
            store<0x7u>(r.vf[5], sub(vf(15), vf(14)));
            store<0x7u>(r.vf[8], sub(vf(1), vf(14)));
            store<0x7u>(r.vf[6], sub(vf(16), vf(15)));
            store<0x7u>(r.vf[9], sub(vf(1), vf(15)));
            store<0x7u>(r.vf[7], sub(vf(14), vf(16)));
            store<0x7u>(r.vf[10], sub(vf(1), vf(16)));
        }
        // the three edge cross products (OPMULA / OPMSUB, upper halves of 0198..01c0 / 04c8..04f0) into vf18..vf20: their sign
        // flags (mac) say on which side of each edge vf1 is
        void edgeSides(uint16_t mac[3])
        {
            for (int e = 0; e < 3; ++e)
            {
                const int a = 8 + e, b = 5 + e;
                store<0x7u>(r.acc, mul(yzx(vf(a)), zxy(vf(b))));
                store<0x7u>(r.vf[18 + e], fused<0x7u, true>(acc(), yzx(vf(b)), zxy(vf(a))));
                mac[e] = signs(18 + e, 0x7u);
            }
        }

        // 0x000..0x018: the exits (vi1 = 0 / 1)
        void exit(int16_t vi1) { r.vi[1] = vi1; }

        // the fixed-point inputs (0x020..0x060 / 0x3A0..0x3E0): vf17.xyz in 1/4096, the rest in 1/128
        void convertInputs()
        {
            itof0(17), itof0(14), itof0(15), itof0(16);                       // ITOF0 | LOI 1/4096
            i = vu1fast::fromBits(0x397FFFD5u);
            store<0x7u>(r.vf[17], mul(vf(17), splat(vu1fast::operand(i)))); // MULi.xyz vf17 (I = 1/4096) | LOI 1/128
            i = 0.0078125f;
            const vu1v::V i128 = splat(i);
            store<0x8u>(r.vf[17], mul(vf(17), i128));                       // MULi.w vf17
            store<0xFu>(r.vf[14], mul(vf(14), i128));
            store<0xFu>(r.vf[15], mul(vf(15), i128));
            store<0xFu>(r.vf[16], mul(vf(16), i128));
        }

        // 0x228: the point of segment vf14 + t * vf15 nearest to vf12 (clamped to the segment) -> vf16.xyz, the
        // squared distance -> vf16.w
        void nearestOnSegment()
        {
            store<0x7u>(r.vf[20], sub(vf(12), vf(14)));                     // 0228 SUB vf20
            store<0x7u>(r.vf[21], mul(vf(15), vf(15)));                     // 0230 MUL vf21
            store<0x7u>(r.acc, add(vf(14), vf(15)));                        // 0238 ADDA
            store<0x7u>(r.vf[25], fused<0x7u, true>(acc(), vf(12), lane(0, 3))); // 0240 MSUBw vf25
            store<0x7u>(r.vf[22], mul(vf(20), vf(20)));                     // 0248 MUL vf22
            store<0x7u>(r.vf[23], mul(vf(20), vf(15)));                     // 0250 MUL vf23
            dotW(21, 21);                                                   // 0258..0268
            dotW(23, 23);                                                   // 0270..0280
            const uint16_t mac0280 = signs(23, 0x8u);
            dotW(22, 22);                                                   // 0288..0298 | IADDIU vi8, 16
            r.vi[8] = 16;
            store<0x7u>(r.vf[25], mul(vf(25), vf(25)));                     // 02a0 MUL vf25 | FMAND vi8 (flags of 0280)
            r.vi[8] = static_cast<int16_t>(r.vi[8] & mac0280);
            div(23, 3, 21, 3);                                              // 02a8 DIV Q, vf23.w, vf21.w
            if (r.vi[8] != 0)                                               // 02b0 IBNE vi0, vi8 -> 0350: t < 0
            {
                store<0x7u>(r.vf[16], add(vf(0), vf(14)));                  // 0350 ADD vf16 = start
                store<0x8u>(r.vf[16], mul(vf(0), lane(22, 3)));             // 0358 MUL.w vf16.w
                return;                                                     // 0360 JR vi15
            }
            store<0x7u>(r.acc, add(vf(0), vf(14)));                         // 02c0 ADDA
            store<0x7u>(r.vf[16], fused<0x7u, false>(acc(), vf(15), qv())); // 02c8 MADDq vf16 | WAITQ
            store<0x1u>(r.vf[24], add(vf(0), qv()));                        // 02d0 ADDq.x vf24
            store<0x7u>(r.vf[26], sub(vf(16), vf(12)));                     // 02e8 SUB vf26
            clipW(24, 0);                                                   // 02f0 CLIPw vf24 vs 1
            store<0x7u>(r.vf[26], mul(vf(26), vf(26)));                     // 0308 MUL vf26
            r.vi[1] = fcand(0x1u);                                          // 0310 FCAND vi1, 1: t > 1
            if (r.vi[1] != 0)                                               // 0318 IBNE vi0, vi1 -> 0370
            {
                dotW(16, 25);                                               // 0370..0380 vf16.w = |end - centre|^2
                store<0x7u>(r.vf[16], add(vf(14), vf(15)));                 // 0388 ADD vf16 = end
                return;                                                     // 0390 JR vi15
            }
            dotW(16, 26);                                                   // 0328..0338
        }                                                                   // 0340 JR vi15
    };

    // VU0 0x020 (collision overlay): segment vf17 (start, w = ?) .. vf13 against the triangle vf14 / vf15 / vf16 (fixed
    // point, converted here). vi1 = 1 when it crosses, with the crossing in vf1 and the segment's direction in vf2.
    void segmentTriangleFrom0068(CollisionVu &v, R5900Context *ctx);

    void segmentTriangle(R5900Context *ctx, uint8_t *, uint32_t)
    {
        CollisionVu v(ctx);
        v.convertInputs();                                                  // 0020..0060
        segmentTriangleFrom0068(v, ctx);
    }

    // VU0 0x068: the same test entered after the conversion (inputs already floats)
    void segmentTriangleFloat(R5900Context *ctx, uint8_t *, uint32_t)
    {
        CollisionVu v(ctx);
        segmentTriangleFrom0068(v, ctx);
    }

    void segmentTriangleFrom0068(CollisionVu &v, R5900Context *ctx)
    {
        Vu0Regs &r = v.r;
        using CV = CollisionVu;
        store<0x7u>(r.vf[10], CV::mul(v.vf(17), v.vf(12)));                 // 0068 MUL vf10 | LOI 0.5
        v.i = 0.5f;
        store<0x7u>(r.vf[11], CV::mul(v.vf(17), v.vf(13)));                 // 0070 MUL vf11
        store<0x7u>(r.vf[2], CV::sub(v.vf(13), v.vf(12)));                  // 0078 SUB vf2
        store<0x7u>(r.vf[17], CV::add(v.vf(17), v.vf(0)));                  // 0080 ADD vf17 (sets its sign flags)
        const uint16_t mac0080 = v.signs(17, 0x7u);
        store<0x8u>(r.vf[3], CV::mul(v.vf(0), splat(v.i)));                 // 0088 MULi.w vf3
        store<0x8u>(r.acc, CV::mul(v.vf(0), v.lane(10, 0)));                // 0090 MULAx.w
        store<0x8u>(r.acc, fused<0x8u, false>(v.acc(), v.vf(0), v.lane(10, 1))); // 0098 MADDAy.w | IADDIU vi6, 224
        r.vi[6] = 224;
        store<0x8u>(r.vf[10], fused<0x8u, false>(v.acc(), v.vf(0), v.lane(10, 2))); // 00a0 MADDz.w vf10 | FMAND vi5
        r.vi[5] = static_cast<int16_t>(r.vi[6] & mac0080);
        v.dotW(11, 11);                                                     // 00a8..00b8
        store<0x8u>(r.vf[9], CV::sub(v.vf(17), v.vf(10)));                  // 00c0 SUB.w vf9
        const uint16_t mac00c0 = v.signs(9, 0x8u);
        v.clipW(17, 3);                                                     // 00c8 CLIPw vf17 vs vf3.w
        r.vi[2] = 16;                                                       // 00d0
        store<0x8u>(r.acc, CV::sub(v.vf(17), v.vf(11)));                    // 00d8 SUBA.w
        const uint16_t mac00d8 = v.accSigns(0x8u);
        store<0x8u>(r.vf[8], CV::sub(v.vf(11), v.vf(10)));                  // 00e0 SUB.w vf8 | FMAND vi1 (flags of 00c0)
        r.vi[1] = static_cast<int16_t>(r.vi[2] & mac00c0);
        r.vi[2] = static_cast<int16_t>(r.vi[2] & mac00d8);                  // 00f8 FMAND vi2 (flags of 00d8)
        if (r.vi[1] == r.vi[2])                                             // 0100 IBEQ vi1, vi2 -> 0000: both ends on one side
            return v.exit(0), v.finish(ctx);
        v.div(9, 3, 8, 3);                                                  // 0110 DIV Q, vf9.w, vf8.w
        r.vi[1] = v.fcand(0x03u);                                           // 0118 FCAND
        r.vi[2] = static_cast<int16_t>((r.vi[1] + 127) & 128);              // 0120..0130
        r.vi[6] = 128;
        r.vi[1] = v.fcand(0x0Cu);                                           // 0138 FCAND
        r.vi[3] = static_cast<int16_t>(r.vi[1] + 63);                       // 0140
        store<0x7u>(r.acc, CV::mul(v.vf(12), v.lane(0, 3)));                // 0148 MULAw.xyz | IADDIU vi6, 64
        r.vi[6] = 64;
        store<0x7u>(r.vf[1], fused<0x7u, false>(v.acc(), v.vf(2), v.qv())); // 0150 MADDq vf1 | IAND vi3
        r.vi[3] = static_cast<int16_t>(r.vi[3] & r.vi[6]);
        store<0x8u>(r.vf[1], CV::mul(v.vf(0), v.lane(0, 0)));               // 0158 MULx.w vf1 | FCAND
        r.vi[1] = v.fcand(0x30u);
        store<0x1u>(r.vf[3], CV::add(v.vf(0), v.qv()));                     // 0160 ADDq.x vf3 | IADDIU vi4
        r.vi[4] = static_cast<int16_t>(r.vi[1] + 31);
        v.edgeVectors();                                                    // 0168..0190 SUB vf5 .. vf10 (upper halves)
        r.vi[6] = 32;                                                       // 0168 IADDIU vi6, 32
        r.vi[4] = static_cast<int16_t>(r.vi[4] & r.vi[6]);                  // 0170 IAND vi4
        r.vi[6] = static_cast<int16_t>(r.vi[2] + r.vi[3]);                  // 0178 IADD vi6, vi2, vi3
        r.vi[6] = static_cast<int16_t>(r.vi[6] + r.vi[4]);                  // 0180 IADD vi6, vi6, vi4
        uint16_t mac[3];
        v.edgeSides(mac);                                                   // 0198..01c0 OPMULA / OPMSUB
        r.vi[2] = static_cast<int16_t>(r.vi[6] & mac[0]);                   // 01c0 FMAND (flags of 01a0)
        r.vi[3] = static_cast<int16_t>(r.vi[6] & mac[1]);                   // 01d0 FMAND (flags of 01b0)
        r.vi[4] = static_cast<int16_t>(r.vi[6] & mac[2]);                   // 01e0 FMAND (flags of 01c0)
        if (r.vi[3] != r.vi[2] || r.vi[4] != r.vi[2])                       // 01f0 / 0200 IBNE -> 0000
            return v.exit(0), v.finish(ctx);
        store<0x7u>(r.vf[2], CV::mul(v.vf(17), v.lane(0, 3)));              // 0210 MULw vf2 | IADDIU vi1, 1
        r.vi[1] = 1;
        v.finish(ctx);
    }

    // VU0 0x3A0 (collision overlay): sphere vf12 (centre, w = radius) against the triangle vf14 / vf15 / vf16 with
    // normal vf17 (fixed point). vi1 = 1 when they touch, with the contact point in vf1 and the push-out direction /
    // depth in vf2 / vf3.
    void sphereTriangle(R5900Context *ctx, uint8_t *, uint32_t)
    {
        CollisionVu v(ctx);
        Vu0Regs &r = v.r;
        using CV = CollisionVu;
        v.convertInputs();                                                  // 03a0..03e0
        store<0x7u>(r.vf[2], CV::mul(v.vf(12), v.vf(17)));                  // 03e8 MUL vf2 | LOI 0.1
        v.i = vu1fast::fromBits(0x3DCCCCCDu);
        store<0x7u>(r.vf[17], CV::add(v.vf(17), v.vf(0)));                  // 03f0 ADD vf17 (sets its sign flags)
        const uint16_t mac03f0 = v.signs(17, 0x7u);
        store<0x1u>(r.vf[13], CV::add(v.vf(0), v.lane(12, 3)));             // 03f8 ADDw.x vf13 = radius
        store<0x8u>(r.acc, CV::mul(v.vf(0), v.lane(2, 0)));                 // 0408 MULAx.w | IADDIU vi6, 224
        r.vi[6] = 224;
        store<0x8u>(r.acc, fused<0x8u, false>(v.acc(), v.vf(0), v.lane(2, 1))); // 0410 MADDAy.w | FMAND vi5 (03f0)
        r.vi[5] = static_cast<int16_t>(r.vi[6] & mac03f0);
        store<0x8u>(r.acc, fused<0x8u, false>(v.acc(), v.vf(0), v.lane(2, 2))); // 0418 MADDAz.w
        store<0x8u>(r.vf[2], fused<0x8u, true>(v.acc(), v.vf(0), v.vf(17))); // 0420 MSUB.w vf2: signed distance
        v.move(4, 3);                                                       // 0428 MOVE vf4, vf3 (before the upper)
        store<0x8u>(r.vf[3], CV::mul(v.vf(0), splat(vu1fast::operand(v.i)))); // 0428 MULi.w vf3 = 0.1
        v.clipW(13, 2);                                                     // 0440 CLIPw vf13 vs vf2.w
        const uint32_t clip0440 = v.clip;
        v.clipW(17, 3);                                                     // 0448 CLIPw vf17 vs 0.1
        store<0x7u>(r.acc, CV::mul(v.vf(12), v.lane(0, 3)));                // 0450 MULAw.xyz | IADDIU vi7, 0
        r.vi[7] = 0;
        store<0x7u>(r.vf[1], fused<0x7u, true>(v.acc(), v.vf(17), v.lane(2, 3))); // 0458 MSUBw vf1: centre on the plane
        store<0x8u>(r.vf[1], CV::mul(v.vf(0), v.lane(0, 0)));               // 0460 MULx.w vf1 | FCAND (sees 0440 only)
        r.vi[1] = (clip0440 & 0x3u) != 0u ? 1 : 0;
        store<0x8u>(r.vf[2], vu1v::abs(v.vf(2)));                           // 0468 ABS.w vf2 | IBEQ vi0, vi1 -> 0000
        if (r.vi[1] == 0)
            return v.exit(0), v.finish(ctx);
        r.vi[1] = v.fcand(0x03u);                                           // 0478 FCAND
        store<0x7u>(r.vf[2], CV::sub(v.vf(12), v.vf(1)));                   // 0480 | IADDIU vi2
        r.vi[2] = static_cast<int16_t>(r.vi[1] + 127);
        r.vi[6] = 128;                                                      // 0488
        v.edgeVectors();                                                    // 0490..04b8 SUB vf5 .. vf10 (upper halves)
        r.vi[2] = static_cast<int16_t>(r.vi[2] & r.vi[6]);                  // 0490 IAND vi2
        r.vi[1] = v.fcand(0x0Cu);                                           // 0498 FCAND
        r.vi[3] = static_cast<int16_t>(r.vi[1] + 63);                       // 04a0 IADDIU vi3
        r.vi[6] = 64;                                                       // 04a8 IADDIU vi6, 64
        r.vi[3] = static_cast<int16_t>(r.vi[3] & r.vi[6]);                  // 04b0 IAND vi3
        r.vi[1] = v.fcand(0x30u);                                           // 04b8 FCAND
        store<0x7u>(r.vf[3], CV::mul(v.vf(2), v.vf(2)));                    // 04c0 MUL vf3 | IADDIU vi4
        r.vi[4] = static_cast<int16_t>(r.vi[1] + 31);
        uint16_t mac[3];
        v.edgeSides(mac);                                                   // 04c8..04f0 OPMULA / OPMSUB
        r.vi[6] = 32;                                                       // 04c8 IADDIU vi6, 32
        r.vi[4] = static_cast<int16_t>(r.vi[4] & r.vi[6]);                  // 04d0 IAND vi4
        r.vi[6] = static_cast<int16_t>(r.vi[2] + r.vi[3]);                  // 04e0 IADD vi6
        r.vi[6] = static_cast<int16_t>(r.vi[6] + r.vi[4]);                  // 04e8 IADD vi6
        r.vi[2] = static_cast<int16_t>(r.vi[6] & mac[0]);                   // 04f0 FMAND (04d0)
        store<0x8u>(r.acc, CV::mul(v.vf(0), v.lane(3, 0)));                 // 04f8 MULAx.w | IAND vi5
        r.vi[5] = static_cast<int16_t>(r.vi[5] & r.vi[6]);
        store<0x8u>(r.acc, fused<0x8u, false>(v.acc(), v.vf(0), v.lane(3, 1))); // 0500 MADDAy.w | FMAND vi3 (04e0)
        r.vi[3] = static_cast<int16_t>(r.vi[6] & mac[1]);
        store<0x8u>(r.vf[3], fused<0x8u, false>(v.acc(), v.vf(0), v.lane(3, 2))); // 0508 MADDz.w vf3 | IADDIU vi8, 3
        r.vi[8] = 3;
        r.vi[4] = static_cast<int16_t>(r.vi[6] & mac[2]);                   // 0510 FMAND vi4 (04f0)
        v.rsqrt(0, 3, 3, 3);                                                // 0528 RSQRT Q (delay slot of 0520)
        if (r.vi[2] == r.vi[5])                                             // 0520 IBNE vi2, vi5 -> 0538
        {
            store<0x7u>(r.vf[4], CV::add(v.vf(0), v.vf(16)));               // 0530 | IADDIU vi7, 1
            ++r.vi[7];
        }
        if (r.vi[3] == r.vi[5])                                             // 0538 IBNE vi3, vi5 -> 0550
        {
            store<0x7u>(r.vf[4], CV::add(v.vf(0), v.vf(14)));               // 0548
            ++r.vi[7];
        }
        if (r.vi[4] == r.vi[5])                                             // 0550 IBNE vi4, vi5 -> 0580
        {
            store<0x7u>(r.vf[4], CV::add(v.vf(0), v.vf(15)));               // 0560
            ++r.vi[7];
            if (r.vi[7] == r.vi[8])                                         // 0570 IBEQ vi7, vi8 -> 0720: inside all edges
            {
                store<0x1u>(r.vf[3], CV::add(v.vf(0), v.lane(2, 3)));       // 0720 ADDw.x vf3 = depth | WAITQ
                store<0x7u>(r.vf[2], CV::mul(v.vf(2), v.qv()));             // 0728 MULq vf2
                r.vi[1] = 1;                                                // 0730
                return v.finish(ctx);
            }
        }
        store<0x1u>(r.vf[13], CV::mul(v.vf(13), v.vf(13)));                 // 0580 MUL.x vf13 (radius^2) | IADDIU vi8, 2
        r.vi[8] = 2;
        store<0x7u>(r.vf[2], CV::mul(v.vf(2), v.qv()));                     // 0588 MULq vf2 | WAITQ
        if (r.vi[7] == r.vi[8])                                             // 0590 IBNE vi7, vi8 -> 0648
        {
            // outside one edge: the nearest point of that edge (subroutine 0228), then 0740
            if (r.vi[2] != r.vi[5])                                         // 05a0 IBEQ vi2, vi5 -> 05d8
            {
                v.move(15, 5);                                              // 05b0
                r.vi[15] = 0x5C8 / 8;                                       // 05b8 BAL vi15, 0228
            }
            else if (r.vi[3] != r.vi[5])                                    // 05d8 IBEQ vi3, vi5 -> 0618
            {
                v.move(14, 15);                                             // 05e8
                v.move(15, 6);                                              // 05f0
                r.vi[15] = 0x608 / 8;                                       // 05f8 BAL
            }
            else
            {
                v.move(14, 16);                                             // 0618
                v.move(15, 7);                                              // 0620
                r.vi[15] = 0x638 / 8;                                       // 0628 BAL
            }
            v.nearestOnSegment();
            v.clipW(13, 16);                                                // 0740 CLIPw vf13 vs vf16.w | SQRT Q
            v.sqrtQ(16, 3);
            store<0x7u>(r.vf[1], CV::add(v.vf(0), v.vf(16)));               // 0748 ADD vf1 = nearest point
            store<0x7u>(r.vf[2], CV::sub(v.vf(12), v.vf(16)));              // 0750 SUB vf2
            r.vi[1] = v.fcand(0x1u);                                        // 0760 FCAND vi1, 1: r^2 > d^2
            store<0x1u>(r.vf[3], CV::add(v.vf(0), v.qv()));                 // 0768 ADDq.x vf3 = distance | WAITQ
            if (r.vi[1] == 0)                                               // 0770 IBEQ vi0, vi1 -> 0000
                return v.exit(0), v.finish(ctx);
            v.div(0, 3, 3, 0);                                              // 0788 DIV Q = 1 / distance
            store<0x7u>(r.vf[2], CV::mul(v.vf(2), v.qv()));                 // 0790 MULq vf2 | WAITQ
            return v.finish(ctx);                                           // 0798 E (vi1 = 1 from 0760)
        }
        // outside two edges: the nearest corner vf4
        store<0x7u>(r.vf[5], CV::sub(v.vf(4), v.vf(12)));                   // 0648 SUB vf5
        store<0x7u>(r.vf[1], CV::add(v.vf(0), v.vf(4)));                    // 0650 ADD vf1 = corner
        store<0x7u>(r.vf[2], CV::sub(v.vf(12), v.vf(4)));                   // 0658 SUB vf2
        store<0x7u>(r.vf[5], CV::mul(v.vf(5), v.vf(5)));                    // 0668 MUL vf5
        v.dotW(5, 5);                                                       // 0688..0698
        v.clipW(13, 5);                                                     // 06b8 CLIPw vf13 vs vf5.w | SQRT Q
        v.sqrtQ(5, 3);
        r.vi[1] = v.fcand(0x1u);                                            // 06d8 FCAND vi1, 1
        store<0x1u>(r.vf[3], CV::add(v.vf(0), v.qv()));                     // 06e0 ADDq.x vf3 | WAITQ
        if (r.vi[1] == 0)                                                   // 06e8 IBEQ vi0, vi1 -> 0000
            return v.exit(0), v.finish(ctx);
        v.div(0, 3, 3, 0);                                                  // 0700 DIV Q = 1 / distance
        store<0x7u>(r.vf[2], CV::mul(v.vf(2), v.qv()));                     // 0708 MULq vf2 | WAITQ
        v.finish(ctx);                                                      // 0710 E
    }

    struct Registrar
    {
        Registrar()
        {
            if (sa_env::off("SA_VU0_NATIVE"))
            {
                std::fprintf(stderr, "[sa-vu0] collision programs interpreted (SA_VU0_NATIVE=0)\n");
                return;
            }
            // the collision overlay's code from 0x000 (exits, subroutine and the programs: 245 pairs)
            constexpr uint64_t kOverlayHash = 0xBD552AA3D758E079ull;
            ps2RegisterVu0NativeRange(0x0020u, 0x0000u, 0x7A8u, kOverlayHash, &segmentTriangle, "SA VU0 segment vs triangle (0x020)");
            ps2RegisterVu0NativeRange(0x0068u, 0x0000u, 0x7A8u, kOverlayHash, &segmentTriangleFloat,
                                      "SA VU0 segment vs triangle, float inputs (0x068)");
            ps2RegisterVu0NativeRange(0x03A0u, 0x0000u, 0x7A8u, kOverlayHash, &sphereTriangle, "SA VU0 sphere vs triangle (0x3A0)");
        }
    } registrar;
}
