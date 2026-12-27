// No game code. Feed the shared verifier deterministic writes and GIF packets,
// then independently set up the register file and tap as a VIF1 run would.
#include "core/vu1/prelit_strip.h"
#include "core/vu1/verified_programs.h"

#include <cassert>
#include <limits>

namespace ps2vu1tap
{
    std::vector<std::vector<uint8_t>> *g_kicks = nullptr;
}

namespace
{
    using namespace core::vu1;
    constexpr uint32_t words[] = {1, 2, 3, 4};
    const Vu1UntimedProgram testImage{"fixture", 0, sizeof(words), words, nullptr};
    const Vu1UntimedProgram *testLookup(const char *name)
    {
        return std::strcmp(name, testImage.name) == 0 ? &testImage : nullptr;
    }

    bool decline = false;
    unsigned kicks = 1;
    Vu1UntimedResult simulateKick(const Vu1UntimedProgram &image, Vu1UntimedState &run, uint32_t pc, uint64_t budget)
    {
        assert(&image == &testImage && pc < image.bytes && budget > 0);
        assert(std::fegetround() == FE_TOWARDZERO);
        run.s.vi[2] = 7;
        run.data[16383] = 42;
        for (unsigned i = 0; i < kicks; ++i)
        {
            uint8_t packet[2] = {11, static_cast<uint8_t>(i)};
            run.kick(run.kickCtx, packet, sizeof(packet));
        }
        return decline ? Vu1UntimedResult::Error : Vu1UntimedResult::Ended;
    }

    struct Fixture
    {
        VerifiedPrograms<ProgramEntry, testLookup, simulateKick> verifier;
        ProgramEntry entries[2]{{"missing", true}, {"fixture", true}};
        Verification policy;
        VU1State live{};
        std::atomic<unsigned> unmatched{};
        uint8_t data[16384]{}, code[16384]{};
        ps2hle::MscalContext c{0, 23, 9, code, data};
        bool accept = true, native = false;
        unsigned requests = 0;
        std::vector<uint8_t> emitted;

        Fixture() { std::memcpy(code, words, sizeof(words)); }

        bool attempt()
        {
            const int before = std::fegetround();
            const bool handled = verifier.dispatch(c, &live, entries, unmatched, policy,
                [&](const ProgramEntry &, uint32_t) { return accept; },
                [&](const ProgramEntry &, uint32_t, const std::vector<uint8_t> &packet) {
                    assert(data[16383] == 0 && packet[0] == 11);
                    ++requests;
                    return native;
                },
                [&](const ProgramEntry &, const std::vector<uint8_t> &packet) {
                    assert(data[16383] == 42 && packet[0] == 11);
                    emitted.push_back(packet[1]);
                });
            assert(std::fegetround() == before);
            return handled;
        }

        void reference(bool correct = true)
        {
            assert(ps2vu1tap::g_kicks && data[16383] == 0);
            ps2vu1tap::g_kicks->push_back({11, 0});
            live.top = c.top;
            live.itop = c.itop;
            live.vi[2] = 7;
            data[16383] = correct ? 42 : 43;
            verifier.compareReference(c, &live, "expected test mismatch");
            assert(!ps2vu1tap::g_kicks && data[16383] == (correct ? 42 : 43));
            data[16383] = 0;
        }
    };

    void checkTranslationGuard()
    {
        Fixture f;
        auto &e = f.entries[1];
        f.code[15] ^= 1;
        assert(!f.attempt() && f.unmatched == 1);
        f.code[15] ^= 1;
        ++f.c.codeGeneration;
        f.c.startPc = 4;
        assert(!f.attempt() && e.declined == 1);
        f.c.startPc = 16;
        assert(!f.attempt() && e.declined == 2);
        f.c.startPc = 0;
        f.accept = false;
        assert(!f.attempt() && !ps2vu1tap::g_kicks);
        f.accept = true;
        decline = true;
        assert(!f.attempt() && e.declined == 3 && f.live.vi[2] == 0 && f.data[16383] == 0 && f.emitted.empty());
        decline = false;
        for (int i = 0; i < 128; ++i)
        {
            assert(!f.attempt() && !f.requests);
            f.reference();
        }
        assert(e.checked == 128 && !e.different);
        // Continuations need their own samples. Another tap must keep ownership.
        f.c.isMscnt = true;
        f.live.pc = 8;
        assert(!f.attempt());
        auto *tap = ps2vu1tap::g_kicks;
        assert(tap && !f.attempt() && ps2vu1tap::g_kicks == tap);
        f.reference();
        assert(e.samples[1] == 1);
        f.c.isMscnt = false;
        f.live.cycles = 9999;
        assert(f.attempt() && f.requests == 1 && f.emitted.size() == 1 && f.live.cycles == 9999);
        f.data[16383] = 0;
        kicks = 2;
        f.native = true;
        assert(f.attempt() && f.requests == 1 && f.emitted == std::vector<uint8_t>({0, 0, 1}));
        f.data[16383] = 0;
        kicks = 1;
        assert(f.attempt() && f.requests == 2 && f.emitted.size() == 3);
        f.data[16383] = 0;
        assert(e.samples[0] == 131);
        e.samples[0] = 1023;
        assert(!f.attempt());
        f.reference(false);
        assert(e.different == 1 && !f.attempt() && !ps2vu1tap::g_kicks);
        f.policy.verifyOnly = true;
        assert(!f.attempt());
        f.reference();
        assert(e.different == 1);
        for (bool strict : {false, true})
        {
            Fixture probe;
            probe.policy.compareFlags = strict;
            assert(!probe.attempt());
            probe.live.mac = 1;
            probe.reference();
            assert(probe.entries[1].flags == 1 && probe.entries[1].different == unsigned(strict));
        }
    }

    void checkPrelitStrip()
    {
        float k[16]{};
        k[0] = k[5] = k[10] = k[15] = 1;
        std::vector<PrelitVertex> batch;
        unsigned submitted = 0;
        bool accept = true, skip = false;
        StripSample sample{16, 32, 3, {0.5f, 0.25f, 1}, false};
        auto draw = [&](unsigned n) {
            return submitPrelitStrip<5>(n, k, {0.1f, 10000, 1.1f, 0.00001f}, batch,
                [&](unsigned i, PrelitVertex &v) {
                    v = {{1, 2, 3}, {0.5f, 0.25f, 1}, i, 0};
                    sample.skip = skip || i == 3;
                    return sample;
                },
                [&](const GSNativeDraw &d) {
                    ++submitted;
                    assert(d.vertexCount == 8 && d.drawCount == 8 && d.transient && d.vertexStride == 32);
                    assert(d.kind == GSNativeDraw::VcsWorld && d.vertices == batch.data());
                    assert(d.constantCount == 60 && d.constants[28] == 1 && d.constants[59] == 1);
                    const unsigned indices[] = {0, 1, 2, 2, 2, 2, 3, 4};
                    for (unsigned i = 0; i < batch.size(); ++i)
                        assert(batch[i].rgba == indices[i]);
                    return accept;
                });
        };
        assert(draw(2) == StripResult::InvalidCount && draw(6) == StripResult::InvalidCount);
        assert(draw(5) == StripResult::Sent);
        accept = false;
        assert(draw(5) == StripResult::Refused);
        skip = true;
        assert(draw(5) == StripResult::Empty);
        skip = false;
        sample.x = 18;
        assert(draw(5) == StripResult::Projection);
        sample.x = 16;
        ++sample.z;
        assert(draw(5) == StripResult::Depth);
        --sample.z;
        sample.stq[0] = std::numeric_limits<float>::quiet_NaN();
        assert(draw(5) == StripResult::Texcoords && submitted == 2);
    }
}

int main()
{
    checkTranslationGuard();
    checkPrelitStrip();
    std::puts("VU1 registration, sampling, fallback, packet replay and prelit strip checks passed");
}
