// [gta-recomp] SPU2 checks: a voice through the dry path and the reverb (psx-spx "Room" preset), Gaussian
// interpolation passing a constant, pitch modulation and noise producing output. Run by PS2X_IOP_BUILD_TESTS.
#include "emulator/core/iop_cpu.h"
#include "emulator/core/iop_memory.h"
#include "emulator/core/iop_spu2.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
    using ps2x::iop::detail::IopSpu2;

    int g_failures = 0;

    void check(bool ok, const char *what)
    {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        g_failures += ok ? 0 : 1;
    }

    // core c register offset (core 1 at +0x400; the 0x760 block at +0x28)
    void wr(IopSpu2 &spu, uint32_t core, uint32_t reg, uint16_t value) { spu.write16(core * 0x400u + reg, value); }
    void wrHiLo(IopSpu2 &spu, uint32_t core, uint32_t reg, uint32_t addr)
    {
        wr(spu, core, reg, static_cast<uint16_t>(addr >> 16));
        wr(spu, core, reg + 2u, static_cast<uint16_t>(addr));
    }

    // One ADPCM block at halfword address `at`: flags (loop start + end + repeat), shift 0, filter 0, every nibble n.
    void writeBlock(IopSpu2 &spu, uint32_t core, uint32_t at, uint8_t flags, uint8_t nibble)
    {
        wrHiLo(spu, core, 0x1A8, at); // TSA
        const uint16_t data = static_cast<uint16_t>(nibble * 0x1111u);
        wr(spu, core, 0x1AC, static_cast<uint16_t>(flags << 8)); // shift 0 / filter 0
        for (int i = 0; i < 7; ++i)
            wr(spu, core, 0x1AC, data);
    }

    struct Capture
    {
        std::vector<int16_t> samples; // stereo
    };

    std::vector<int16_t> run(IopSpu2 &spu, uint64_t &cycle, uint32_t frames)
    {
        std::vector<int16_t> out;
        spu.setSampleSink([&](const int16_t *s, uint32_t n) { out.insert(out.end(), s, s + n * 2u); });
        cycle += static_cast<uint64_t>(frames) * IopSpu2::kCyclesPerSample;
        spu.advanceTo(cycle);
        return out;
    }

    double rms(const std::vector<int16_t> &s, size_t from, size_t to)
    {
        double sum = 0.0;
        for (size_t i = from; i < to && i < s.size(); ++i)
            sum += double(s[i]) * s[i];
        return std::sqrt(sum / double(std::max<size_t>(1, to - from)));
    }

    // core 1 output, voice 0 playing a looping constant block at pitch 0x1000, envelope attack instant, sustain max
    void setupVoice(IopSpu2 &spu, uint8_t nibble)
    {
        const uint32_t core = 1;
        wr(spu, core, 0x19A, 0xC000); // ATTR: enable, unmute
        writeBlock(spu, core, 0x5000, 0x07, nibble);
        wr(spu, core, 0x000, 0x3FFF); // voice 0 vol L / R
        wr(spu, core, 0x002, 0x3FFF);
        wr(spu, core, 0x004, 0x1000); // pitch 48 kHz
        wr(spu, core, 0x006, 0x000F); // ADSR1: attack rate 0 (fastest), sustain level max
        wr(spu, core, 0x008, 0x0000); // ADSR2: sustain hold
        wrHiLo(spu, core, 0x1C0, 0x5000); // SSA
        wr(spu, core, 0x188, 1); // VMIXL / VMIXR voice 0
        wr(spu, core, 0x190, 1);
        wr(spu, core, 0x198, 0x0C00); // MMIX: voices dry
        spu.write16(0x760u + 0x28u, 0x3FFF); // core 1 MVOL L / R
        spu.write16(0x762u + 0x28u, 0x3FFF);
    }

    // [gta-recomp] No samples or DMA are needed to drive the capture clock.
    void testVoiceCaptureIrq()
    {
        for (uint32_t core = 0; core < 2; ++core)
        {
            IopSpu2 spu;
            constexpr auto step = IopSpu2::kCyclesPerSample;
            const uint32_t base = core == 0 ? 0x400u : 0xc00u;
            wrHiLo(spu, core, 0x19C, base);
            wr(spu, core, 0x19A, 0x40);
            spu.advanceTo(step);
            check(spu.takeIrq(), "silent voice 1 reaches the capture base");
            spu.advanceTo(step * 512u);
            check(!spu.takeIrq(), "capture does not wrap early");
            spu.advanceTo(step * 513u);
            check(spu.takeIrq(), "capture repeats after 512 samples");
            wrHiLo(spu, core, 0x19C, base + 0x201u);
            spu.advanceTo(step * 514u);
            check(spu.takeIrq(), "voice 3 uses the same cursor");
            wr(spu, core, 0x19A, 0);
            spu.advanceTo(step * 1026u);
            check(!spu.takeIrq(), "disabled capture interrupt stays quiet");
        }
    }

    void testDryAndGauss()
    {
        IopSpu2 spu;
        uint64_t cycle = 0;
        setupVoice(spu, 0x2);
        wr(spu, 1, 0x1A0, 1); // KON voice 0
        const auto out = run(spu, cycle, 4800);
        // a constant input (nibble 2 << 12 = 0x2000) through Gaussian: 0x2000 * 0x7F7F..0x7F81 / 0x8000, then
        // voice volume 0x7FFE and master 0x7FFE -> about 0x2000 * 0.996^3
        int16_t lo = 32767, hi = -32768;
        for (size_t i = 2000; i < out.size(); i += 2)
        {
            lo = std::min(lo, out[i]);
            hi = std::max(hi, out[i]);
        }
        std::printf("     dry constant: %d..%d\n", lo, hi);
        check(hi - lo <= 2 && lo > 0x1F00 && hi <= 0x2000, "Gaussian interpolation passes a constant (no ripple at block ends)");
    }

    void testReverb()
    {
        IopSpu2 spu;
        uint64_t cycle = 0;
        setupVoice(spu, 0x2);
        const uint32_t core = 1;
        // "Room" preset (psx-spx), addresses x4 for SPU2's halfword units (PSX units are 8 bytes)
        const uint16_t room[32] = {0x007D, 0x005B, 0x6D80, 0x54B8, 0xBED0, 0x0000, 0x0000, 0xBA80, 0x5800, 0x5300, 0x04D6,
                                   0x0333, 0x03F0, 0x0227, 0x0374, 0x01EF, 0x0334, 0x01B5, 0x0000, 0x0000, 0x0000, 0x0000,
                                   0x0000, 0x0000, 0x0000, 0x0000, 0x01B4, 0x0136, 0x00B8, 0x005C, 0x8000, 0x8000};
        // psx order: dAPF1 dAPF2 vIIR vCOMB1-4 vWALL vAPF1 vAPF2 mLSAME mRSAME mLCOMB1 mRCOMB1 mLCOMB2 mRCOMB2 dLSAME dRSAME
        //            mLDIFF mRDIFF mLCOMB3 mRCOMB3 mLCOMB4 mRCOMB4 dLDIFF dRDIFF mLAPF1 mRAPF1 mLAPF2 mRAPF2 vLIN vRIN
        const int addrIdx[22] = {0, 1, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29};
        const int volIdx[10] = {2, 3, 4, 5, 6, 7, 8, 9, 30, 31};
        const uint32_t esa = 0xF0000u, eea = 0xFFFFFu;
        wrHiLo(spu, core, 0x2E0, esa);
        wr(spu, core, 0x33C, static_cast<uint16_t>(eea >> 16));
        for (int i = 0; i < 22; ++i)
            wrHiLo(spu, core, 0x2E4u + 4u * i, static_cast<uint32_t>(room[addrIdx[i]]) * 4u);
        for (int i = 0; i < 10; ++i)
            spu.write16(0x774u + 0x28u + 2u * i, room[volIdx[i]]);
        wr(spu, core, 0x18C, 1); // VMIXEL / VMIXER voice 0
        wr(spu, core, 0x194, 1);
        wr(spu, core, 0x198, 0x0F00);      // MMIX: voices dry + wet
        spu.write16(0x764u + 0x28u, 0x3000); // EVOL L / R
        spu.write16(0x766u + 0x28u, 0x3000);
        wr(spu, core, 0x19A, 0xC080); // ATTR: + effects enable

        wr(spu, core, 0x1A0, 1); // KON
        auto out = run(spu, cycle, 48000 / 4);
        wr(spu, core, 0x1A4, 1); // KOFF: release (fast) - the dry signal stops, the reverb tail goes on
        wr(spu, core, 0x008, 0x0000);
        auto tail = run(spu, cycle, 48000);
        const double during = rms(out, out.size() / 2, out.size());
        const double tail0 = rms(tail, 4800, 9600);       // 50-100 ms after key off
        const double tail1 = rms(tail, 48000, 52800);     // 500-550 ms
        const double tailEnd = rms(tail, 86400, 96000);   // 0.9-1 s
        int32_t peak = 0;
        for (int16_t s : tail)
            peak = std::max<int32_t>(peak, std::abs(s));
        std::printf("     reverb: during %.0f, tail 0.05 s %.0f, 0.5 s %.0f, 1 s %.0f, peak %d\n", during, tail0, tail1, tailEnd, peak);
        check(tail0 > 50.0, "reverb leaves a tail after the voice stops");
        check(tail1 < tail0 && tailEnd < tail1, "the tail decays");
        check(peak < 32767, "reverb does not saturate");

        // the same with PS2X_SPU2_REVERB unset but EVOL 0: no tail
        spu.write16(0x764u + 0x28u, 0);
        spu.write16(0x766u + 0x28u, 0);
        auto silent = run(spu, cycle, 4800);
        check(rms(silent, 2400, silent.size()) < 1.0, "EVOL 0 mutes the reverb");
    }

    void testPmonNoise()
    {
        IopSpu2 spu;
        uint64_t cycle = 0;
        setupVoice(spu, 0x2);
        const uint32_t core = 1;
        // voice 1 = noise
        wr(spu, core, 0x010, 0x3FFF);
        wr(spu, core, 0x012, 0x3FFF);
        wr(spu, core, 0x014, 0x1000);
        wr(spu, core, 0x016, 0x000F);
        wrHiLo(spu, core, 0x1CC, 0x5000);
        wr(spu, core, 0x184, 0x2); // NON voice 1
        wr(spu, core, 0x188, 0x2); // only voice 1 to the output
        wr(spu, core, 0x190, 0x2);
        wr(spu, core, 0x19A, 0xC000 | (0xF << 10)); // fastest noise clock
        wr(spu, core, 0x1A0, 0x3);
        auto out = run(spu, cycle, 4800);
        check(rms(out, 2000, out.size()) > 1000.0, "noise voice produces noise");
        // pitch modulation: voice 1 modulated by voice 0 (constant +0x2000 -> factor 1.25): not silent, no crash
        wr(spu, core, 0x184, 0x0);
        wr(spu, core, 0x180, 0x2);
        wr(spu, core, 0x1A0, 0x3);
        out = run(spu, cycle, 4800);
        check(rms(out, 2000, out.size()) > 1000.0, "pitch-modulated voice plays");
    }

    // A core 0 voice reaches the output through core 1's external input, scaled by core 1's AVOL (0x790/0x792); BVOL
    // (0x794) is the AutoDMA input's. libsd's sceSdInit sets core 1 AVOL 0x7FFF, BVOL 0 - with the two swapped every
    // core 0 voice was silent (VCS: half its gunshots, doors, the bike screech).
    double core0Output(uint16_t core1Avol, uint16_t core1Bvol)
    {
        IopSpu2 spu;
        uint64_t cycle = 0;
        for (uint32_t core : {0u, 1u})
            wr(spu, core, 0x19A, 0xC000);
        writeBlock(spu, 0, 0x5000, 0x07, 0x2);
        wr(spu, 0, 0x000, 0x3FFF);
        wr(spu, 0, 0x002, 0x3FFF);
        wr(spu, 0, 0x004, 0x1000);
        wr(spu, 0, 0x006, 0x000F);
        wr(spu, 0, 0x008, 0x0000);
        wrHiLo(spu, 0, 0x1C0, 0x5000);
        wr(spu, 0, 0x188, 1);
        wr(spu, 0, 0x190, 1);
        wr(spu, 0, 0x198, 0x0FF0); // libsd's MMIX: core 0 voices dry and wet
        wr(spu, 1, 0x198, 0x0FFC); // core 1 also takes the external input (core 0) dry
        spu.write16(0x760u, 0x3FFF); // core 0 MVOL
        spu.write16(0x762u, 0x3FFF);
        spu.write16(0x788u, 0x3FFF); // core 1 MVOL
        spu.write16(0x78Au, 0x3FFF);
        spu.write16(0x790u, core1Avol);
        spu.write16(0x792u, core1Avol);
        spu.write16(0x794u, core1Bvol);
        spu.write16(0x796u, core1Bvol);
        wr(spu, 0, 0x1A0, 1); // KON core 0 voice 0
        const auto out = run(spu, cycle, 4800);
        return rms(out, 2000, out.size());
    }

    void testCore0IntoCore1()
    {
        const double libsdDefaults = core0Output(0x7FFF, 0), noAvol = core0Output(0, 0x7FFF);
        std::printf("     core 0 voice at the output: %.0f with libsd's volumes, %.0f with core 1 AVOL 0\n", libsdDefaults, noAvol);
        check(libsdDefaults > 1000.0, "a core 0 voice is heard with libsd's default volumes (core 1 AVOL 0x7FFF)");
        check(noAvol < 1.0, "core 1 AVOL 0 silences core 0 (BVOL does not carry it)");
    }

    // [sa] host sound replacement: the voice's sample comes from host PCM, resampled by the voice's pitch relative to the
    // disc rate; the voice's state (ENDX, ENVX) stays the ADPCM's; a longer replacement plays on as a tail until key-off.
    double frequencyOf(const std::vector<int16_t> &stereo, size_t from, size_t to) // zero crossings of the left channel
    {
        size_t crossings = 0;
        for (size_t i = from + 2; i < to && i < stereo.size(); i += 2)
            crossings += (stereo[i - 2] < 0) != (stereo[i] < 0);
        return crossings / 2.0 / ((to - from) / 2.0 / 48000.0);
    }

    void testHostVoice()
    {
        using ps2x::iop::detail::HostPcm;
        using ps2x::iop::detail::HostSound;
        auto pcm = std::make_shared<HostPcm>();
        pcm->rate = 32000;
        pcm->samples.resize(32000); // 1 s of 500 Hz
        for (size_t i = 0; i < pcm->samples.size(); ++i)
            pcm->samples[i] = static_cast<int16_t>(12000.0 * std::sin(2.0 * 3.14159265358979 * 500.0 * double(i) / 32000.0));
        pcm->loop = true;
        auto sound = std::make_shared<HostSound>();
        sound->discRate = 24000; // pitch 0x800 plays it as recorded
        sound->setPcm(pcm);
        uint32_t asked = 0;
        IopSpu2::setHostVoiceHook([&](const uint16_t *, uint32_t, uint32_t ssa, double &) -> std::shared_ptr<HostSound> {
            ++asked;
            return ssa == 0x5000u ? sound : nullptr;
        });
        {
            IopSpu2 spu;
            uint64_t cycle = 0;
            setupVoice(spu, 0x2);
            wr(spu, 1, 0x004, 0x0800); // pitch: 24 kHz = the disc rate
            wr(spu, 1, 0x1A0, 1);
            auto out = run(spu, cycle, 48000 / 2);
            const double f1 = frequencyOf(out, 4800, out.size());
            wr(spu, 1, 0x004, 0x1000); // twice the disc rate: an octave up (an engine revving)
            out = run(spu, cycle, 48000 / 2);
            const double f2 = frequencyOf(out, 4800, out.size());
            std::printf("     host voice: %.0f Hz at pitch 0x800 (disc rate), %.0f Hz at 0x1000, asked %u\n", f1, f2, asked);
            check(std::abs(f1 - 500.0) < 10.0, "a replacement plays at its own rate when the pitch is the disc rate");
            check(std::abs(f2 - 1000.0) < 20.0, "the voice's pitch scales the replacement");
            IopSpu2::setHostVoicesEnabled(false);
            out = run(spu, cycle, 4800);
            check(frequencyOf(out, 2400, out.size()) < 50.0 && rms(out, 2400, out.size()) > 1000.0, "off: the voice plays the ADPCM again");
            IopSpu2::setHostVoicesEnabled(true);
        }
        {
            // one-shot: a single end block (28 samples at pitch 0x800 = 56 output samples), the replacement is 1 s long
            IopSpu2 spu;
            uint64_t cycle = 0;
            setupVoice(spu, 0x2);
            writeBlock(spu, 1, 0x5000, 0x01, 0x2); // end, no loop
            wr(spu, 1, 0x004, 0x0800);
            pcm->loop = false;
            wr(spu, 1, 0x1A0, 1);
            auto out = run(spu, cycle, 4800);
            const uint16_t endx = spu.read16(0x400u + 0x340u), envx = spu.read16(0x400u + 0x00Au);
            std::printf("     host tail: ENDX %04x ENVX %04x, rms after the voice ended %.0f\n", endx, envx, rms(out, 2400, out.size()));
            check((endx & 1u) != 0u && envx == 0u, "the game sees the voice end as before");
            check(rms(out, 2400, out.size()) > 3000.0, "the longer replacement plays on (tail)");
            wr(spu, 1, 0x008, 0x0000); // release rate fastest
            wr(spu, 1, 0x1A4, 1);      // key-off releases the tail
            out = run(spu, cycle, 4800);
            check(rms(out, 2400, out.size()) < 1.0, "key-off releases a tail");
            IopSpu2::setHostTail(false);
            wr(spu, 1, 0x1A0, 1);
            out = run(spu, cycle, 4800);
            check(rms(out, 2400, out.size()) < 1.0, "tail off: cut where the disc sound ends");
            IopSpu2::setHostTail(true);
        }
        IopSpu2::setHostVoiceHook(nullptr);
    }

    // [sa] The whole mix, sample for sample: 20 s of random register writes (both cores, all voices, loops, sweeps, pitch
    // modulation, noise, reverb work areas of every size, AutoDMA), everything that can be read back included, against
    // the sum the mixer gave before it was made faster. Limiter off: its float steps may differ between compilers.
    void testSameSamples()
    {
        // before the first IopSpu2 of this test reads it
#if defined(_WIN32)
        _putenv("PS2X_AUDIO_LIMITER=0");
#else
        setenv("PS2X_AUDIO_LIMITER", "0", 1);
#endif
        uint32_t seed = 0x1234567u;
        auto rnd = [&](uint32_t n) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return seed % n;
        };
        uint64_t sum = 14695981039346656037ull, reverbed = 0;
        auto add = [&](uint16_t v) { sum = (sum ^ v) * 1099511628211ull; };
        IopSpu2 spu;
        uint64_t cycle = 0;
        std::vector<uint8_t> ram(0x10000);
        for (uint8_t &b : ram)
            b = static_cast<uint8_t>(rnd(256));
        for (size_t i = 0; i < ram.size(); i += 16) // ADPCM headers: a valid shift, sometimes an end or a loop
        {
            ram[i] = static_cast<uint8_t>(rnd(13) | (rnd(5) << 4));
            ram[i + 1] = static_cast<uint8_t>(rnd(12) == 0 ? rnd(8) : 0);
        }
        for (uint32_t core : {0u, 1u})
        {
            wr(spu, core, 0x19A, 0xC080);
            wrHiLo(spu, core, 0x1A8, 0x5000 + core * 0x8000);
            spu.dmaTransfer(core, ram.data(), static_cast<uint32_t>(ram.size()), 0, static_cast<uint32_t>(ram.size()), true);
            wr(spu, core, 0x198, 0x0FFF);
        }
        for (uint32_t step = 0; step < 20000; ++step)
        {
            const uint32_t core = rnd(2), voice = rnd(24);
            switch (rnd(14))
            {
            case 0: wr(spu, core, voice * 16u + rnd(2) * 2u, static_cast<uint16_t>(rnd(4) ? rnd(0x8000) : rnd(0x10000))); break;
            case 1: wr(spu, core, voice * 16u + 4u, static_cast<uint16_t>(rnd(0x4000))); break;
            case 2: wr(spu, core, voice * 16u + 6u + rnd(2) * 2u, static_cast<uint16_t>(rnd(0x10000))); break;
            case 3: wrHiLo(spu, core, 0x1C0u + voice * 12u, 0x5000u + rnd(0x2000) * 8u); break;
            case 4: case 5: case 6: wr(spu, core, 0x1A0u + rnd(2) * 2u, static_cast<uint16_t>(rnd(0x10000))); break; // key on
            case 7: wr(spu, core, 0x1A4u + rnd(2) * 2u, static_cast<uint16_t>(rnd(0x10000) & rnd(0x10000))); break;
            case 8: wr(spu, core, 0x188u + rnd(8) * 2u, static_cast<uint16_t>(rnd(0x10000))); break; // the voice mix masks
            case 9: wr(spu, core, rnd(2) ? 0x180u : 0x184u, static_cast<uint16_t>(rnd(0x10000) & rnd(0x10000) & rnd(0x10000))); break;
            case 10: spu.write16(0x760u + core * 0x28u + rnd(8) * 2u, static_cast<uint16_t>(rnd(0x4000))); break;
            case 11: spu.write16(0x774u + core * 0x28u + rnd(10) * 2u, static_cast<uint16_t>(rnd(0x10000))); break;
            case 12:
                if (rnd(4) == 0)
                    wrHiLo(spu, core, 0x2E0, rnd(3) ? 0xE0000u + rnd(0x10000) : 0xEFF00u + rnd(0x100)); // the work area's start
                else if (rnd(6) == 0)
                    wr(spu, core, 0x33C, static_cast<uint16_t>(0xEu + rnd(2)));
                else
                    wrHiLo(spu, core, 0x2E4u + 4u * rnd(22), rnd(3) ? rnd(0x8000) : rnd(0x100000));
                break;
            default:
                wr(spu, core, 0x1B0, static_cast<uint16_t>(1u << core));
                spu.dmaTransfer(core, ram.data(), static_cast<uint32_t>(ram.size()), rnd(0x40) * 0x400u, 0x800, true);
                wr(spu, core, 0x1B0, static_cast<uint16_t>(rnd(8) ? 1u << core : 0u));
                break;
            }
            for (const int16_t s : run(spu, cycle, 48))
                add(static_cast<uint16_t>(s));
            const uint32_t v2 = rnd(24);
            add(spu.read16(core * 0x400u + v2 * 16u + 0xAu)); // ENVX
            add(spu.read16(core * 0x400u + 0x340u));          // ENDX
            add(spu.read16(core * 0x400u + 0x1C0u + v2 * 12u + 10u)); // NAX
        }
        // the sound RAM holds the reverb's work areas
        for (uint32_t core : {0u, 1u})
        {
            wrHiLo(spu, core, 0x1A8, 0xE0000);
            for (uint32_t i = 0; i < 0x20000; ++i)
            {
                const uint16_t w = spu.read16(core * 0x400u + 0x1ACu);
                reverbed += w != 0;
                add(w);
            }
        }
        std::printf("     random mix: sum %016llx, %llu words of reverb\n", static_cast<unsigned long long>(sum),
                    static_cast<unsigned long long>(reverbed));
        check(sum == 0xb4f76a51d03964f6ull, "every sample is what the mixer always made");
        check(reverbed > 10000, "the reverb took part");
    }

    // [sa] IopCpuCore::runPlain against executeInstruction: made-up programs, the same registers and memory after the same number of
    // instructions. Registers mostly point into a small part of RAM; some programs branch in delay slots, divide by 0, overflow.
    void testPlainRuns()
    {
        using namespace ps2x::iop::detail;
        uint64_t state = 88172645463325252ull;
        auto next = [&] {
            state ^= state << 13;
            state ^= state >> 7;
            return static_cast<uint32_t>((state ^= state << 17) >> 16);
        };
        static IopMemory one, two;
        IopCpuCore slow(one), fast(two);
        uint64_t plain = 0, alone = 0, differ = 0;
        constexpr uint32_t kCode = 0x20000u, kWords = 512u;
        const uint8_t functs[] = {0x00, 0x02, 0x03, 0x04, 0x06, 0x07, 0x08, 0x09, 0x10, 0x11, 0x12, 0x13, 0x18, 0x19, 0x1A, 0x1B, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2A, 0x2B, 0x0C};
        const uint8_t ops[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x20, 0x21, 0x22, 0x23, 0x23, 0x23, 0x24, 0x25, 0x26, 0x28, 0x29, 0x2A, 0x2B, 0x2B, 0x2B, 0x2E, 0x3F};
        for (uint32_t program = 0; program < 20000u && differ == 0; ++program)
        {
            for (uint32_t i = 0; i < kWords; ++i)
            {
                uint32_t code;
                const uint32_t regs = (next() & 31u) << 21 | (next() & 31u) << 16;
                if (next() % 3u == 0u)
                    code = regs | (next() & 0xFFC0u) | functs[next() % sizeof(functs)];
                else
                {
                    const uint32_t op = ops[next() % sizeof(ops)];
                    const uint32_t imm = op >= 0x20u ? (next() & 0xFCu) | (next() % 40u == 0u ? next() & 3u : 0u) : op >= 4u && op <= 7u ? (next() % 32u - 16u) & 0xFFFFu : next() & 0xFFFFu;
                    code = op << 26 | (op == 1u ? (regs & 0x03E00000u) | (next() & 0x11u) << 16 : regs) | imm;
                    if (op == 2u || op == 3u)
                        code = op << 26 | (kCode >> 2) | next() % kWords;
                }
                one.write32(kCode + i * 4u, code);
                two.write32(kCode + i * 4u, code);
            }
            IopCpuState a;
            for (uint32_t i = 1; i < 32u; ++i)
                a.gpr[i] = next() % 6u ? ((next() & 3u) << 30) * (next() % 2u) % 0xC0000000u | 0x30000u + (next() % 0x1000u & ~3u) : next() % 3u ? next() % 9u - 4u : next();
            a.pc = kCode | (next() & 1u ? 0x80000000u : 0u);
            IopCpuState b = a;
            for (int round = 0; round < 200 && !a.stopped; ++round)
            {
                const uint32_t n = fast.runPlain(b, 1u + next() % 64u);
                for (uint32_t i = 0; i < n; ++i)
                    (void)slow.executeInstruction(a);
                plain += n;
                if (n == 0u) // the other ones one by one on both sides
                {
                    ++alone;
                    (void)slow.executeInstruction(a);
                    (void)fast.executeInstruction(b);
                }
                const bool same = a.gpr == b.gpr && a.hi == b.hi && a.lo == b.lo && a.pc == b.pc && a.cop0 == b.cop0 && a.pendingLoad == b.pendingLoad &&
                                  (!a.pendingLoad || (a.pendingLoadReg == b.pendingLoadReg && a.pendingLoadValue == b.pendingLoadValue)) &&
                                  a.branchPending == b.branchPending && a.branchTarget == b.branchTarget && a.exception == b.exception && a.yielded == b.yielded;
                if (!same)
                {
                    ++differ;
                    std::printf("     program %u, round %d: pc %08x / %08x after %u\n", program, round, a.pc, b.pc, n);
                    break;
                }
                if (IopMemory::physicalAddress(a.pc) - kCode >= kWords * 4u)
                    a.pc = b.pc = kCode + (next() % kWords) * 4u;
            }
            if (program % 64u == 0u)
                differ += std::memcmp(one.ram().data(), two.ram().data(), one.ram().size()) != 0;
        }
        std::printf("     %llu instructions in plain runs, %llu on their own\n", static_cast<unsigned long long>(plain), static_cast<unsigned long long>(alone));
        check(differ == 0, "plain runs leave what the instructions one by one leave");
        check(plain > 4u * alone, "most instructions are plain ones");
    }

    void testPlainSpeed() // a copy loop with a sum, as the sound driver has them
    {
        using namespace ps2x::iop::detail;
        static IopMemory memory;
        IopCpuCore core(memory);
        const uint32_t loop[] = {0x8C820000u /* lw v0,0(a0) */, 0x24840004u, 0x00621821u /* addu v1,v1,v0 */, 0xACA20000u /* sw v0,0(a1) */,
                                 0x24A50004u, 0x24C6FFFFu, 0x14C0FFF9u /* bne a2,zero,loop */, 0x00000000u};
        for (uint32_t i = 0; i < 8u; ++i)
            memory.write32(0x20000u + i * 4u, loop[i]);
        for (const bool fast : {false, true})
        {
            uint64_t done = 0;
            const auto start = std::chrono::steady_clock::now();
            for (int turn = 0; turn < 400; ++turn)
            {
                IopCpuState cpu;
                cpu.pc = 0x20000u;
                cpu.gpr[4] = 0x30000u;
                cpu.gpr[5] = 0x50000u;
                cpu.gpr[6] = 8192u;
                for (uint32_t left = 8u * 8192u - 8u; left != 0u;)
                {
                    const uint32_t n = fast ? core.runPlain(cpu, left) : (core.executeInstruction(cpu) ? 1u : 0u);
                    left -= n;
                    done += n;
                }
            }
            std::printf("     %s: %.1f ns an instruction\n", fast ? "plain runs" : "one by one",
                        std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / double(done));
        }
    }
}

int main()
{
    testVoiceCaptureIrq();
    testPlainRuns();
    testPlainSpeed();
    testDryAndGauss();
    testCore0IntoCore1();
    testReverb();
    testPmonNoise();
    testHostVoice();
    testSameSamples();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
