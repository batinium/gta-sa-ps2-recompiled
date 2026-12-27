// [core] Compare opt-in whole-program translations with an ordinary VIF1 run.
// One verifier per VIF1 thread. Keep the same entries for the life of the
// verifier and configure them before installing the MSCAL hooks.
#pragma once

#include "runtime/ps2_hle_survey.h"
#include "runtime/ps2_vu1_fast.h"
#include "runtime/ps2_vu1_tap.h"

#include <array>
#include <atomic>
#include <cfenv>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

namespace core::vu1
{
    struct ProgramEntry
    {
        const char *name;
        bool accelerate = false;
        bool enabled = true;
        const Vu1UntimedProgram *program = nullptr;
        std::atomic<unsigned> checked{}, different{}, declined{}, used{}, flags{};
        std::array<unsigned, 2048> samples{}; // one counter per possible entry PC
    };

    struct Verification
    {
        bool verifyOnly = false;
        bool reusePackets = true;
        bool compareFlags = true; // only relax this for a verified, game-specific reason
    };

    // The optional Entry subclass carries application-specific packet metadata.
    // Lookup and Execute have runtime defaults and can exercise a synthetic
    // instruction stream in a host test without a disc or a generated pack.
    template <class Entry = ProgramEntry, auto Lookup = vu1FindUntimed, auto Execute = vu1RunUntimed>
    class VerifiedPrograms
    {
        using Packets = std::vector<std::vector<uint8_t>>;
        Entry *resident = nullptr, *pending = nullptr;
        const uint8_t *code = nullptr;
        uint64_t generation = 0;
        uint32_t start = 0;
        bool compareFlags = true;
        alignas(16) std::array<uint8_t, 16384> data{};
        Packets predicted, observed;
        size_t kickCount = 0;
        VU1State output{};

        template <size_t N>
        Entry *matchUpload(const ps2hle::MscalContext &c, Entry (&entries)[N])
        {
            if (code == c.vuCode && generation == c.codeGeneration)
                return resident;
            code = c.vuCode;
            generation = c.codeGeneration;
            resident = nullptr;
            for (auto &entry : entries)
            {
                if (!entry.enabled)
                    continue;
                if (!entry.program)
                    entry.program = Lookup(entry.name);
                const auto *p = entry.program;
                // Only zero-based, contiguous images. Never identify one by
                // the tag or entry PC. Unrecognised uploads take the normal path.
                if (p && p->vuAddress == 0 && p->code && p->bytes && !(p->bytes & 7u) &&
                    p->bytes <= data.size() && std::memcmp(code, p->code, p->bytes) == 0)
                {
                    resident = &entry;
                    break;
                }
            }
            return resident;
        }

    public:
        // The caller may decline an entry (layout, batch, PC). tryNative must
        // leave the GS untouched on refusal. It sees the original mesh before
        // the VU result replaces it. emit forwards each surviving packet in order.
        template <size_t N, class Accept, class Native, class Emit>
        bool dispatch(const ps2hle::MscalContext &c, VU1State *live, Entry (&entries)[N],
                      std::atomic<unsigned> &unmatched, const Verification &policy,
                      Accept accept, Native tryNative, Emit emit)
        {
            if (!live || !c.vuCode || !c.vuData || pending || ps2vu1tap::g_kicks)
                return false;
            auto *entry = matchUpload(c, entries);
            if (!entry)
            {
                ++unmatched;
                return false;
            }
            if (!policy.verifyOnly && (!entry->accelerate || entry->different.load()))
                return false;
            const uint32_t pc = c.isMscnt ? live->pc : c.startPc;
            if (pc >= entry->program->bytes || (pc & 7u))
            {
                ++entry->declined;
                return false;
            }
            if (!accept(*entry, pc))
                return false;

            // Stage every write. Even a translation that kicked packets before
            // declining must leave the reference input and the GS intact.
            Vu1UntimedState run;
            run.s = *live;
            run.s.top = c.top;
            run.s.itop = c.itop;
            run.workingClip = live->clip & 0xffffffu;
            std::memcpy(data.data(), c.vuData, data.size());
            run.data = data.data();
            if (!policy.reusePackets)
                predicted.clear();
            kickCount = 0;
            run.kickCtx = this;
            run.kick = [](void *opaque, const uint8_t *packet, uint32_t bytes) {
                auto &self = *static_cast<VerifiedPrograms *>(opaque);
                if (self.kickCount == self.predicted.size())
                    self.predicted.emplace_back();
                self.predicted[self.kickCount++].assign(packet, packet + bytes);
            };
            const int rounding = std::fegetround();
            std::fesetround(FE_TOWARDZERO);
            auto result = Execute(*entry->program, run, pc, 65536u);
            std::fesetround(rounding);
            predicted.resize(kickCount);
            if (result != Vu1UntimedResult::Ended || run.error)
            {
                ++entry->declined;
                return false;
            }
            run.t += 1000u;
            Vu1Untimed::commitQ(run);
            Vu1Untimed::commitP(run);
            Vu1Untimed::commitFlags(run);

            // Count the first 128 calls separately at each PC, then check
            // every 1024th. The reference owns all output on verification calls.
            auto &samples = entry->samples[pc / 8];
            if (policy.verifyOnly || samples < 128 || (samples & 1023u) == 1023u)
            {
                start = pc;
                output = run.s;
                pending = entry;
                compareFlags = policy.compareFlags;
                observed.clear();
                ps2vu1tap::g_kicks = &observed;
                return false;
            }

            const bool native = predicted.size() == 1 && tryNative(*entry, pc, predicted.front());
            std::memcpy(c.vuData, data.data(), data.size());
            std::memcpy(live, &run.s, offsetof(VU1State, cycles));
            live->top = c.top;
            live->itop = c.itop;
            if (!native)
                for (auto &packet : predicted)
                    emit(*entry, packet);
            ++samples;
            ++entry->used;
            return true;
        }

        void compareReference(const ps2hle::MscalContext &c, const VU1State *live, const char *label)
        {
            auto *entry = pending;
            if (!entry)
                return;
            pending = nullptr;
            const bool ownTap = ps2vu1tap::g_kicks == &observed;
            if (ownTap)
                ps2vu1tap::g_kicks = nullptr;
            const bool packets = ownTap && predicted == observed;
            const bool memory = c.vuData && std::memcmp(data.data(), c.vuData, data.size()) == 0;
            const bool flags = live && live->mac == output.mac && live->status == output.status;
            const bool registers = live && std::memcmp(live, &output, offsetof(VU1State, mac)) == 0 &&
                                   live->clip == output.clip && live->top == output.top && live->itop == output.itop &&
                                   (flags || !compareFlags);
            if (live && !flags)
                ++entry->flags;
            ++entry->samples[start / 8];
            ++entry->checked;
            if (!(packets && memory && registers) && entry->different++ == 0)
            {
                if (live && !registers)
                {
                    for (size_t i = 0; i < offsetof(VU1State, mac); i += 4)
                    {
                        uint32_t expected, actual;
                        std::memcpy(&expected, reinterpret_cast<const uint8_t *>(&output) + i, 4);
                        std::memcpy(&actual, reinterpret_cast<const uint8_t *>(live) + i, 4);
                        if (expected != actual)
                        {
                            std::fprintf(stderr, "[%s] %s reg=%zu %x/%x\n", label, entry->name, i, expected, actual);
                            break;
                        }
                    }
                    std::fprintf(stderr, "[%s] clip=%x/%x top=%x/%x itop=%x/%x\n", label, output.clip, live->clip,
                                 output.top, live->top, output.itop, live->itop);
                }
                std::fprintf(stderr, "[%s] %s packets=%d data=%d registers=%d counts=%zu/%zu pc=%x/%x\n",
                             label, entry->name, packets, memory, registers, predicted.size(), observed.size(),
                             output.pc, live ? live->pc : 0u);
            }
        }
    };
}
