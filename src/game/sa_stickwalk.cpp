// [sa] STICKWALK (sa_stickwalk.h)
#include "game/sa_stickwalk.h"
#include "core/guest/hook.h"
#include "core/guest/whole_call.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_stickwalk_core.h"
#include "platform/platform.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "settings/settings.h"
#include "util/clock.h"
#include "util/settings_rows.h"

#include <atomic>
#include <cmath>

namespace gtasa::stickwalk
{
    namespace
    {
        namespace a = ::gtasa::addr;

        PS2Runtime::RecompiledFunction g_orig = nullptr;
        core::hook::WholeSite g_site{"walking", core::hook::WholeSite::Kind::Watch}; // a task it ends can free a model: it may wait
        std::atomic<float> g_x{0.0f}, g_y{0.0f};

        // CTaskSimplePlayerOnFoot::PlayerControlZelda(task, ped, bool): once a frame while a player walks or runs under his own control. It
        // reads the left stick of the ped's pad; the pad has the eased values for that call only.
        PS2_GUEST_CC void walkHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t who = easier() ? sa_guest::rd32((GPR_U32(ctx, 5) & sa_guest::kKsegMask) + a::net::kPedType) : 2u;
            if (who > 1)
                return g_orig(rdram, ctx, runtime);
            const uint32_t stick = a::kPad0 + a::kPadStride * who;
            const float x = who == 0 ? g_x.load(std::memory_order_relaxed) : platform::gamepad2Axis(platform::AXIS_LEFT_X);
            const float y = who == 0 ? g_y.load(std::memory_order_relaxed) : platform::gamepad2Axis(platform::AXIS_LEFT_Y);
            const uint16_t wasX = sa_guest::rd16(stick), wasY = sa_guest::rd16(stick + 2);
            const Steps s = shape(x, y, sa_guest::rd16(stick + a::kPadCross) != 0);
            // the stick is far out and the game has nothing: it took the pad away (a script, a replay)
            const bool taken = !wasX && !wasY && std::max(std::fabs(x), std::fabs(y)) > 0.4f;
            if ((!s.x && !s.y) || taken)
                return g_orig(rdram, ctx, runtime);
            sa_guest::wr16(stick, static_cast<uint16_t>(s.x));
            sa_guest::wr16(stick + 2, static_cast<uint16_t>(s.y));
            if (!core::hook::callWhole(g_site, g_orig, rdram, ctx, runtime))
                return; // goes on later and still needs them; the game writes the pad anew every frame
            sa_guest::wr16(stick, wasX);
            sa_guest::wr16(stick + 2, wasY);
        }
    }

    bool easier() { return settings::value("controls.foot_stick") == 1; }

    void noteStick(float x, float y, bool touch)
    {
        static SoftLanding landing; // the pad poll's thread
        float tx = touch ? x : 0.0f, ty = touch ? y : 0.0f;
        landing.step(tx, ty, sa_clock::nowMs());
        if (touch)
            x = tx, y = ty;
        g_x.store(x, std::memory_order_relaxed);
        g_y.store(y, std::memory_order_relaxed);
    }

    void registerSettings(const char *page)
    {
        settings::Rows{page, "Gamepad"}.choice("controls.foot_stick", "Stick response on foot",
                                               "Easier walking: CJ walks over more of the stick's way and runs near its end. Gamepad and touch stick.",
                                               {{"PS2", 0}, {"Easier walking", 1}}, 0, "SA_FOOT_STICK");
    }

    void install(PS2Runtime &runtime) { core::hook::replace(runtime, a::kFnPlayerControlZelda, &walkHook, g_orig, "walking"); }
}
