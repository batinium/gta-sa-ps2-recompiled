// [sa] Scenes in missions. Three kinds (docs/CONTROLS.md "Skipping scenes"):
// - films (CUTSCENE.NM): the game ends them on Cross;
// - scenes a script plays with a skip point (script +0xD8): the game goes there on Cross;
// - scenes a script plays without one. Cross did nothing. The script must not be moved forward by us: it makes people, cars and flags on
//   its way. So the game runs its own frames faster: each as long as at 30 fps, up to kSpeed times as many (sa_timing.cpp).
//
// A scene is: the black bars are on and the controls are taken (both, CJ alive, no film loading or running, no menu). Schools, shops and
// small games have no bars; dancing and the lowrider contest are left out by name. The speed is normal again in the frame in which one of
// these ends. Spoken lines: a script waits until its line has ended; in a fast scene a line has ended when the game's clock has come as
// far as it is long (sa_missionwait.cpp), so the scene keeps its order. The sound is off meanwhile. Not while other players are in the game.
#include "game/sa_sceneskip.h"

#include "game/sa_addr.h"
#include "game/sa_controls.h"
#include "game/sa_guest.h"
#include "game/sa_net.h"
#include "game/sa_timing.h"
#include "game/sa_trainer.h"
#include "game/sa_unfocused.h"
#include "ps2_runtime.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/prompts.h"
#include "ui/theme.h"
#include "util/clock.h"
#include "util/settings_rows.h"
#include "util/strfmt.h"

#include <atomic>
#include <cstdio>

namespace gtasa
{
    bool bootMovieActive(); // sa_overrides.cpp
}

namespace gtasa::sceneskip
{
    namespace
    {
        constexpr int kSpeed = 8;
        std::atomic<bool> g_on{true}, g_cross{false}, g_fast{false};
        std::atomic<Kind> g_kind{Kind::None};
        std::atomic<uint32_t> g_scenes{0}; // run fast since the start
        Machine g_machine; // game thread

        bool sceneNow()
        {
            namespace a = gtasa::addr;
            using sa_guest::rd16, sa_guest::rd32, sa_guest::rd8;
            if (!rd8(a::kTheCamera + a::byfile::missionwait::kCameraBars) || !rd16(a::kPad0DisableControls) || rd8(a::kMenuActive) || rd32(a::kCutsceneLoadStatus))
                return false;
            const uint32_t ped = rd32(a::kPlayersPed);
            return ped && sa_guest::inRam(ped, 0x800) && sa_guest::rdf(ped + a::net::kPedHealth) > 0.0f && !timing::danceRuns() && !timing::hopWantsStick() &&
                   !trainer::freecamActive();
        }
    }

    void registerSettings()
    {
        settings::Rows{"Game", "Missions and saves"}.toggle("game.scene_skip", "Fast forward in scenes",
                                                  "Scenes in missions that the game cannot skip run faster after one press of the button that skips cutscenes.", 1,
                                                  "SA_SCENE_SKIP", [](int v) { g_on.store(v != 0); });
    }

    void install()
    {
        g_on.store(settings::value("game.scene_skip") != 0);
        // sceneskip -> what a press does now, whether a scene runs fast, how many did
        ps2control::addCommand("sceneskip", [](const std::string &, ps2control::Reply reply) {
            static const char *const kNames[] = {"none", "skip", "fast"};
            reply(sa_str::fmt<96>("ok on=%d kind=%s fast=%d scenes=%u", g_on ? 1 : 0, kNames[static_cast<int>(g_kind.load())], g_fast ? 1 : 0, g_scenes.load()));
        });
    }

    void padPolled(bool cross) { g_cross.store(cross, std::memory_order_relaxed); }

    void frame()
    {
        Now n;
        n.on = g_on.load(std::memory_order_relaxed) && !net::connected();
        const bool blocked = ps2control::gameInputBlocked() || trainer::locksGame();
        n.scene = !blocked && sceneNow();
        n.skippable = !blocked && g_on.load(std::memory_order_relaxed) && controls::sceneSkippable();
        n.cross = g_cross.load(std::memory_order_relaxed);
        n.gameMs = sa_guest::rd32(addr::kTimerMs);
        g_machine.step(n);
        g_kind.store(g_machine.kind(), std::memory_order_relaxed);
        if (g_fast.exchange(g_machine.fast(), std::memory_order_relaxed) == g_machine.fast())
            return;
        g_scenes += g_machine.fast();
        unfocused::muteScene(timing::setFastForward(g_machine.fast() ? kSpeed : 0));
        std::fprintf(stderr, "[scene] %s\n", g_machine.fast() ? "fast forward" : "normal speed");
    }

    Kind sceneKind() { return g_kind.load(std::memory_order_relaxed); }
    bool fast() { return g_fast.load(std::memory_order_relaxed); }

    void draw()
    {
        // The hint stands for the first seconds of a scene; "Fast forward" as long as it lasts. Touch has its button (sa_touch.cpp).
        constexpr double kHintMs = 5000.0;
        static Kind last = Kind::None;
        static bool lastRuns = false;
        static double since = 0.0;
        const Kind now = sceneKind();
        const bool runs = fast();
        if (now != last || runs != lastRuns)
            last = now, lastRuns = runs, since = sa_clock::nowMsF();
        const auto device = ui::prompts::device();
        if (!g_on.load(std::memory_order_relaxed) || now == Kind::None || (!runs && sa_clock::nowMsF() - since > kHintMs) || device == core::prompts::Device::Touch || bootMovieActive())
            return;
        ui::prompts::Hint hint{ui::prompts::Act::Confirm, now == Kind::Skip ? ui::gametext::tr("Skip") : ui::gametext::tr(TR_NOOP("Speed up scene"))};
        if (runs)
            hint.label = ui::gametext::tr(TR_NOOP("Normal speed"));
        const auto items = ui::prompts::items({hint});
        const ui::theme::Metrics &m = ui::theme::metrics();
        const float size = ui::theme::bodySize(0.95f), width = ui::prompts::rowWidth(items, size), pad = size * 0.6f;
        const float x1 = m.x1 - size, y1 = m.y1 - size, x0 = x1 - width - pad * 2.0f, y0 = y1 - size * 1.9f;
        ImDrawList *dl = ImGui::GetBackgroundDrawList(); // under our own menus
        dl->AddRectFilled({x0, y0}, {x1, y1}, IM_COL32(0, 0, 0, 150), size * 0.3f);
        ui::prompts::draw(dl, x0 + pad, (y0 + y1) * 0.5f, x1, size, items, IM_COL32(255, 255, 255, 235), 1);
    }
}
