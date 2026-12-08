// See rig.h.
#include "debug/rig.h"

#include "ps2_runtime.h"
#include "runtime/ps2_control.h"
#include "runtime/gs/gs_hw.h" // gsdraws
#include "runtime/gs/gs_frontend.h" // gsZbufReport (gsdraws)
#include "game/sa_hle_untimed.h" // untimed
#include "game/sa_hle_vehicles.h" // gsdraws / hle vehicles: vehicle path reasons
#include "rhi/rhi.h"           // perfab
#include "util/strfmt.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"   // [sa] bugs3: inSpan / load / store
#include "game/sa_trainer.h" // [sa] bugs3: addFrameCallback (the game-thread queue), guestAvailable

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace gtasa
{
    bool armWatch(const char *spec); // debug/watch.cpp
}

namespace gtasa::rig
{
    namespace
    {
        constexpr uint32_t kRamSize = PS2_RAM_SIZE; // EE RAM ([sa] 64 MB, see ps2_memory.h)
        constexpr uint32_t kRamMask = kRamSize - 1u;

        uint8_t *g_rdram = nullptr;
        std::atomic<uint64_t> g_frames{0};
        std::atomic<bool> g_paused{false};
        std::mutex g_jobsMutex;
        std::deque<std::function<void(uint8_t *, R5900Context *, PS2Runtime *)>> g_jobs;
        FILE *g_trace = nullptr; // "trace": game thread only
        std::vector<std::pair<uint32_t, uint32_t>> g_traceSpans;

        void stopTrace()
        {
            if (g_trace)
                std::fclose(g_trace);
            g_trace = nullptr;
        }

        bool parseU32(const std::string &text, uint32_t &out)
        {
            if (text.empty())
                return false;
            char *end = nullptr;
            const unsigned long v = std::strtoul(text.c_str(), &end, 0);
            if (!end || *end)
                return false;
            out = static_cast<uint32_t>(v);
            return true;
        }

        std::vector<std::string> words(const std::string &args)
        {
            std::istringstream in(args);
            std::vector<std::string> out;
            for (std::string w; in >> w;)
                out.push_back(w);
            return out;
        }

        // [sa] bugs3: the folded address is bounded too (in the last 3 bytes of RAM the copy ran past the block): 0 there
        float loadF32(uint32_t addr) { return sa_guest::load<float>(g_rdram, addr & kRamMask, sa_guest::inSpan(addr & kRamMask, 4)); }

        // [sa] bugs3: the game-thread queue below runs from the trainer's frame callback (install); without the trainer
        // (SA_TRAINER=0, or its frame hook failed) a queued job never runs, so the commands that need it refuse at once
        bool noGameThread(const ps2control::Reply &reply)
        {
            if (gtasa::trainer::guestAvailable())
                return false;
            reply("error no game-thread hook: the trainer is off (SA_TRAINER=0 or its frame hook failed)");
            return true;
        }

        std::string hex(const uint8_t *data, size_t n)
        {
            static const char *digits = "0123456789abcdef";
            std::string s;
            s.reserve(n * 2);
            for (size_t i = 0; i < n; ++i)
            {
                s.push_back(digits[data[i] >> 4]);
                s.push_back(digits[data[i] & 15]);
            }
            return s;
        }

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        // Range arguments "lo hi" at words[i], defaulting to all of RAM.
        void range(const std::vector<std::string> &w, size_t i, uint32_t &lo, uint32_t &hi)
        {
            lo = gtasa::addr::kGuestRamLow;
            hi = kRamSize;
            if (w.size() > i + 1)
            {
                parseU32(w[i], lo);
                parseU32(w[i + 1], hi);
            }
            hi = std::min(hi, kRamSize);
            lo = std::min(lo & ~3u, hi); // [sa] bugs3: lo past hi (e.g. 0xFFFFFFFC) wrapped the scans' `a + 4 <= hi`
        }

        void registerMemoryCommands()
        {
            // peek <addr> [bytes=64] -> ok <hex>
            ps2control::addCommand("peek", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t addr = 0, n = 64;
                if (w.empty() || !parseU32(w[0], addr) || (w.size() > 1 && !parseU32(w[1], n)) || n == 0 || n > 4096)
                    return reply("error usage: peek <addr> [bytes<=4096]");
                if (!g_rdram)
                    return reply("error the game has not started a frame yet");
                addr &= kRamMask;
                n = std::min(n, kRamSize - addr);
                reply("ok " + hex(g_rdram + addr, n));
            });
            // peekf <addr> [count=4] -> ok f0 f1 ...
            ps2control::addCommand("peekf", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t addr = 0, n = 4;
                if (w.empty() || !parseU32(w[0], addr) || (w.size() > 1 && !parseU32(w[1], n)) || n == 0 || n > 256)
                    return reply("error usage: peekf <addr> [count<=256]");
                if (!g_rdram)
                    return reply("error the game has not started a frame yet");
                std::string out = "ok";
                for (uint32_t i = 0; i < n; ++i)
                    out += fmt<512>(" %.6g", loadF32(addr + i * 4));
                reply(out);
            });
            // poke <addr> <hex bytes> -> written at the next frame kick
            ps2control::addCommand("poke", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t addr = 0;
                if (w.size() != 2 || !parseU32(w[0], addr) || w[1].size() % 2 || w[1].empty())
                    return reply("error usage: poke <addr> <hexbytes>");
                if (noGameThread(reply))
                    return;
                std::vector<uint8_t> bytes;
                for (size_t i = 0; i < w[1].size(); i += 2)
                    bytes.push_back(static_cast<uint8_t>(std::strtoul(w[1].substr(i, 2).c_str(), nullptr, 16)));
                runOnGameThread([addr, bytes, reply](uint8_t *rdram, R5900Context *, PS2Runtime *) {
                    for (size_t i = 0; i < bytes.size(); ++i)
                        rdram[(addr + i) & kRamMask] = bytes[i];
                    reply("ok");
                });
            });
            // pokef <addr> <f> [f...]
            ps2control::addCommand("pokef", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t addr = 0;
                if (w.size() < 2 || !parseU32(w[0], addr))
                    return reply("error usage: pokef <addr> <float> [float...]");
                if (noGameThread(reply))
                    return;
                std::vector<float> values;
                for (size_t i = 1; i < w.size(); ++i)
                    values.push_back(std::strtof(w[i].c_str(), nullptr));
                runOnGameThread([addr, values, reply](uint8_t *rdram, R5900Context *, PS2Runtime *) {
                    for (size_t i = 0; i < values.size(); ++i) // [sa] bugs3: bounded like loadF32
                    {
                        const uint32_t a = static_cast<uint32_t>(addr + i * 4) & kRamMask;
                        sa_guest::store(rdram, a, sa_guest::inSpan(a, 4), values[i]);
                    }
                    reply("ok");
                });
            });
            // findvec <x> <y> <z> <tolerance> [lo hi] -> ok addr addr ... (three consecutive floats near the point)
            ps2control::addCommand("findvec", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                if (w.size() < 4 || !g_rdram)
                    return reply("error usage: findvec <x> <y> <z> <tolerance> [lo hi]");
                const float x = std::strtof(w[0].c_str(), nullptr), y = std::strtof(w[1].c_str(), nullptr),
                            z = std::strtof(w[2].c_str(), nullptr), tol = std::strtof(w[3].c_str(), nullptr);
                uint32_t lo, hi;
                range(w, 4, lo, hi);
                std::string out = "ok";
                int found = 0;
                for (uint32_t a = lo; a + 12 <= hi && found < 400; a += 4)
                {
                    const float fx = loadF32(a);
                    if (!(std::fabs(fx - x) <= tol))
                        continue;
                    if (std::fabs(loadF32(a + 4) - y) <= tol && std::fabs(loadF32(a + 8) - z) <= tol)
                    {
                        out += fmt<512>(" %08x", a);
                        ++found;
                    }
                }
                reply(out);
            });
            // findu32 <value> [lo hi] -> ok addr ...
            ps2control::addCommand("findu32", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t value = 0;
                if (w.empty() || !parseU32(w[0], value) || !g_rdram)
                    return reply("error usage: findu32 <value> [lo hi]");
                uint32_t lo, hi;
                range(w, 1, lo, hi);
                std::string out = "ok";
                int found = 0;
                for (uint32_t a = lo; a + 4 <= hi && found < 400; a += 4)
                {
                    uint32_t v;
                    std::memcpy(&v, g_rdram + a, 4);
                    if (v == value)
                    {
                        out += fmt<512>(" %08x", a);
                        ++found;
                    }
                }
                reply(out);
            });
            // findrange <vlo> <vhi> [lo hi] -> ok addr ... (u32 words with vlo <= value < vhi: pointers into a block)
            ps2control::addCommand("findrange", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t vlo = 0, vhi = 0;
                if (w.size() < 2 || !parseU32(w[0], vlo) || !parseU32(w[1], vhi) || !g_rdram)
                    return reply("error usage: findrange <vlo> <vhi> [lo hi]");
                uint32_t lo, hi;
                range(w, 2, lo, hi);
                std::string out = "ok";
                int found = 0;
                for (uint32_t a = lo; a + 4 <= hi && found < 2000; a += 4)
                {
                    uint32_t v;
                    std::memcpy(&v, g_rdram + a, 4);
                    if (v >= vlo && v < vhi)
                    {
                        out += fmt<512>(" %08x", a);
                        ++found;
                    }
                }
                reply(out);
            });
            // dump <path> [addr len] -> RAM (all 32 MB by default) to a file, taken on the game thread between frames.
            // Game memory: keep dumps under build/analysis/ (never committed).
            ps2control::addCommand("dump", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                uint32_t addr = 0, len = kRamSize;
                if (w.empty() || (w.size() >= 3 && (!parseU32(w[1], addr) || !parseU32(w[2], len))))
                    return reply("error usage: dump <path> [addr len]");
                if (noGameThread(reply))
                    return;
                addr &= kRamMask;
                len = std::min(len, kRamSize - addr);
                const std::string path = w[0];
                runOnGameThread([path, addr, len, reply](uint8_t *rdram, R5900Context *, PS2Runtime *) {
                    FILE *f = std::fopen(path.c_str(), "wb");
                    if (!f)
                        return reply("error cannot write " + path);
                    const size_t n = std::fwrite(rdram + addr, 1, len, f);
                    std::fclose(f);
                    reply(n == len ? fmt<512>("ok %u", len) : std::string("error short write"));
                });
            });
            // pause on|off: hold the game thread at the frame kick (the window keeps showing the last frame)
            ps2control::addCommand("pause", [](const std::string &args, ps2control::Reply reply) {
                if (args != "on" && args != "off")
                    return reply("error usage: pause on|off");
                if (noGameThread(reply))
                    return;
                g_paused.store(args == "on");
                reply("ok");
            });
            // frames -> ok <game frames since start>
            ps2control::addCommand("frames", [](const std::string &, ps2control::Reply reply) {
                reply(fmt<512>("ok %llu", static_cast<unsigned long long>(g_frames.load())));
            });
            // trace <path> <addr> <count> [<addr> <count> ...] | trace off -> every frame (at the kick) one line to
            // <path>: frame, game clock ms, time step, then the floats. Per-frame physics without missing frames.
            ps2control::addCommand("trace", [](const std::string &args, ps2control::Reply reply) {
                const auto w = words(args);
                std::vector<std::pair<uint32_t, uint32_t>> spans;
                if (noGameThread(reply))
                    return;
                if (w.size() == 1 && w[0] == "off")
                {
                    runOnGameThread([reply](uint8_t *, R5900Context *, PS2Runtime *) {
                        stopTrace();
                        reply("ok");
                    });
                    return;
                }
                for (size_t i = 1; i + 1 < w.size(); i += 2)
                {
                    uint32_t addr = 0, n = 0;
                    if (!parseU32(w[i], addr) || !parseU32(w[i + 1], n) || n == 0 || n > 64)
                        return reply("error usage: trace <path> <addr> <count<=64> [...] | trace off");
                    spans.emplace_back(addr, n);
                }
                if (spans.empty() || w.size() % 2 == 0)
                    return reply("error usage: trace <path> <addr> <count<=64> [...] | trace off");
                const std::string path = w[0];
                runOnGameThread([path, spans, reply](uint8_t *, R5900Context *, PS2Runtime *) {
                    stopTrace();
                    g_trace = std::fopen(path.c_str(), "w");
                    if (!g_trace)
                        return reply("error cannot write " + path);
                    g_traceSpans = spans;
                    reply("ok");
                });
            });
        }
    }

    void runOnGameThread(std::function<void(uint8_t *, R5900Context *, PS2Runtime *)> job)
    {
        std::lock_guard<std::mutex> lock(g_jobsMutex);
        g_jobs.push_back(std::move(job));
    }

    uint64_t gameFrames() { return g_frames.load(std::memory_order_relaxed); }

    void install(PS2Runtime &runtime)
    {
        g_rdram = runtime.memory().getRDRAM();
        registerMemoryCommands();
        // [sa] bugs3: the game thread's frame kick in SA. Nothing registered onGameFrame (the VCS fork's frame hook), so the
        // jobs of poke / pokef / dump / trace / watch never ran and those commands never answered; pause
        // and frames did nothing. The trainer's frame callback (CCheat pad poll, once per game frame, between the game's own
        // work) is SA's game-thread hook (sa_trainer.h). It has no guest context: jobs get ctx = null (none uses it).
        PS2Runtime *rt = &runtime;
        gtasa::trainer::addFrameCallback([rt] { onGameFrame(rt->memory().getRDRAM(), nullptr, rt); });
        // watch <lo>,<hi>[,<value>[,<mask>]] -> ok: arm the guest write watch at the next game frame (debug/watch.cpp; SA_WATCH
        // at start). [sa] bugs3: answers now (the queue runs; armed on the game thread, between the guest's writes).
        ps2control::addCommand("watch", [](const std::string &args, ps2control::Reply reply) {
            const std::string spec = args;
            if (noGameThread(reply))
                return;
            runOnGameThread([spec, reply](uint8_t *, R5900Context *, PS2Runtime *) {
                reply(gtasa::armWatch(spec.c_str()) ? "ok" : "error usage: watch <lo>,<hi>[,<value>[,<mask>]] (hex)");
            });
        });
        // perfab <area|msaa3d|keepdepth|passresolve|present|dedup|all> <-1|0|1> -> ok: a renderer performance switch flipped while running
        // (rhi::Tuning; -1 = its environment variable's choice), for A/B measurements in one run
        ps2control::addCommand("perfab", [](const std::string &args, ps2control::Reply reply) {
            char name[32] = {};
            int v = -1;
            if (std::sscanf(args.c_str(), "%31s %d", name, &v) != 2 || v < -1 || v > 1)
                return reply("error usage: perfab area|msaa3d|keepdepth|passresolve|present|dedup|all -1|0|1");
            rhi::Tuning &t = rhi::tuning();
            const std::string n = name;
            bool any = false;
            for (auto [key, sw] : {std::pair<const char *, std::atomic<int> *>{"area", &t.passArea}, {"msaa3d", &t.msaa3d},
                                   {"keepdepth", &t.keepDepth}, {"passresolve", &t.passResolve}, {"present", &t.presentRepeat},
                                   {"dedup", &t.presentDedup}})
                if (n == "all" || n == key)
                    sw->store(v), any = true;
            reply(any ? "ok" : "error unknown switch " + n);
        });
        // untimed [0|1|-1] -> ok <now on|off>: the untimed VU1 programs (sa_hle_untimed.cpp) on / off / as SA_UNTIMED says
        ps2control::addCommand("untimed", [](const std::string &args, ps2control::Reply reply) {
            const auto w = words(args);
            if (w.size() == 2 && w[0] == "drop") // untimed drop NAME|off: diagnostics, the program's GS packets are not sent
                sa::hleuntimed::setDrop(w[1] == "off" ? nullptr : w[1].c_str());
            else if (!w.empty())
                sa::hleuntimed::setEnabled(std::atoi(w[0].c_str()));
            reply(std::string("ok ") + (sa::hleuntimed::enabled() ? "on" : "off"));
        });
        // gsdraws [reset] -> ok <the draws still made from GS primitives, by kind, per frame since the last reset>
        // (gsHwDrawSourceReport; lines joined by " ;; "). The first call starts the table.
        ps2control::addCommand("gsdraws", [](const std::string &args, ps2control::Reply reply) {
            const bool reset = words(args) == std::vector<std::string>{"reset"};
            std::string r = gsHwDrawSourceReport(reset);
            r += "\n" + sa::hlevehicles::pathReport(reset) + "\n" + gsZbufReport(); // [sa] SEETHRU2: why vehicle / ped batches left the native path; ZBUF_1 / ZBUF_2
            std::string out;
            for (size_t at = 0; at < r.size();)
            {
                size_t end = r.find('\n', at);
                if (end == std::string::npos)
                    end = r.size();
                std::string line = r.substr(at, end - at);
                if (line.rfind("[gsdraws] ", 0) == 0)
                    line.erase(0, 10);
                if (!line.empty())
                    out += (out.empty() ? "" : " ;; ") + line;
                at = end + 1;
            }
            reply("ok " + out);
        });
        // hle vehicles [reset] -> ok vehicle path: <batches per program / result / reason since the last reset> (lines joined by " ;; ")
        ps2control::addCommand("hle", [](const std::string &args, ps2control::Reply reply) {
            const std::vector<std::string> w = words(args);
            if (w.size() == 2 && w[0] == "ctx2") // hle ctx2 0|1|env: the context-2 depth fix (SA_CTX2_DEPTH)
            {
                sa::hlevehicles::setContext2Depth(w[1] == "env" ? -1 : std::atoi(w[1].c_str()));
                reply("ok");
                return;
            }
            if (w.size() == 2 && w[0] == "zbuf2") // hle zbuf2 <hex>: ZBUF_2 written at the next car mesh (tests)
            {
                sa::hlevehicles::pokeZbuf2(std::strtoull(w[1].c_str(), nullptr, 16));
                reply("ok");
                return;
            }
            if (w.empty() || w[0] != "vehicles")
            {
                reply("error usage: hle vehicles [reset] | hle ctx2 0|1|env | hle zbuf2 <hex>");
                return;
            }
            std::string r = sa::hlevehicles::pathReport(w.size() > 1 && w[1] == "reset");
            for (size_t at; (at = r.find("\n    ")) != std::string::npos;)
                r.replace(at, 5, " ;; ");
            reply("ok " + r);
        });
    }

    PS2_GUEST_CC void onGameFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_rdram = rdram;
        g_frames.fetch_add(1, std::memory_order_relaxed);
        if (g_trace)
        {
            std::fprintf(g_trace, "%llu 0 0", static_cast<unsigned long long>(g_frames.load()));
            for (const auto &[addr, n] : g_traceSpans)
                for (uint32_t i = 0; i < n; ++i)
                    std::fprintf(g_trace, " %.6g", loadF32(addr + i * 4));
            std::fputc('\n', g_trace);
        }
        for (;;)
        {
            std::deque<std::function<void(uint8_t *, R5900Context *, PS2Runtime *)>> jobs;
            {
                std::lock_guard<std::mutex> lock(g_jobsMutex);
                jobs.swap(g_jobs);
            }
            for (auto &job : jobs)
                job(rdram, ctx, runtime);
            if (!g_paused.load(std::memory_order_relaxed) || runtime->isStopRequested())
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5)); // paused: keep serving jobs
        }
    }
}
