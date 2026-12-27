// [core] RenderWare's view widened with the picture (widescreen.h). The CameraSize hook and the culling-plane hook were in
// src/game/sa_display.cpp and games/bully/widescreen.cpp; each game's arithmetic is kept as it was (Width, the FOV limits).
#include "core/rw/widescreen.h"

#include "core/guest/whole_call.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace core::rw::widescreen
{
    namespace
    {
        constexpr float kOriginal = 4.0f / 3.0f;
        constexpr float kPiDegrees = 3.14159265f / 180.0f;

        Game g_game;
        std::atomic<float> g_sx{1.0f}, g_sy{1.0f}; // the scale the last frame call got
        std::atomic<uint32_t> g_sizeCalls{0}, g_planeCalls{0};

        float guestFloat(const uint8_t *rdram, uint32_t address)
        {
            float f;
            std::memcpy(&f, rdram + address, sizeof(f));
            return f;
        }
        void setGuestFloat(uint8_t *rdram, uint32_t address, float f) { std::memcpy(rdram + address, &f, sizeof(f)); }

        bool calledFrom(const R5900Context *ctx, const uint32_t *list, size_t count)
        {
            return std::find(list, list + count, GPR_U32(ctx, 31)) != list + count;
        }

        PS2_GUEST_CC void cameraSize(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_game.width == Width::Display)
            {
                if (calledFrom(ctx, g_game.frameCalls, g_game.frameCallCount))
                {
                    const float w = g_game.widening();
                    const float sx = std::max(w, 1.0f), sy = std::min(w, 1.0f);
                    if (w != 1.0f && ctx->f[12] > 0.0f && ctx->f[13] > 0.0f)
                    {
                        ctx->f[12] *= sx;
                        ctx->f[13] *= w;
                        g_sizeCalls.fetch_add(1, std::memory_order_relaxed);
                    }
                    g_sx.store(w != 1.0f ? sx : 1.0f, std::memory_order_relaxed);
                    g_sy.store(w != 1.0f ? sy : 1.0f, std::memory_order_relaxed);
                }
            }
            // the height of the view is width / aspect: widened by as much as the aspect grew, it is the 4:3 picture's again
            else if (g_game.widening() != 1.0f && calledFrom(ctx, g_game.frameCalls, g_game.frameCallCount))
            {
                const float widened = std::clamp(ctx->f[13] / kOriginal, 1.0f, g_game.widest / kOriginal); // 1 for a call asking for 4:3
                ctx->f[12] *= widened;
                g_sx.store(widened, std::memory_order_relaxed);
                g_sizeCalls.fetch_add(1, std::memory_order_relaxed);
            }
            g_game.cameraSizeOriginal(rdram, ctx, runtime);
        }

        // the planes are made from the FOV; only arithmetic happens in between, so it is widened for the call and put back
        PS2_GUEST_CC void planes(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float w = g_game.widening();
            const float fov = guestFloat(rdram, g_game.fov);
            const float k = g_game.degToRad ? guestFloat(rdram, g_game.degToRad) : kPiDegrees;
            if (w == 1.0f || (g_game.planeCallCount && !calledFrom(ctx, g_game.planeCalls, g_game.planeCallCount)) ||
                !(fov > 1.0f && fov < g_game.fovAbove) || !(k > 0.0f && k < 1.0f))
                return g_game.planesOriginal(rdram, ctx, runtime);
            const float m = std::max(w, 1.0f / w);
            const float wide = 2.0f * std::atan(std::tan(fov * k * 0.5f) * m) / k;
            setGuestFloat(rdram, g_game.fov, g_game.fovMost > 0.0f ? std::min(wide, g_game.fovMost) : wide); // degrees, as the game keeps it
            {
                // [sa] finished before the FOV goes back: a checkpoint in the middle made the rest of the planes from the narrow one
                const hook::CheckpointDefer defer(hook::wholeMode().on ? &runtime->eeScheduler() : nullptr);
                g_game.planesOriginal(rdram, ctx, runtime);
            }
            setGuestFloat(rdram, g_game.fov, fov);
            g_planeCalls.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void install(PS2Runtime &runtime, const Game &game)
    {
        g_game = game;
        runtime.replaceFunction(game.cameraSize, &cameraSize);
        runtime.replaceFunction(game.planes, &planes);
    }

    void viewScale(float &sx, float &sy)
    {
        sx = g_sx.load(std::memory_order_relaxed);
        sy = g_sy.load(std::memory_order_relaxed);
    }

    Counts counts() { return {g_sizeCalls.load(std::memory_order_relaxed), g_planeCalls.load(std::memory_order_relaxed)}; }
}
