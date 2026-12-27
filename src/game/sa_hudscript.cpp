// [sa] See sa_hudscript.h.
#include "game/sa_hudscript.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "core/guest/whole_call.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "util/env.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

namespace gtasa::hudscript
{
    namespace
    {
        enum class Kind : uint8_t
        {
            Line,   // of text: x[0], y[0] - x[1], y[1]
            Bar,    // a counter's, with its border: the same
            Sprite, // the four corners
        };
        struct Item
        {
            Kind kind = Kind::Sprite;
            Owner owner = Owner::Screen;
            uint32_t frame = 0;
            float glyph = 0.0f; // a HUD text's letters are this high (0: not asked)
            float x[4] = {}, y[4] = {};
        };
        constexpr uint32_t kKeep = 3u;                  // game frames: the renderer draws an item a little after the game did
        constexpr float kCorner = 1.5f, kMargin = 4.0f; // 640x448 pixels
        constexpr float kSymbol = 40.0f;                // the largest button symbol in a text
        constexpr float kGlyphHeight = 22.0f;           // at a vertical scale of 1 (the font's line step is 18)
        constexpr float kGlyphQuad = 20.0f;             // the letter's quad itself, at a vertical scale of 1 (28 at 1.4, 39 at 1.96)
        constexpr float kGlyphSlack = 2.5f;
        constexpr float kTopText = 100.0f, kBottomText = 330.0f; // where a text's first line starts: above, below

        std::atomic<bool> g_on{sa_env::defaultOn("SA_HUD_SCRIPT")};
        std::atomic<bool> g_texts{sa_env::defaultOn("SA_HUD_TEXTS")};
        std::atomic<bool> g_frameOn{sa_env::defaultOn("SA_HUD_FRAME")};
        core::hook::WholeSite g_spritesSite{"script sprites", core::hook::WholeSite::Kind::Watch}; // drawing waits for the packets
        std::atomic<bool> g_any{false};
        std::mutex g_mutex;
        std::vector<Item> g_items;   // g_mutex
        ui::Rect g_name[kNames];     // g_mutex
        uint32_t g_frame = 0;        // the game thread, like the next
        Owner g_string = Owner::None; // whose string is being printed
        uint32_t g_fromBottom = 0;   // who called PrintStringFromBottom, which calls PrintString
        bool g_newString = false;    // its first line has not come yet
        PS2Runtime::RecompiledFunction g_origBottom = nullptr, g_origHud = nullptr, g_origPrint = nullptr, g_origLine = nullptr, g_origSprites = nullptr,
                                       g_origBar = nullptr;

        void noteItem(Item item)
        {
            item.frame = g_frame;
            std::lock_guard<std::mutex> lock(g_mutex);
            g_items.push_back(item);
            g_any.store(true, std::memory_order_relaxed);
        }

        // the HUD's draw, once per game frame: the items of older frames go
        PS2_GUEST_CC void newHudFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            ++g_frame;
            if (g_any.load(std::memory_order_relaxed))
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_items.erase(std::remove_if(g_items.begin(), g_items.end(), [](const Item &i) { return g_frame - i.frame > kKeep; }), g_items.end());
                g_any.store(!g_items.empty(), std::memory_order_relaxed);
            }
            g_origHud(rdram, ctx, runtime);
        }

        bool inCounters(uint32_t ra)
        {
            return (ra >= addr::kFnCountersDraw && ra < addr::kCountersDrawEnd) || (ra >= addr::kFnRampageTextDraw && ra < addr::kRampageTextDrawEnd);
        }

        // a text of the HUD by who prints it; y: where its first line starts
        Owner hudText(uint32_t ra, float y)
        {
            using namespace addr;
            const auto in = [ra](uint32_t from, uint32_t to) { return ra >= from && ra < to; };
            if (in(kFnAreaNameDraw, kFnVehicleNameDraw))
                return Owner::AreaName;
            if (in(kFnVehicleNameDraw, kFnCountersDraw))
                return Owner::VehicleName;
            if (in(kFnMissionTitleDraw, kMissionTitleDrawEnd))
                return Owner::MissionTitle;
            if (in(kFnSubtitlesDraw, kFnMissionTitleDraw) || in(kFnGarageTextDraw, kGarageTextDrawEnd) || in(kFnRadioNameDraw, kRadioNameDrawEnd) ||
                in(kFnTripSkipTextDraw, kTripSkipTextDrawEnd) || in(kFnPickupTextDraw, kPickupTextDrawEnd))
                return y < kTopText ? Owner::TextTop : y < kBottomText ? Owner::TextMiddle : Owner::TextBottom;
            return Owner::None;
        }

        PS2_GUEST_CC void printFromBottom(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_fromBottom = GPR_U32(ctx, 31);
            g_origBottom(rdram, ctx, runtime);
        }

        // whose string it is tells the return address: a checkpoint can cut the call short, so no "inside" flag around the callers
        PS2_GUEST_CC void printString(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            uint32_t ra = GPR_U32(ctx, 31);
            if (ra >= addr::kFnFontPrintFromBottom && ra < addr::kFontPrintFromBottomEnd)
                ra = g_fromBottom;
            g_newString = true;
            g_string = ra == addr::kRaScriptTextPrint || (ra >= addr::kFnScriptMenuDraw && ra < addr::kScriptMenuDrawEnd) ? Owner::Screen
                       : inCounters(ra)                                                                                   ? Owner::Counter
                                                                                                                          : hudText(ra, ctx->f[13]);
            g_origPrint(rdram, ctx, runtime);
        }

        // one line of a string, its place and width known (the line processor's registers)
        PS2_GUEST_CC void printLine(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (g_string != Owner::None && (ra == addr::kRaFontLineWrapped || ra == addr::kRaFontLineLast))
            {
                const bool fromLeft = !rdram[addr::kFontCentre] && !rdram[addr::kFontRightJustify];
                const float width = fromLeft ? ctx->f[23] - ctx->f[24] : ctx->f[23]; // $f24: the string's x, $f23: the line's end / width
                Item i;
                i.kind = Kind::Line;
                i.owner = g_string;
                i.x[0] = ctx->f[12] - kMargin;
                i.x[1] = ctx->f[12] + width + kMargin;
                if (rdram[addr::kFontJustify]) // its spaces are stretched to the wrap edge
                    i.x[1] = std::max(i.x[1], sa_guest::load<float>(rdram, addr::kFontWrapX, true));
                i.y[0] = ctx->f[13] - kMargin;
                i.y[1] = ctx->f[13] + kGlyphHeight * sa_guest::load<float>(rdram, addr::kFontScaleX + 4u, true);
                if (isHudText(g_string))
                    i.glyph = kGlyphQuad * sa_guest::load<float>(rdram, addr::kFontScaleX + 4u, true);
                noteItem(i);
                if (isName(g_string))
                {
                    const ui::Rect line{i.x[0], i.y[0], i.x[1], i.y[1]};
                    std::lock_guard<std::mutex> lock(g_mutex);
                    ui::Rect &name = g_name[nameIndex(g_string)];
                    name = g_newString ? line : name.united(line);
                }
                g_newString = false;
            }
            g_origLine(rdram, ctx, runtime);
        }

        // a progress bar: $f12 left, $f13 top, $a0 width, $a1 height
        PS2_GUEST_CC void counterBar(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (inCounters(GPR_U32(ctx, 31)))
            {
                Item i;
                i.kind = Kind::Bar;
                i.owner = Owner::Counter;
                i.x[0] = ctx->f[12] - kMargin;
                i.x[1] = ctx->f[12] + static_cast<float>(GPR_U32(ctx, 4) & 0xFFFFu) + kMargin;
                i.y[0] = ctx->f[13] - kMargin;
                i.y[1] = ctx->f[13] + static_cast<float>(GPR_U32(ctx, 5) & 0xFFu) + kMargin;
                noteItem(i);
            }
            g_origBar(rdram, ctx, runtime);
        }

        // [sa] ARCADE: the script's pictures cover the PS2's whole screen (an arcade machine, the television of a school): what is beside that
        // picture in a wide window was never on the PS2's screen. Two black rectangles hide it, in the last entries of the game's own
        // table: up to a pixel into the 640, so the renderer's squeeze puts them at the picture's edges. Nothing at 4:3. They go at the end of
        // the draw, or at the next one when that was cut short and finished without the hook.
        bool coversScreen(const uint8_t *rdram, uint32_t when)
        {
            int corners = 0;
            for (uint32_t n = 0; n < addr::kScriptSpriteCount; ++n)
            {
                const uint32_t at = addr::kScriptSprites + n * addr::kScriptSpriteSize;
                const uint32_t type = sa_guest::load<uint32_t>(rdram, at, true);
                if (type != addr::kScriptSpriteDrawn && type != addr::kScriptSpriteTurned)
                    continue; // a plain rectangle is a fade or already as wide as the window
                if (rdram[at + 4u] != when)
                    continue;
                float b[4];
                std::memcpy(b, rdram + at + 8u, sizeof b);
                corners |= cornersCovered(b);
            }
            return corners == 15;
        }
        void sideEntries(uint8_t *rdram, uint32_t when, bool set)
        {
            for (int side = 0; side < 2; ++side)
            {
                const uint32_t at = addr::kScriptSprites + (addr::kScriptSpriteCount - 2u + static_cast<uint32_t>(side)) * addr::kScriptSpriteSize;
                const uint32_t type = set ? addr::kScriptSpriteRect : 0u, black = 0xFF000000u;
                std::memcpy(rdram + at, &type, sizeof type);
                if (!set)
                    continue;
                const float box[5] = {side ? 639.0f : -640.0f, 0.0f, side ? 1280.0f : 0.5f, 448.0f, 0.0f};
                rdram[at + 4u] = static_cast<uint8_t>(when);
                std::memcpy(rdram + at + 8u, box, sizeof box);
                std::memcpy(rdram + at + 8u + sizeof box, &black, sizeof black);
            }
        }

        // the script's sprites and rectangles; $a0: those drawn before the fade, or the ones after it
        PS2_GUEST_CC void scriptSprites(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint8_t when = static_cast<uint8_t>(GPR_U32(ctx, 4));
            for (uint32_t n = 0; n < addr::kScriptSpriteCount; ++n)
            {
                const uint32_t at = addr::kScriptSprites + n * addr::kScriptSpriteSize;
                const uint32_t type = sa_guest::load<uint32_t>(rdram, at, true);
                if (type == 0u || type > 5u || rdram[at + 4u] != when)
                    continue;
                float b[5]; // left, top, right, bottom, angle
                std::memcpy(b, rdram + at + 8u, sizeof b);
                const float cx = 0.5f * (b[0] + b[2]), cy = 0.5f * (b[1] + b[3]), hx = cx - b[0], hy = cy - b[1];
                const float c = type == 5u ? std::cos(b[4]) : 1.0f, s = type == 5u ? std::sin(b[4]) : 0.0f;
                Item i;
                for (int k = 0; k < 4; ++k)
                {
                    const float dx = k & 1 ? hx : -hx, dy = k & 2 ? hy : -hy;
                    i.x[k] = cx + dx * c - dy * s;
                    i.y[k] = cy + dx * s + dy * c;
                }
                noteItem(i);
            }
            static bool left = false; // the game's thread
            if (std::exchange(left, false))
                for (uint32_t n = addr::kScriptSpriteCount - 2u; n < addr::kScriptSpriteCount; ++n)
                {
                    const uint32_t at = addr::kScriptSprites + n * addr::kScriptSpriteSize;
                    const float x = sa_guest::load<float>(rdram, at + (n & 1u ? 16u : 8u), true); // still the hook's own: the outer edge
                    if (x == (n & 1u ? 1280.0f : -640.0f))
                        std::memset(rdram + at, 0, 4);
                }
            constexpr uint32_t kLast = addr::kScriptSprites + (addr::kScriptSpriteCount - 2u) * addr::kScriptSpriteSize;
            const bool sides = g_frameOn.load(std::memory_order_relaxed) && coversScreen(rdram, when) && !sa_guest::load<uint32_t>(rdram, kLast, true) &&
                               !sa_guest::load<uint32_t>(rdram, kLast + addr::kScriptSpriteSize, true);
            if (!sides)
                return g_origSprites(rdram, ctx, runtime);
            sideEntries(rdram, when, true);
            left = true;
            if (!core::hook::callWhole(g_spritesSite, g_origSprites, rdram, ctx, runtime))
                return;
            left = false;
            sideEntries(rdram, when, false);
        }

        bool inItem(const Item &i, const float *xy, uint32_t count, bool text)
        {
            if (i.kind != Kind::Sprite)
            {
                float lo[2] = {xy[0], xy[1]}, hi[2] = {xy[0], xy[1]};
                for (uint32_t k = 2; k < 2u * count; ++k)
                {
                    lo[k & 1u] = std::min(lo[k & 1u], xy[k]);
                    hi[k & 1u] = std::max(hi[k & 1u], xy[k]);
                }
                if (i.kind == Kind::Bar)
                    return lo[0] >= i.x[0] && hi[0] <= i.x[1] && lo[1] >= i.y[0] && hi[1] <= i.y[1];
                if (!text && (hi[0] - lo[0] > kSymbol || hi[1] - lo[1] > kSymbol))
                    return false;
                // a letter of another text that crosses this one has another height; an apostrophe's cell is smaller, its top is the line's
                const float less = i.glyph - (hi[1] - lo[1]);
                if (text && i.glyph > 0.0f && (less < -kGlyphSlack || (less > kGlyphSlack && std::fabs(lo[1] - i.y[0] - kMargin) > kGlyphSlack)))
                    return false;
                // a letter's cell is wider than the letter, so the last one's middle can lie behind the line's end: its left edge counts
                const float x = text && i.glyph > 0.0f ? lo[0] + kMargin : 0.5f * (lo[0] + hi[0]), y = 0.5f * (lo[1] + hi[1]); // the glyph's middle: an outline's edge may lie outside
                return x >= i.x[0] && x <= i.x[1] && y >= i.y[0] && y <= i.y[1];
            }
            for (uint32_t k = 0; k < count; ++k)
            {
                bool corner = false;
                for (int c = 0; c < 4 && !corner; ++c)
                    corner = std::fabs(xy[2 * k] - i.x[c]) < kCorner && std::fabs(xy[2 * k + 1] - i.y[c]) < kCorner;
                if (!corner)
                    return false;
            }
            return true;
        }

        // the grey box behind a text (its background): as wide as the line at least, and the line's middle is in it
        bool holdsLine(const Item &i, const float *xy, uint32_t count)
        {
            if (i.kind != Kind::Line || i.owner != Owner::Screen)
                return false;
            float lo[2] = {xy[0], xy[1]}, hi[2] = {xy[0], xy[1]};
            for (uint32_t k = 2; k < 2u * count; ++k)
            {
                lo[k & 1u] = std::min(lo[k & 1u], xy[k]);
                hi[k & 1u] = std::max(hi[k & 1u], xy[k]);
            }
            const float y = 0.5f * (i.y[0] + kMargin + i.y[1]);
            return lo[0] <= i.x[0] + kMargin + kCorner && hi[0] >= i.x[1] - kMargin - kCorner && y > lo[1] && y < hi[1];
        }
    }

    void keepWhole(bool on) { g_on = on; }
    void keepTexts(bool on) { g_texts = on; }

    ui::Rect nameBox(int name)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return name >= 0 && name < kNames && g_texts.load(std::memory_order_relaxed) ? g_name[name] : ui::Rect{};
    }
    void keepScriptFrame(bool on) { g_frameOn = on; }
    bool framesKept() { return g_frameOn.load(std::memory_order_relaxed); }

    Owner ownerOf(const float *xy, uint32_t count, bool text, bool plain)
    {
        const bool script = g_on.load(std::memory_order_relaxed), texts = g_texts.load(std::memory_order_relaxed);
        if (!g_any.load(std::memory_order_relaxed) || (!script && !texts))
            return Owner::None;
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const Item &i : g_items)
            if (!(isHudText(i.owner) ? texts : script))
                continue;
            else if ((i.kind == Kind::Line || !text) && inItem(i, xy, count, text)) // a line has sprites too: its button symbols
                return i.owner;
            else if (plain && holdsLine(i, xy, count))
                return i.owner;
        return Owner::None;
    }

    void install(PS2Runtime &runtime)
    {
        if (!g_on.load() && !g_texts.load())
            return;
        // the list is only kept short by the HUD's draw: nothing is noted without it
        if (!core::hook::replace(runtime, addr::kFnHudDraw, &newHudFrame, g_origHud, "hud"))
            return;
        if (core::hook::replace(runtime, addr::kFnFontPrintString, &printString, g_origPrint, "hud"))
        {
            core::hook::replace(runtime, addr::kFnFontPrintLine, &printLine, g_origLine, "hud");
            core::hook::replace(runtime, addr::kFnFontPrintFromBottom, &printFromBottom, g_origBottom, "hud");
        }
        core::hook::replace(runtime, addr::kFnDrawScriptSprites, &scriptSprites, g_origSprites, "hud");
        core::hook::replace(runtime, addr::kFnDrawBar, &counterBar, g_origBar, "hud");
    }
}
