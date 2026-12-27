// See first_start.h.
#include "core/display/first_start.h"

#include "platform/platform.h"
#include "render/presenter.h"
#include "rhi/rhi.h"
#include "settings/settings.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <cstdint>
#include <cstdio>

namespace core::display::firststart
{
    std::string gpuName()
    {
        rhi::Device *d = present::device();
        return d ? d->adapterName() : std::string();
    }

    core::profile::Pick devicePick() { return core::profile::recommend(gpuName(), platform::systemRamMb()); }

    bool gentleStart() { return core::profile::isGentleStart(gpuName(), platform::systemRamMb()); }

    int chooseScale(bool heavy, const char *log)
    {
        if (!present::device())
            return -1;
        int w = 0, h = 0;
        platform::windowSize(w, h);
        int screenW = 0, screenH = 0;
        platform::displaySize(screenW, screenH);
        if (int64_t(screenW) * screenH > int64_t(w) * h)
            w = screenW, h = screenH;
        const uint64_t cardMb = present::device()->ownMemoryBytes() >> 20;
        int scale = core::profile::startScale(gpuName(), cardMb, w, h, heavy);
        if (gentleStart() && (scale == 0 || scale > 2))
            scale = 2; // an M chip with 8 GB or less: not Match window or 3x+ (gpu_pick.h isGentleStart)
        if (log)
            std::fprintf(stderr, "%s first start on %s (own memory %llu MB), %dx%d pixels: render scale %s\n", log, gpuName().c_str(),
                         static_cast<unsigned long long>(cardMb), w, h, scale ? (std::to_string(scale) + "x").c_str() : "Match window");
        return scale;
    }

    void pickScale(const char *log, bool heavy)
    {
        constexpr const char *kKey = "display.scale";
        if (!settings::state(kKey).empty())
            return;
        const int scale = chooseScale(heavy, log);
        if (scale >= 0)
            settings::set(kKey, scale);
    }

    void frame(const char *mark, const std::vector<Value> &(*valuesOf)(core::profile::Level), bool heavy, bool skip)
    {
        Game game;
        game.mark = mark, game.valuesOf = valuesOf, game.heavy = heavy;
        frame(game, skip);
    }

    void frame(const Game &game, bool skip)
    {
        static bool done = false;
        if (done || !present::device())
            return;
        done = true;
        const char *mark = game.mark;
        if ((skip && !sa_env::is1("SA_START_SCALE")) || !settings::state(mark).empty())
            return;
        const auto named = [&](const char *key) { return game.named ? game.named(key) : !settings::state(key).empty(); };
        if (!platform::handheld())
        {
            if (!game.setScale)
                pickScale("[settings]", game.heavy);
            else if (const int scale = chooseScale(game.heavy, "[settings]"); scale >= 0)
                game.setScale(scale); // [bully] the game's own setting, which knows whether the file names it
            settings::setState({{mark, "computer"}});
            return;
        }
        const core::profile::Pick p = devicePick();
        for (const Value &v : game.valuesOf(p.level))
            if (!named(v.key))
                settings::set(v.key, v.value);
        std::fprintf(stderr, "[settings] first start on %s: the %s settings\n", p.reason.c_str(), core::profile::name(p.level));
        settings::setState({{mark, core::profile::name(p.level)}});
    }
}
