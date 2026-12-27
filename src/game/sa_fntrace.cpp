// [sa] SA_FNTRACE=<file with one hex guest function address per line>: debug-only call counter for guest functions.
// Every listed function is wrapped by one trampoline (the callee is ctx->pc on entry) that counts calls and keeps the
// last a0 / a1 / v0 and how often v0 was non-zero. The control command `fncount <path>` writes the table and resets it.
// With it also `tp x y z` (debug teleport of the player ped, hidden-run probes). Off (no env var): nothing is installed. Used to find which guest function runs and what it returns (cycle 20b traffic).
#include "game/sa_fntrace.h"
#include "game/sa_addr.h" // its guest addresses
#include "runtime/ps2_hook_return.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace gtasa::fntrace
{
    namespace
    {
        struct Entry
        {
            PS2Runtime::RecompiledFunction orig = nullptr;
            std::atomic<uint32_t> calls{0}, a0{0}, a1{0}, v0{0}, nonzero{0}, lastV0{0};
            uint32_t addr = 0;
            bool skip = false; // "<addr> skip" in the list: the call returns at once (v0 = 0), diagnostics only
            bool leave = false; // "<addr> leave": returns at once and leaves the pc, the fault of ps2_hook_return.h on purpose
        };
        std::vector<Entry> g_entries; // indexed by (addr - kBase) / 4
        constexpr uint32_t kBase = ::gtasa::addr::kGuestRamLow, kEnd = ::gtasa::addr::byfile::fntrace::kTraceEnd; // the wrapped range (src/game/sa_addr.h)

        PS2_GUEST_CC void trampoline(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t pc = ctx->pc;
            if (pc < kBase || pc >= kEnd || (pc & 3u))
                return;
            Entry &e = g_entries[(pc - kBase) >> 2];
            if (!e.orig)
                return;
            e.calls.fetch_add(1, std::memory_order_relaxed);
            e.a0.store(getRegU32(ctx, 4), std::memory_order_relaxed);
            e.a1.store(getRegU32(ctx, 5), std::memory_order_relaxed);
            if (e.leave)
                return;
            if (e.skip)
            {
                setReturnU32(ctx, 0);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            e.orig(rdram, ctx, runtime);
            const uint32_t v0 = getRegU32(ctx, 2);
            e.lastV0.store(v0, std::memory_order_relaxed);
            if (v0)
                e.nonzero.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void install(PS2Runtime &runtime)
    {
        const char *list = sa_env::rawValue("SA_FNTRACE");
        if (!list || !list[0])
            return;
        std::ifstream in(list);
        if (!in)
        {
            std::fprintf(stderr, "[sa-fntrace] cannot read %s\n", list);
            return;
        }
        g_entries = std::vector<Entry>((kEnd - kBase) >> 2);
        std::string line;
        int n = 0;
        while (std::getline(in, line))
        {
            const uint32_t addr = static_cast<uint32_t>(std::strtoul(line.c_str(), nullptr, 16));
            if (addr < kBase || addr >= kEnd || (addr & 3u))
                continue;
            const PS2Runtime::RecompiledFunction cur = runtime.lookupFunction(addr);
            if (!cur)
                continue;
            Entry &e = g_entries[(addr - kBase) >> 2];
            e.orig = cur;
            e.addr = addr;
            e.skip = line.find("skip") != std::string::npos;
            e.leave = ps2HookReturnEnabled() && line.find("leave") != std::string::npos;
            if (runtime.replaceFunction(addr, &trampoline))
                ++n;
            else
                e.orig = nullptr;
        }
        std::fprintf(stderr, "[sa-fntrace] %d functions wrapped\n", n);
        // tp <x> <y> <z>: debug teleport of the player ped (matrix position + zero speed), no streaming / physics fix-ups
        ps2control::addCommand("tp", [&runtime](const std::string &args, ps2control::Reply reply) {
            float x, y, z;
            if (std::sscanf(args.c_str(), "%f %f %f", &x, &y, &z) != 3)
                return reply("error usage: tp x y z");
            uint8_t *ram = runtime.memory().getRDRAM();
            uint32_t ped, mat;
            using ::gtasa::addr::kGuestRamLow, ::gtasa::addr::byfile::fntrace::kTpPtrMax;
            std::memcpy(&ped, ram + ::gtasa::addr::kPlayersPed, 4);
            if (ped < kGuestRamLow || ped > kTpPtrMax)
                return reply("error no player ped");
            std::memcpy(&mat, ram + ped + 0x14, 4);
            if (mat < kGuestRamLow || mat > kTpPtrMax)
                return reply("error no matrix");
            const float v[3] = {x, y, z}, zero[3] = {0, 0, 0};
            std::memcpy(ram + mat + 0x30, v, 12);
            std::memcpy(ram + ped + 0x44, zero, 12); // m_vecMoveSpeed
            reply("ok");
        });
        // fncount <path> -> ok <functions with calls>; lines "addr calls a0 a1 lastV0 nonzero", counters reset
        ps2control::addCommand("fncount", [](const std::string &args, ps2control::Reply reply) {
            FILE *f = std::fopen(args.c_str(), "w");
            if (!f)
                return reply("error cannot write " + args);
            int rows = 0;
            for (Entry &e : g_entries)
            {
                const uint32_t c = e.calls.exchange(0);
                const uint32_t nz = e.nonzero.exchange(0);
                if (!c)
                    continue;
                std::fprintf(f, "%08x %u %08x %08x %08x %u\n", e.addr, c, e.a0.load(), e.a1.load(), e.lastV0.load(), nz);
                ++rows;
            }
            std::fclose(f);
            reply("ok " + std::to_string(rows));
        });
    }
}
