// [sa] Paintjobs of PC cars drawn by the host drawer: see sa_paintjobs.h.
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "game/sa_guest.h" // guest RAM bounds
#include "util/str.h" // sa_util::lower
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_paintjobs.h"
#include "game/sa_addr.h" // [sa] game addresses (kGuestRamLow)

#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

namespace sa::paintjobs
{
    namespace
    {
        // SLUS_209.46 v1.03, as sa_tuning.cpp reads them: CModelInfo::ms_modelInfoPtrs, a model info's 4 remap txd slots
        // (s16, -1 = end), a vehicle's model index, current / wanted remap txd slot (s16)
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs, kMiPaintjobs = 0xAAu;
        constexpr uint32_t kVehModel = 0x22u, kVehRemap = 0x5D4u, kVehRemapPending = 0x5D6u;

        std::atomic<int> g_master{-1};
        std::mutex g_mutex;
        std::map<std::string, int> g_files;       // car name -> highest paintjob number a PC file gives
        std::map<int, std::string> g_names;       // vehicle model id -> the PC car's name (learned at its draws)
        std::map<uint32_t, std::pair<int, int>> g_virtual; // vehicle -> (model, host paintjob n)
        std::atomic<uint64_t> g_drawn{0};

        using sa_guest::inRamMasked; // the bound of reads at a & PS2_RAM_MASK: sa_guest.h
        uint32_t rd32(const uint8_t *ram, uint32_t a)
        {
            uint32_t v = 0;
            if (ram && inRamMasked(a, 4))
                std::memcpy(&v, ram + (a & PS2_RAM_MASK), 4);
            return v;
        }
        int rd16s(const uint8_t *ram, uint32_t a)
        {
            int16_t v = -1;
            if (ram && inRamMasked(a, 2))
                std::memcpy(&v, ram + (a & PS2_RAM_MASK), 2);
            return v;
        }
        using sa_util::lower; // util/str.h
    }

    bool on()
    {
        int v = g_master.load();
        if (v < 0)
        {
            v = sa_env::off("SA_PAINTJOBS") ? 0 : 1;
            g_master = v;
        }
        return v == 1;
    }

    bool parseName(const std::string &leafIn, std::string &base, int &n)
    {
        const std::string leaf = lower(leafIn);
        if (leaf.size() < 6 || leaf.compare(leaf.size() - 4, 4, ".txd") != 0)
            return false;
        std::string s = leaf.substr(0, leaf.size() - 4);
        if (s.empty() || !std::isdigit(static_cast<unsigned char>(s.back())))
            return false;
        n = s.back() - '0';
        s.pop_back();
        if (n < 1)
            return false;
        if (s.size() > 9 && s.compare(s.size() - 9, 9, "paintjob_") == 0)
            s.resize(s.size() - 9);
        else if (s.size() > 8 && s.compare(s.size() - 8, 8, "paintjob") == 0)
            s.resize(s.size() - 8);
        else if (s.size() > 1 && s.back() == '_')
            s.pop_back();
        if (s.empty())
            return false; // (the caller checks that a car of that name exists: sultan12.txd would be base "sultan1")
        base = s;
        return true;
    }

    std::string pickTexture(const std::vector<std::string> &dict, const std::string &model, int n, const std::string &matTex)
    {
        if (dict.empty())
            return "";
        const std::string mt = lower(matTex);
        if (mt.rfind("remap", 0) != 0)
            return "";
        auto find = [&](const std::string &want) -> std::string {
            for (const std::string &t : dict)
                if (lower(t) == want)
                    return t;
            return "";
        };
        std::string rest = mt.substr(5); // sultanbody256 / sultan92body256 / body
        if (rest.rfind(model, 0) == 0)
            rest = rest.substr(model.size());
        // the disc's names: <car><n><part> (sultan2body256); then the material's name without "remap"; then the same size
        for (const std::string &w : {model + std::to_string(n) + rest, model + rest, rest, mt})
            if (const std::string r = find(w); !r.empty())
                return r;
        // a dictionary of one texture, or the first with the car's name in it (the PC game takes the dictionary's first)
        for (const std::string &t : dict)
            if (lower(t).find(model) != std::string::npos)
                return t;
        return dict.front();
    }

    int indexOf(const uint8_t *ram, uint32_t veh)
    {
        if (!on() || !ram || !veh)
            return 0;
        const int model = rd16s(ram, veh + kVehModel);
        g_drawn.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (auto it = g_virtual.find(veh); it != g_virtual.end())
            {
                if (it->second.first == model)
                    return it->second.second;
                g_virtual.erase(it); // the pool slot holds another car now
            }
        }
        if (model < 400 || model > 611)
            return 0;
        const uint32_t mi = rd32(ram, kModelInfoPtrs + 4u * uint32_t(model));
        if (!mi)
            return 0;
        int txd = rd16s(ram, veh + kVehRemapPending);
        if (txd == -1)
            txd = rd16s(ram, veh + kVehRemap);
        if (txd == -1)
            return 0;
        for (int i = 0; i < 4; ++i)
            if (rd16s(ram, mi + kMiPaintjobs + 2u * uint32_t(i)) == txd)
                return i + 1;
        return 0;
    }

    void setVirtual(uint32_t veh, int model, int n)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (n > 0)
            g_virtual[veh] = {model, n};
        else
            g_virtual.erase(veh);
    }

    int virtualOf(uint32_t veh, int model)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto it = g_virtual.find(veh);
        return it != g_virtual.end() && it->second.first == model ? it->second.second : 0;
    }

    void learn(int modelId, const std::string &name)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_names[modelId] = name;
    }

    int extraCount(int modelId)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const auto it = g_names.find(modelId);
        if (it == g_names.end())
            return 0;
        const auto f = g_files.find(it->second);
        return f == g_files.end() ? 0 : f->second;
    }

    void noteFile(const std::string &leaf)
    {
        std::string base;
        int n = 0;
        if (!parseName(leaf, base, n))
            return;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_files[base] = std::max(g_files[base], n);
    }

    void resetFiles()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_files.clear();
    }

    void install(PS2Runtime &)
    {
        // paintjobs: the switch, the PC paintjob files seen, the cars drawn with one
        ps2control::addCommand("paintjobs", [](const std::string &, ps2control::Reply reply) {
            std::string out = std::string("ok ") + (on() ? "on" : "off (SA_PAINTJOBS=0)");
            out += " lookups=" + std::to_string(g_drawn.load());
            std::lock_guard<std::mutex> lock(g_mutex);
            for (const auto &[b, n] : g_files)
                out += " ;; files " + b + " 1.." + std::to_string(n);
            for (const auto &[id, nm] : g_names)
                out += " ;; model " + std::to_string(id) + " = " + nm;
            for (const auto &[v, mn] : g_virtual)
                out += " ;; host paintjob car " + std::to_string(v) + " model " + std::to_string(mn.first) + " n " + std::to_string(mn.second);
            reply(out);
        });
    }
}
