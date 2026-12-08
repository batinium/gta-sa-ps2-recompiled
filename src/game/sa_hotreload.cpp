#include "game/sa_hotreload.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_hotreload_kinds.h"
#include "game/sa_limits.h"
#include "game/sa_mods.h"
#include "game/sa_overlays.h"
#include "game/sa_trainer.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_disc_image.h" // ps2_disc::forgetFile
#include "settings/settings.h"
#include "util/env.h"
#include "util/settings_rows.h"
#include "util/str.h"
#include "util/strfmt.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gtasa::hotreload
{
    namespace
    {
        namespace hr = ::gtasa::addr::hotreload;
        using sa_str::fmt;
        using Clock = std::chrono::steady_clock;

        // ---- the overlay laid over its place for one call ----
        struct Swap
        {
            std::vector<uint8_t> saved;   // [kOverlayBase, kOverlayEnd) as it was
            std::string overlayName;      // the overlay the game had active ("" none)
            bool in = false;
        };
        std::vector<uint8_t> g_initNm; // INIT.NM as on the disc
        Swap g_swap;
        Clock::time_point g_swapAt;
        bool g_inFlight = false;

        bool loadInitNm(std::string &why)
        {
            if (!g_initNm.empty())
                return true;
            auto *mods = gtasa::mods::current();
            if (!mods || !mods->discLooseFile("INIT.NM", g_initNm) || g_initNm.size() < 0x100)
            {
                g_initNm.clear();
                why = "INIT.NM could not be read from the disc";
                return false;
            }
            uint32_t base = 0, tsz = 0, dsz = 0, bsz = 0;
            std::memcpy(&base, g_initNm.data() + 8, 4);
            std::memcpy(&tsz, g_initNm.data() + 12, 4);
            std::memcpy(&dsz, g_initNm.data() + 16, 4);
            std::memcpy(&bsz, g_initNm.data() + 20, 4);
            const uint64_t end = uint64_t(base) + 0x40u + tsz + dsz + bsz;
            if (base != hr::kOverlayBase || end > hr::kOverlayEnd || g_initNm.size() < 0x40u + tsz + dsz)
            {
                g_initNm.clear();
                why = "INIT.NM is not the overlay this build knows";
                return false;
            }
            return true;
        }

        bool swapIn(std::string &why)
        {
            uint8_t *ram = gtasa::trainer::guestRam();
            if (!ram || !loadInitNm(why))
            {
                if (why.empty())
                    why = "the game is not running";
                return false;
            }
            uint32_t tsz = 0, dsz = 0, bsz = 0;
            std::memcpy(&tsz, g_initNm.data() + 12, 4);
            std::memcpy(&dsz, g_initNm.data() + 16, 4);
            std::memcpy(&bsz, g_initNm.data() + 20, 4);
            g_swap.saved.assign(ram + hr::kOverlayBase, ram + hr::kOverlayEnd);
            g_swap.overlayName = sa_overlays::activeName();
            const size_t fileBytes = 0x40u + tsz + dsz; // file offset i is guest address kOverlayBase + i
            std::memcpy(ram + hr::kOverlayBase, g_initNm.data(), fileBytes);
            std::memset(ram + hr::kOverlayBase + fileBytes, 0, bsz);
            sa_overlays::setActiveByName("init.nm");
            g_swap.in = true;
            g_swapAt = Clock::now();
            return true;
        }

        void swapOut()
        {
            if (!g_swap.in)
                return;
            uint8_t *ram = gtasa::trainer::guestRam();
            if (ram && g_swap.saved.size() == hr::kOverlayEnd - hr::kOverlayBase)
                std::memcpy(ram + hr::kOverlayBase, g_swap.saved.data(), g_swap.saved.size());
            if (g_swap.overlayName.empty())
                sa_overlays::setActiveId(0);
            else
                sa_overlays::setActiveByName(g_swap.overlayName.c_str());
            g_swap.in = false;
            g_swap.saved.clear();
        }

        // ---- what a loader changed in guest memory (the stack the call used and the overlay's own place left out) ----
        std::vector<uint8_t> g_before;
        void ramBefore()
        {
            const uint8_t *ram = gtasa::trainer::guestRam();
            g_before.assign(ram, ram + PS2_RAM_SIZE);
        }
        std::string diffReport(uint32_t scratch)
        {
            const uint8_t *ram = gtasa::trainer::guestRam();
            if (g_before.size() != PS2_RAM_SIZE || !ram)
                return "";
            const uint32_t stackLo = scratch > 0x6000u ? scratch - 0x6000u : 0, stackHi = scratch + 0x800u;
            struct Range
            {
                uint32_t lo, hi;
            };
            std::vector<Range> ranges;
            uint64_t bytes = 0;
            for (uint32_t a = 0; a + 4 <= PS2_RAM_SIZE; a += 4)
            {
                if (std::memcmp(ram + a, g_before.data() + a, 4) == 0)
                    continue;
                if ((a >= hr::kOverlayBase && a < hr::kOverlayEnd) || (a >= stackLo && a < stackHi))
                    continue;
                bytes += 4;
                if (!ranges.empty() && a - ranges.back().hi <= 64)
                    ranges.back().hi = a + 4;
                else
                    ranges.push_back({a, a + 4});
            }
            g_before.clear();
            g_before.shrink_to_fit();
            std::string out = fmt<64>("; changed %llu bytes in %zu ranges", static_cast<unsigned long long>(bytes), ranges.size());
            for (size_t i = 0; i < ranges.size() && i < 14; ++i)
                out += fmt<64>(" %06X+%X", ranges[i].lo, ranges[i].hi - ranges[i].lo);
            return out;
        }

        // ---- the jobs ----
        struct State
        {
            bool inited = false, wasOn = true;
            uint64_t seenGen = 0;
            int settle = 0;
            std::map<std::string, std::string> applied; // kind name -> fingerprint of the file the game has read
            std::deque<std::string> pending;            // kind names
            std::string lastResult;
            int reloads = 0; // loaders that came back (the live check waits on it)
        } g_s;

        // Where the game believes each file is (its table of known files holds the place it had at start). A reload moves the
        // table's entry to where the mods layer serves the file now; the open then reads the new bytes.
        struct Loc
        {
            uint32_t lsn = 0, size = 0;
            bool known = false;
        };
        std::map<std::string, Loc> g_guestLoc; // kind name

        Loc locationNow(const Kind &k)
        {
            Loc l;
            auto *mods = gtasa::mods::current();
            l.known = mods && mods->locate(k.discPath, l.lsn, l.size);
            return l;
        }

        // Rewrites the game's known-files entry of this file (found by its old place) to its place now. Returns a note for the log.
        std::string patchKnownFile(const Kind &k)
        {
            uint8_t *ram = gtasa::trainer::guestRam();
            const Loc now = locationNow(k);
            const Loc old = g_guestLoc[k.name];
            if (!ram || !now.known || !old.known)
                return "; no place to move";
            const uint32_t count = std::min<uint32_t>(sa_guest::rd32(hr::kKnownCount), hr::kKnownMax);
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t at = hr::kKnownFiles + 12u * i;
                if (sa_guest::rd32(at + 4) != old.lsn)
                    continue;
                const uint32_t sz = sa_guest::rd32(at + 8);
                uint32_t newSize = now.size;
                if (sz == old.size)
                    newSize = now.size;
                else if (sz == (old.size + 2047u) / 2048u)
                    newSize = (now.size + 2047u) / 2048u;
                else
                    continue;
                std::memcpy(ram + at + 4, &now.lsn, 4);
                std::memcpy(ram + at + 8, &newSize, 4);
                g_guestLoc[k.name] = now;
                return fmt<96>("; file table entry %u moved to lsn %u, %u bytes", i, now.lsn, now.size);
            }
            g_guestLoc[k.name] = now;
            return "; not in the file table (searched by name)";
        }

        std::string fingerprint(const Kind &k)
        {
            auto *mods = gtasa::mods::current();
            return mods ? mods->looseFingerprint(k.discPath) : std::string();
        }

        // Runs one loader as a game-thread job. done(ok, text) comes from the game thread.
        void runKind(const Kind &k, bool diff, std::function<void(bool, const std::string &)> done)
        {
            struct Ctx
            {
                Kind kind;
                bool diff;
                std::string fp, note;
                std::function<void(bool, const std::string &)> done;
                Clock::time_point t0;
            };
            auto c = std::make_shared<Ctx>(Ctx{k, diff, fingerprint(k), "", std::move(done), Clock::now()});
            g_inFlight = true;
            const bool queued = gtasa::trainer::postGuest([c](uint32_t scratch, uint32_t, int stage) -> gtasa::trainer::GuestStep {
                gtasa::trainer::GuestStep s;
                if (stage == 0)
                {
                    std::string why;
                    std::fprintf(stderr, "[sa-hotreload] reading %s again\n", c->kind.name);
                    // sceCdSearchFile keeps its first answer for a path: forget it, so the loader finds the file the mods layer serves now
                    ps2_disc::forgetFile(std::string(c->kind.discPath).substr(std::string(c->kind.discPath).rfind('/') + 1));
                    c->note = patchKnownFile(c->kind); // and the game's own table of known files
                    if (c->diff)
                        ramBefore();
                    if (!swapIn(why))
                    {
                        g_inFlight = false;
                        c->done(false, why);
                        s.done = true;
                        s.msg = "error " + why;
                        return s;
                    }
                    s.done = false;
                    s.addr = c->kind.fn;
                    s.a[0] = c->kind.arg;
                    return s;
                }
                std::string extra;
                if (c->diff)
                    extra = diffReport(scratch);
                swapOut();
                g_inFlight = false;
                const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - c->t0).count());
                uint32_t heapFree = 0, heapLargest = 0;
                limits::heapFreeNow(heapFree, heapLargest);
                const std::string text = fmt<160>("%s read again in %ld ms, heap free %u", c->kind.label, ms, heapFree) + c->note + extra;
                c->done(true, text);
                s.done = true;
                s.msg = "ok " + text;
                return s;
            });
            if (!queued)
            {
                g_inFlight = false;
                done(false, "the game thread is busy or the hook is off");
            }
        }

        void finishKind(const Kind &k, const std::string &fp, bool ok, const std::string &text)
        {
            if (ok)
            {
                g_s.applied[k.name] = fp;
                clearFailed(k.discPath);
                std::fprintf(stderr, "[sa-hotreload] %s: %s\n", k.name, text.c_str());
                gtasa::trainer::showToast(std::string("Reloaded: ") + k.label);
            }
            else
            {
                markFailed(k.discPath, text);
                std::fprintf(stderr, "[sa-hotreload] %s failed: %s (a restart applies it)\n", k.name, text.c_str());
                gtasa::trainer::showToast(std::string("Could not reload the ") + k.label + " live: restart the game to apply it");
            }
            ++g_s.reloads;
            g_s.lastResult = std::string(k.name) + (ok ? ": ok, " : ": FAILED, ") + text;
        }

        void startNext()
        {
            if (g_inFlight || g_s.pending.empty())
                return;
            const std::string name = g_s.pending.front();
            g_s.pending.pop_front();
            const Kind *k = byName(name);
            if (!k)
                return;
            const std::string fp = fingerprint(*k);
            const Kind kc = *k;
            runKind(kc, false, [kc, fp](bool ok, const std::string &text) { finishKind(kc, fp, ok, text); });
        }

        void tick() // game thread, every frame
        {
            auto *mods = gtasa::mods::current();
            if (!mods || !gtasa::trainer::guestAvailable())
                return;
            if (g_inFlight && g_swap.in && Clock::now() - g_swapAt > std::chrono::seconds(25))
            {
                // the safety net: a loader that never came back. Put the overlay place right, stop reloading for this run, and let
                // every data file ask for a restart.
                swapOut();
                g_inFlight = false;
                disableForRun("a data file did not reload in time");
                std::fprintf(stderr, "[sa-hotreload] a loader did not return in 25 s: live reload is off for this run\n");
                gtasa::trainer::showToast("Live reload of data files turned itself off: restart the game to apply data mods");
            }
            if (!g_s.inited)
            {
                for (const Kind &k : kinds())
                {
                    g_s.applied[k.name] = fingerprint(k); // what the game started with
                    g_guestLoc[k.name] = locationNow(k);
                }
                g_s.seenGen = mods->generation();
                g_s.inited = true;
                return;
            }
            const uint64_t gen = mods->generation();
            const bool on = liveEnabled();
            if (gen != g_s.seenGen || on != g_s.wasOn)
            {
                g_s.seenGen = gen;
                g_s.wasOn = on;
                g_s.settle = 40; // let the rescan settle (several switches in a row make one reload)
            }
            if (g_s.settle > 0 && --g_s.settle == 0 && on)
            {
                for (const Kind &k : kinds())
                {
                    if (!(k.verified || sa_env::is1("SA_HOTRELOAD_ALL")))
                        continue;
                    if (fingerprint(k) == g_s.applied[k.name])
                        continue;
                    clearFailed(k.discPath);
                    if (std::find(g_s.pending.begin(), g_s.pending.end(), k.name) == g_s.pending.end())
                        g_s.pending.push_back(k.name);
                }
            }
            if (on && !g_s.pending.empty() && !g_inFlight && gtasa::trainer::playerReady())
                startNext();
        }

        std::string status()
        {
            std::string out = fmt<256>("hotreload: reloads=%d setting %s%s; %zu pending; in flight %s", g_s.reloads,
                                       liveEnabled() ? "on" : "off", disabledForRun() ? (" (turned off for this run: " + disabledWhy() + ")").c_str() : "",
                                       g_s.pending.size(), g_inFlight ? "yes" : "no");
            for (const Kind &k : kinds())
            {
                out += fmt<256>(" ;; %s %s verified=%d live=%d applied=%s", k.name, k.discPath, k.verified ? 1 : 0, isLive(k.discPath) ? 1 : 0,
                                g_s.applied.count(k.name) ? g_s.applied[k.name].c_str() : "-");
                if (reloadFailed(k.discPath))
                    out += " FAILED: " + failedWhy(k.discPath);
            }
            if (!g_s.lastResult.empty())
                out += " ;; last: " + g_s.lastResult;
            return out;
        }

        // probe / run chain: kinds one after another, one reply at the end
        void runChain(std::vector<Kind> list, size_t at, bool diff, std::string acc, ps2control::Reply reply)
        {
            if (at >= list.size())
                return reply(acc.empty() ? "ok nothing to run" : acc);
            const Kind k = list[at];
            const std::string fp = fingerprint(k);
            runKind(k, diff, [list, at, diff, acc, reply, k, fp](bool ok, const std::string &text) mutable {
                finishKind(k, fp, ok, text);
                acc += (acc.empty() ? "" : " ;; ") + std::string(k.name) + (ok ? ": " : ": FAILED ") + text;
                runChain(std::move(list), at + 1, diff, std::move(acc), std::move(reply));
            });
        }

        void command(const std::string &args, ps2control::Reply reply)
        {
            std::vector<std::string> w;
            {
                std::string cur;
                for (char c : args + " ")
                {
                    if (c == ' ' || c == '\t')
                    {
                        if (!cur.empty())
                            w.push_back(cur);
                        cur.clear();
                    }
                    else
                        cur += c;
                }
            }
            const std::string verb = w.empty() ? "status" : sa_util::lower(w[0]);
            if (verb == "status")
                return reply(status());
            if (verb == "overlay")
                return reply("overlay " + sa_overlays::activeName() + " first words " + fmt<64>("%08x %08x", sa_guest::rd32(hr::kOverlayBase), sa_guest::rd32(hr::kOverlayBase + 8)));
            if (verb == "hash" && w.size() >= 3) // hotreload hash ADDR LEN (hex): FNV-1a of a guest RAM range (the live check compares tables)
            {
                const uint32_t a = static_cast<uint32_t>(std::strtoul(w[1].c_str(), nullptr, 16)), n = static_cast<uint32_t>(std::strtoul(w[2].c_str(), nullptr, 16));
                const uint8_t *ram = gtasa::trainer::guestRam();
                if (!ram || !sa_guest::inRam(a, n))
                    return reply("error range outside guest RAM");
                uint64_t h = 1469598103934665603ull;
                for (uint32_t i = 0; i < n; ++i)
                    h = (h ^ ram[a + i]) * 1099511628211ull;
                return reply(fmt<64>("ok %016llx", static_cast<unsigned long long>(h)));
            }
            if (verb == "fail" && w.size() >= 2)
            {
                const Kind *k = byName(w[1]);
                if (!k)
                    return reply("error unknown kind");
                markFailed(k->discPath, "marked failed by hand");
                return reply("ok " + std::string(k->name) + " marked failed");
            }
            if (verb == "clear" && w.size() >= 2)
            {
                const Kind *k = byName(w[1]);
                if (!k)
                    return reply("error unknown kind");
                clearFailed(k->discPath);
                return reply("ok");
            }
            if (verb == "run" || verb == "probe")
            {
                if (!gtasa::trainer::playerReady())
                    return reply("error no player yet (loading?)");
                const bool diff = verb == "probe" || (w.size() >= 3 && w[2] == "diff");
                std::vector<Kind> list;
                if (verb == "probe" || (w.size() >= 2 && w[1] == "all"))
                    list = kinds();
                else if (w.size() >= 2 && byName(w[1]))
                    list.push_back(*byName(w[1]));
                else
                    return reply("error usage: hotreload run NAME|all [diff]");
                if (g_inFlight)
                    return reply("error a reload is running");
                return runChain(std::move(list), 0, diff, "", std::move(reply));
            }
            reply("error usage: hotreload [status]|overlay|run NAME|all [diff]|probe|fail NAME|clear NAME");
        }
    }

    void registerSettings()
    {
        settings::Rows{"Game", "Mods"}.toggle(
            "mods.hot_reload_world", "Reload data mods while playing",
            "Apply changed mod data files without a restart where possible.",
            1, "SA_MODS_HOTRELOAD_WORLD", [](int v) { setLiveEnabled(v != 0); });
    }

    void install(PS2Runtime &)
    {
        if (!gtasa::trainer::guestAvailable())
            return;
        setLiveEnabled(settings::value("mods.hot_reload_world") != 0 && sa_env::defaultOn("SA_MODS_HOTRELOAD_WORLD"));
        gtasa::trainer::addFrameCallback(&tick);
        ps2control::addCommand("hotreload", [](const std::string &args, ps2control::Reply reply) { command(args, std::move(reply)); });
    }
}
