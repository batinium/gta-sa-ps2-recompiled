// [gta-recomp] SPU2 (PS2 sound processor) as seen from the IOP: registers at 0x1F900000..0x1F9007FF, 2 MB of
// sound RAM, transfers from IOP DMA channels 4 / 7 and the manual data port, 2 cores x 24 ADPCM voices with
// pitch / ADSR / loops, Gaussian interpolation, pitch modulation, noise, reverb, AutoDMA PCM input, IRQ-address
// interrupts and a 48 kHz stereo mix handed to the host.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace ps2x::iop::detail
{
    // [sa] Host sound replacement: PCM a voice plays in place of the ADPCM in SPU RAM. The voice itself runs as before
    // (envelope, ENDX, loops, IRQ address, pitch modulation source): only its sample before the envelope comes from here.
    struct HostPcm
    {
        std::vector<int16_t> samples; // mono
        uint32_t rate = 48000;        // the PCM's own rate
        uint32_t loopStart = 0;       // sample where a loop restarts
        bool loop = false;
    };
    // One replaceable sound, owned by the provider. `pcm` is null until the provider decoded it (the voice plays the
    // SPU RAM's sound until then; a looping voice switches over at its next loop).
    struct HostSound
    {
        uint32_t discRate = 48000; // the rate the disc sound was made for: pitch 0x1000 * discRate / 48000 = played as recorded
        float gain = 1.0f;
        std::atomic<uint64_t> plays{0}, voiceSamples{0};
        std::shared_ptr<const HostPcm> pcm() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_pcm;
        }
        void setPcm(std::shared_ptr<const HostPcm> p)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_pcm = std::move(p);
        }

    private:
        mutable std::mutex m_mutex;
        std::shared_ptr<const HostPcm> m_pcm;
    };
    // Called at every key-on (on the thread that writes the SPU2 registers) with SPU RAM and the voice's start address
    // (halfwords). Returns the replacement or null; `startSeconds`: where in it to start (a sound keyed on from the middle
    // of its data). Must be quick: the IOP waits.
    using HostVoiceHook =
        std::function<std::shared_ptr<HostSound>(const uint16_t *ram, uint32_t ramHalfwords, uint32_t ssa, double &startSeconds)>;

    class IopSpu2
    {
    public:
        // [sa] Every instance asks this hook at each key-on (null = none). Set once at start-up. `setHostVoicesEnabled(false)`:
        // every voice plays its ADPCM again at once (replacements stay attached and play again when switched back on). `hostTail`: a replacement longer than the disc sound keeps
        // playing after the voice ended (without changing anything the game reads), until it ends, the voice is keyed on
        // again or keyed off. false: it is cut where the disc sound ends.
        static void setHostVoiceHook(HostVoiceHook hook);
        static void setHostVoicesEnabled(bool on);
        static void setHostTail(bool on);
        struct HostVoiceStats
        {
            uint64_t keyOns = 0, replaced = 0, pending = 0, lateStarts = 0, tails = 0;
            uint32_t activeNow = 0;
        };
        static HostVoiceStats hostVoiceStats();

        static constexpr uint32_t kRegBase = 0x1F900000u;
        static constexpr uint32_t kRegSize = 0x800u;
        static constexpr uint32_t kRamHalfwords = 0x100000u; // 2 MB
        static constexpr uint32_t kCyclesPerSample = 768u;   // 36.864 MHz / 48 kHz

        using SampleSink = std::function<void(const int16_t *stereo, uint32_t frames)>;

        IopSpu2();
        void reset();

        [[nodiscard]] uint16_t read16(uint32_t offset);
        void write16(uint32_t offset, uint16_t value);

        // An IOP DMA on channel 4 (core 0) / 7 (core 1). Returns the cycles until the transfer counts as done.
        uint64_t dmaTransfer(uint32_t core, uint8_t *iopRam, uint32_t iopRamSize, uint32_t madr, uint32_t bytes, bool toSpu);

        // Advance to IOP cycle `cycle`, mixing one stereo sample per 768 cycles.
        void advanceTo(uint64_t cycle);
        [[nodiscard]] bool takeIrq() noexcept
        {
            const bool irq = m_irqPending;
            m_irqPending = false;
            return irq;
        }
        void setSampleSink(SampleSink sink) { m_sink = std::move(sink); }

    private:
        struct Sweep // a volume register's current level and its sweep envelope counter
        {
            int16_t level = 0;
            uint32_t counter = 0;
        };

        struct Voice
        {
            uint16_t volL = 0, volR = 0, pitch = 0, adsr1 = 0, adsr2 = 0;
            Sweep curVolL, curVolR;
            uint32_t ssa = 0, lsa = 0, nax = 0;
            bool lsaSetBySoftware = false;
            // decoder: samples[0..2] are the last three of the previous block (Gaussian interpolation reads 4)
            int16_t samples[3 + 28]{};
            int32_t hist1 = 0, hist2 = 0;
            uint32_t counter = 0; // 4.12: position within the decoded block
            int16_t out = 0;      // VxOUTX: last output after the envelope (pitch modulation source for voice + 1)
            bool blockValid = false;
            uint8_t blockFlags = 0;
            uint32_t blockAddr = 0;
            // envelope
            enum class Phase : uint8_t { Off, Attack, Decay, Sustain, Release } phase = Phase::Off;
            int32_t level = 0;
            uint32_t envCounter = 0;
            int32_t dbgPeak = 0, dbgSamplePeak = 0; // PS2X_SPU2_VOICE_LOG
            // [sa] host replacement (setHostVoiceHook): `host` chosen at key-on, `hostPcm` what plays (null while pending)
            std::shared_ptr<HostSound> host;
            std::shared_ptr<const HostPcm> hostPcm;
            double hostPos = 0.0;
            bool hostDone = false;
            bool hostTail = false;       // the voice ended, the replacement plays on
            Phase tailPhase = Phase::Off; // the tail's own envelope, going on from the voice's at its end
            int32_t tailLevel = 0;
            uint32_t tailEnvCounter = 0;
        };

        struct Core
        {
            std::array<Voice, 24> voices{};
            uint16_t attr = 0, mmix = 0, admas = 0, statx = 0x80;
            uint32_t vmixL = 0, vmixR = 0, vmixEL = 0, vmixER = 0, pmon = 0, non = 0, endx = 0;
            uint32_t irqa = 0, tsa = 0;
            uint32_t konLatch = 0, kofLatch = 0;
            uint16_t mvolL = 0, mvolR = 0, evolL = 0, evolR = 0, avolL = 0, avolR = 0, bvolL = 0, bvolR = 0;
            Sweep curMvolL, curMvolR;
            std::array<uint16_t, 0x200> raw{}; // last written value of every core register (fallback reads)
            std::deque<std::pair<int16_t, int16_t>> adma; // AutoDMA input FIFO
            uint32_t admaReadPos = 0; // halfword offset in the input buffer, for IRQ checks
            // noise generator (ATTR bits 8-13)
            int32_t noiseTimer = 0;
            uint16_t noiseLevel = 0;
            // reverb: work area ESA..EEA (halfwords), the 22 address registers 0x2E4..0x338 (dAPF1, dAPF2, mLSAME ...
            // mRAPF2 in psx-spx order) and the 10 volumes 0x774..0x786 (vIIR, vCOMB1-4, vWALL, vAPF1, vAPF2, vLIN, vRIN)
            uint32_t esa = 0, eea = 0, revbPos = 0;
            uint32_t revbAddr[22]{};
            int16_t revbVol[10]{};
            int16_t revbIn[2][128]{}, revbOut[2][128]{}; // 48 kHz rings for the 39-tap resampler (64 entries, mirrored)
            uint32_t revbTick = 0;
        };

        void writeCore(uint32_t core, uint32_t reg, uint16_t value);
        uint16_t readCore(uint32_t core, uint32_t reg);
        void keyOn(Core &c, uint32_t coreIndex, uint32_t mask);
        void keyOff(Core &c, uint32_t mask);
        void decodeBlock(Core &c, uint32_t coreIndex, Voice &v);
        int32_t voiceSample(Core &c, uint32_t coreIndex, uint32_t voiceIndex);
        static int32_t hostSample(Voice &v, uint32_t step); // [sa] next replacement sample (pre-envelope), advances it
        int32_t tailSample(Voice &v);                       // [sa] a voice's tail after the end, post-envelope
        static void stepNoise(Core &c);
        void reverb(Core &c, int32_t inL, int32_t inR, int32_t &outL, int32_t &outR);
        void stepEnvelope(Voice &v);
        void mixOne(int16_t &outL, int16_t &outR);
        void checkIrq(uint32_t addressLo, uint32_t addressHi); // halfword range [lo, hi)
        static int16_t fixedVolume(uint16_t reg, Sweep &current);

        std::vector<uint16_t> m_ram;
        std::array<Core, 2> m_cores{};
        uint16_t m_irqInfo = 0;
        uint16_t m_spdif[8]{};
        bool m_irqPending = false;
        uint64_t m_cycle = 0;
        uint64_t m_nextSampleCycle = 0;
        SampleSink m_sink;
        std::vector<int16_t> m_outBuffer;
        struct Stats // PS2X_TRACE_SPU2=1
        {
            uint64_t keyOns = 0, dmaBytes = 0, admaSamples = 0, irqs = 0, frames = 0;
            uint64_t wetSamples[2]{}, reverbSamples[2]{}, pmonSamples = 0, noiseSamples = 0;
            int32_t reverbPeak = 0;
            int32_t peak = 0;
            uint32_t maxActive = 0;
            uint64_t limited = 0; // samples the limiter attenuated
            // [gta-recomp] stereo diagnostics: energy and cross products of the voices' pan (after their volumes), the
            // AutoDMA input (music / speech streams) and the output (PS2X_TRACE_SPU2 prints them as L/R correlation)
            double voiceLL = 0, voiceRR = 0, voiceLR = 0, admaLL = 0, admaRR = 0, admaLR = 0, outLL = 0, outRR = 0, outLR = 0;
        } m_stats;
        void reportStats();
        // PS2X_SPU2_TRACE=<file>: every register write and DMA of this instance to <file>.<n> (n = instances made
        // before it) - the emulated IOP's and a native driver's SPU2 compared write for write (tools/soundcheck.py)
        std::FILE *m_trace = nullptr;
        // [gta-recomp] soft limiter on the final mix (PS2X_AUDIO_LIMITER=0 off)
        bool m_limiter = [] { const char *v = std::getenv("PS2X_AUDIO_LIMITER"); return !(v && v[0] == '0'); }();
        float m_limGain = 1.0f;
        bool m_voiceLog = std::getenv("PS2X_SPU2_VOICE_LOG") != nullptr; // key-ons and sounding voices every 0.1 s
        // [sa] PS2X_SPU2_VOICE_DUMP=<file>: the voices' dry sum (both cores, after voice volumes, before the AutoDMA input,
        // reverb and master volume) as 48 kHz stereo 16-bit PCM behind a 44-byte header, to <file>.<instance> (test aid:
        // sound effects measured without the radio / speech streams)
        // and to <file>.<instance>.host only the voices that have a host replacement attached (whether it plays or not)
        std::FILE *m_voiceDump = nullptr, *m_hostDump = nullptr;
        int32_t m_voiceDumpL = 0, m_voiceDumpR = 0, m_hostDumpL = 0, m_hostDumpR = 0;
        void reportVoices();
        uint32_t m_instance = 0;
    };
}
