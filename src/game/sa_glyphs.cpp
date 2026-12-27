// [sa] See sa_glyphs.h. Which device the prompts name, and the pads' names, are core/input/prompt_device.cpp.
#include "game/sa_glyphs.h"
#include "util/clock.h" // sa_clock::nowMs
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_controls.h"
#include "game/sa_timing.h"
#include "game/sa_gang_core.h"
#include "game/sa_padicons.h" // the pad's buttons as our own pictures
#include "game/sa_trainer.h" // notify
#include "game/sa_yesno.h" // [sa] YESNO: the questions drawn, (Y) / (N)
#include "game/sa_yesno_text.h"
#include "ui/gametext.h" // tr
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_side_executor.h"
#include "settings/settings.h"
#include "game/sa_addr.h"
#include "core/guest/hook.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::glyphs
{
    using core::prompts::active;
    using core::prompts::Button;
    using core::prompts::Device;
    using core::prompts::deviceName;
    using core::prompts::name;

    namespace
    {
        // CFont (SLUS_209.46). The string is $a0 except where noted. GetNumberLines (0x2a6fd0) and the print path of
        // PrintString (0x2a6fe0) reach the line processor by a tail jump that no hook sees, so their callers are hooked.
        constexpr uint32_t kFnPrintString = addr::kFnFontPrintString;       // PrintString(x, y, text)
        constexpr uint32_t kFnGetNumberLines = addr::kFnFontGetNumberLines; // GetNumberLines(x, y, text)
        constexpr uint32_t kFnProcessString = addr::kFnFontProcessString;   // the line processor (print, text in $a1, x, y)
        constexpr uint32_t kFnGetTextRect = addr::kFnFontGetTextRect;       // GetTextRect(rect *, x, y, text in $a1)
        constexpr uint32_t kFnGetStringWidth = addr::kFnFontGetStringWidth; // GetStringWidth(text, whole, ...)

        constexpr uint32_t kSlotSize = 1024u; // a rewritten string (the game's longest help text is ~400 bytes)
        constexpr uint32_t kSlots = 16u;      // ring: a rewritten string lives until 15 more were made

        const bool g_envOff = core::prompts::symbolsOnly();                  // SA_GLYPHS=0
        std::atomic<bool> g_on{!g_envOff};                                   // `glyphs on|off`
        std::atomic<uint64_t> g_rewritten{0}, g_seen{0};                     // `glyphs` statistics
        std::atomic<int64_t> g_climbSaid{-1}; // ms, the last time the game's throttle help named the pitch keys too (rewrite, flyHint)
        uint32_t g_ring = 0;                                                 // guest address of the slots (game thread)
        uint32_t g_next = 0;
        bool g_ringFailed = false;
        PS2Runtime::RecompiledFunction g_origPrint = nullptr, g_origLines = nullptr, g_origProcess = nullptr,
                                       g_origRect = nullptr, g_origWidth = nullptr;

        // ---- names ----
        int bound(const char *action) { return settings::value(std::string("controls.k_") + action); }

        // The key that presses `b` now (sa_controls.cpp's mapper by context; ps2_pad.cpp's fixed PS2 layout), 0 = none.
        int keyFor(Button b)
        {
            using platform::Key;
            if (controls::legacyKeymap())
            {
                switch (b)
                {
                case Button::Cross: return platform::KEY_LEFT_SHIFT;
                case Button::Square: return platform::KEY_SPACE;
                case Button::Triangle: return platform::KEY_F;
                case Button::Circle: return platform::KEY_LEFT_CONTROL;
                case Button::L1: return platform::KEY_Q;
                case Button::R1: return platform::KEY_E;
                case Button::L2: return platform::KEY_Z;
                case Button::R2: return platform::KEY_X;
                case Button::L3: return platform::KEY_C;
                case Button::R3: return platform::KEY_V;
                case Button::Start: return platform::KEY_ENTER;
                case Button::Select: return platform::KEY_BACKSPACE;
                case Button::Up: return platform::KEY_UP;
                case Button::Down: return platform::KEY_DOWN;
                case Button::Left: return platform::KEY_LEFT;
                case Button::Right: return platform::KEY_RIGHT;
                }
                return 0;
            }
            using controls::Context;
            const Context ctx = controls::context();
            // [sa] Aircraft overrides name the key that actually reaches the corresponding pad button.
            if (ctx == Context::Aircraft && (b == Button::Circle || b == Button::L1))
            {
                const int k = bound(b == Button::Circle ? "air_primary" : "air_secondary");
                if (k)
                    return k;
            }
            switch (b) // the same in every context
            {
            case Button::Start: return platform::KEY_ESCAPE;
            case Button::Left: return platform::KEY_LEFT;
            case Button::Right: return platform::KEY_RIGHT;
            default: break;
            }
            if (ctx == Context::Menu)
            {
                switch (b)
                {
                case Button::Cross: return platform::KEY_ENTER;
                case Button::Triangle: return bound("use") ? bound("use") : platform::KEY_BACKSPACE; // short: the menu's prompts sit at fixed places
                case Button::Select: return bound("camera");
                case Button::Up: return platform::KEY_UP;
                case Button::Down: return platform::KEY_DOWN;
                // the map screen's buttons (sa_mapmenu.h): zoom in / out, target on / off, blip menu
                case Button::L2: return platform::KEY_Q;
                case Button::R2: return platform::KEY_E;
                case Button::Circle: return platform::KEY_LEFT_CONTROL;
                case Button::R1: return platform::KEY_B;
                default: return 0;
                }
            }
            if (ctx == Context::OnFoot)
            {
                switch (b)
                {
                case Button::Cross: return bound("sprint");
                case Button::Square: return bound("jump");
                case Button::Triangle: return bound("use");
                case Button::Circle: return bound("fire");
                case Button::R1: return bound("aim");
                case Button::L1: return bound("l1");
                case Button::L2: return bound("look_left");
                case Button::R2: return bound("look_right");
                case Button::L3: return bound("crouch");
                case Button::R3: return bound("behind");
                case Button::Select: return bound("camera");
                case Button::Up: return platform::KEY_UP;
                case Button::Down: return platform::KEY_DOWN;
                default: return 0;
                }
            }
            switch (b) // a vehicle
            {
            case Button::Cross: return bound("forward");
            case Button::Square: return bound("back");
            case Button::Triangle: return bound("use");
            case Button::Circle: return bound("fire");
            case Button::R1: return bound("handbrake");
            case Button::L1: return bound("aim");
            case Button::L2: return bound("look_left");
            case Button::R2: return bound("look_right");
            case Button::L3: return bound("horn");
            case Button::R3: return bound("submission");
            case Button::Select: return bound("camera");
            case Button::Up: return ctx == Context::Aircraft || ctx == Context::Bike ? platform::KEY_WHEEL_UP : platform::KEY_UP; // the arrows pitch
            case Button::Down: return ctx == Context::Aircraft || ctx == Context::Bike ? platform::KEY_WHEEL_DOWN : platform::KEY_DOWN;
            default: return 0;
            }
        }

        // The game's token letter -> button (CFont's token parser 0x2a7f20: x o q t u d < > k m a j v c, either case)
        bool tokenButton(char c, Button &b)
        {
            switch (c)
            {
            case 'x': case 'X': b = Button::Cross; return true;
            case 'o': case 'O': b = Button::Circle; return true;
            case 'q': case 'Q': b = Button::Square; return true;
            case 't': case 'T': b = Button::Triangle; return true;
            case 'u': case 'U': b = Button::Up; return true;
            case 'd': case 'D': b = Button::Down; return true;
            case '<': b = Button::Left; return true;
            case '>': b = Button::Right; return true;
            case 'k': case 'K': b = Button::L1; return true;
            case 'm': case 'M': b = Button::L2; return true;
            case 'a': case 'A': b = Button::L3; return true;
            case 'j': case 'J': b = Button::R1; return true;
            case 'v': case 'V': b = Button::R2; return true;
            case 'c': case 'C': b = Button::R3; return true;
            default: return false;
            }
        }

        // [sa] PADLAYOUT: the pad button that does `b`'s job now. For the game's own texts only: our menus keep Cross = select.
        struct ButtonBit { Button button; uint16_t mask; char token; };
        constexpr ButtonBit kButtonBits[] = {
            {Button::Cross, 0x4000u, 'x'}, {Button::Circle, 0x2000u, 'o'}, {Button::Square, 0x8000u, 'q'}, {Button::Triangle, 0x1000u, 't'},
            {Button::L1, 0x0400u, 'k'},    {Button::L2, 0x0100u, 'm'},     {Button::L3, 0x0002u, 'a'},     {Button::R1, 0x0800u, 'j'},
            {Button::R2, 0x0200u, 'v'},    {Button::R3, 0x0004u, 'c'},     {Button::Start, 0x0008u, 0},    {Button::Select, 0x0001u, 0},
            {Button::Up, 0x0010u, 'u'},    {Button::Down, 0x0040u, 'd'},   {Button::Left, 0x0080u, '<'},   {Button::Right, 0x0020u, '>'},
        };
        const ButtonBit *padButtonFor(Button b)
        {
            const auto *from = std::find_if(std::begin(kButtonBits), std::end(kButtonBits), [b](const ButtonBit &e) { return e.button == b; });
            const padlayout::Kind kind = controls::padKindNow();
            if (from == std::end(kButtonBits))
                return nullptr;
            // [sa] The pad remap precedes the layout, including Classic. Undo them in reverse order.
            const uint16_t pad = controls::remappedFrom(padlayout::buttonFor(kind, from->mask));
            if (pad == from->mask)
                return nullptr; // keep the original token, including its case
            const auto *to = std::find_if(std::begin(kButtonBits), std::end(kButtonBits), [pad](const ButtonBit &e) { return e.mask == pad; });
            return to == std::end(kButtonBits) ? nullptr : to;
        }
        bool modernPad() { return controls::padKindNow() != padlayout::Kind::Classic; }
        std::atomic<int64_t> g_namedL1{-1000}, g_namedL2{-1000}; // ms, a text with that button drawn

        // A button as the game's texts name it on `d`.
        std::string promptName(Button b, Device d)
        {
            const ButtonBit *pad = d == Device::Keyboard || d == Device::Touch ? nullptr : padButtonFor(b);
            return name(pad ? pad->button : b, d);
        }

        bool isDpad(Button b) { return b == Button::Up || b == Button::Down || b == Button::Left || b == Button::Right; }

        // In the air, on a bike and in a car the left stick's up and down use the lean keys (sa_controls.cpp, arrowsTilt).
        bool tiltsWithArrows()
        {
            const controls::Context c = controls::context();
            return c == controls::Context::Aircraft || c == controls::Context::Bike || c == controls::Context::Car;
        }

        // [sa] The vehicle tilt keys may be rebound. With the switch off the arrows remain fixed.
        std::string tiltKey(bool forward)
        {
            static const bool bindable = sa_env::defaultOn("SA_BINDABLE_GAMEPLAY_KEYS");
            const int k = bindable ? bound(forward ? "lean_forward" : "lean_back") : (forward ? platform::KEY_UP : platform::KEY_DOWN);
            return k ? std::string(platform::keyName(k, true)) : std::string();
        }

        // The keyboard's words for the sticks: the movement keys, the mouse.
        std::string moveKeys()
        {
            if (!controls::legacyKeymap() && tiltsWithArrows() && bound("left") && bound("right") && !tiltKey(true).empty() && !tiltKey(false).empty())
                return tiltKey(true) + "/" + tiltKey(false) + " and " + platform::keyName(bound("left"), true) + "/" +
                       platform::keyName(bound("right"), true) + " keys"; // forward / back on the stick; W / S is the throttle
            std::string s;
            for (const char *a : {"forward", "left", "back", "right"})
            {
                const int k = controls::legacyKeymap() ? 0 : bound(a);
                if (!k) // the old fixed keys: the US W/A/S/D places, named as the player's layout has them (AZERTY: Z/Q/S/D)
                    return std::string(platform::keyName(platform::KEY_W, true)) + "/" + platform::keyName(platform::KEY_A, true) + "/" +
                           platform::keyName(platform::KEY_S, true) + "/" + platform::keyName(platform::KEY_D, true) + " keys";
                if (!s.empty())
                    s += '/';
                s += platform::keyName(k, true);
            }
            return s + " keys";
        }

        // [sa] The lessons of the schools say where to push the left stick ("pull back on the left analog stick to lift the nose"). With the
        // keys' names alone that read "pull back on the W/A/S/D keys", and S is the brake: each direction becomes its own key.
        void nameStickDirections(std::string &s)
        {
            if (controls::legacyKeymap() || s.find("analog stick") == std::string::npos)
                return;
            const bool arrows = tiltsWithArrows();
            auto key = [](const char *action) { const int k = bound(action); return k ? "(" + std::string(platform::keyName(k, true)) + ")" : std::string(); };
            const auto tilt = [](bool forward) { const std::string k = tiltKey(forward); return k.empty() ? std::string() : "(" + k + ")"; };
            const std::string back = arrows ? tilt(false) : key("back"), ahead = arrows ? tilt(true) : key("forward"), left = key("left"), right = key("right");
            if (back.empty() || ahead.empty() || left.empty() || right.empty())
                return;
            struct Phrase
            {
                const char *said; // the first letter is also tried as a capital
                std::string key;
            };
            const Phrase phrases[] = {
                {"hold the left analog stick diagonally down and left", "hold " + back + " and " + left},
                {"hold the left analog stick diagonally down and right", "hold " + back + " and " + right},
                {"hold the left analog stick diagonally up and either left or right", "hold " + ahead + " and " + left + " or " + right},
                {"pull back quickly and hold the left analog stick", "quickly press and hold " + back},
                {"pull back on the left analog stick", "hold " + back},
                {"push and hold the left analog stick directly left", "hold " + left},
                {"push the left analog stick directly left quickly and hold", "quickly press and hold " + left},
                {"push and hold the left analog stick forward", "hold " + ahead},
                {"push the left analog stick forward", "hold " + ahead},
                {"push forward on the left analog stick", "hold " + ahead},
            };
            for (const Phrase &p : phrases)
            {
                std::string said = p.said, to = p.key;
                sa_util::replaceEvery(s, said.c_str(), to);
                said[0] = static_cast<char>(said[0] - 'a' + 'A');
                to[0] = static_cast<char>(to[0] - 'a' + 'A');
                sa_util::replaceEvery(s, said.c_str(), to);
            }
        }

        // [sa] YESNO: the keyboard's (Y) / (N) for a question's answer buttons (0: none)
        yesno::Question keyQuestion(const std::string &text, Device d)
        {
            return d == Device::Keyboard && yesno::namesKeys() ? yesno::parseQuestion(text.c_str()) : yesno::Question{};
        }
        bool sameToken(char a, char b) { return a && std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }

        // Quick test (game thread, every font call): any token the rewrite would change.
        bool hasButtonToken(const char *s, Device d)
        {
            bool dpad = false;
            for (const char *p = std::strchr(s, '~'); p && p[1]; p = std::strchr(p + 1, '~'))
            {
                Button b;
                if (d == Device::Keyboard && p[2] == '~' && gang::promptAction(p[1]) &&
                    !controls::legacyKeymap() && gang::isGangPrompt(s))
                    return true;
                if (p[2] == '~' && tokenButton(p[1], b) && !isDpad(b))
                    return true;
                dpad = dpad || (p[2] == '~' && tokenButton(p[1], b));
            }
            if (dpad && keyQuestion(s, d).any()) // [sa] YESNO: "~>~ YES or ~<~ NO" names Y and N
                return true;
            return d == Device::Keyboard && (std::strstr(s, "analog stick") || std::strstr(s, "Analog stick"));
        }

        // ---- the font hooks (game thread) ----
        void noteBumpers(const char *s, size_t size)
        {
            for (const char *p = static_cast<const char *>(std::memchr(s, '~', size)); p && p[1] && p + 2 < s + size; p = std::strchr(p + 1, '~'))
                if (Button b; p[2] == '~' && tokenButton(p[1], b) && (b == Button::L1 || b == Button::L2))
                    (b == Button::L1 ? g_namedL1 : g_namedL2).store(sa_clock::nowMs(), std::memory_order_relaxed);
        }
        // The device whose names go into the texts: a pad drawn as pictures keeps the game's tokens, as the disc's own pictures do.
        Device wordsDevice()
        {
            const Device d = active();
            // [sa] Original PS2 fixes the artwork. Touch presses the original buttons
            // even with a Modern or remapped pad, so keep their jobs too.
            if (d == Device::PlayStation && core::prompts::lastDevice() == Device::Touch)
                return Device::Touch;
            return d != Device::Keyboard && d != Device::Touch && padicons::iconsShown() ? Device::PlayStation : d;
        }
        // `reg` holds a guest string pointer: when it has tokens to rewrite, point it at a rewritten copy.
        void rewriteArg(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, int reg)
        {
            if (!g_on.load(std::memory_order_relaxed))
                return;
            const uint32_t ptr = GPR_U32(ctx, reg) & 0x1FFFFFFFu;
            if (ptr == 0u || ptr >= PS2_RAM_SIZE)
                return;
            const size_t avail = std::min<size_t>(kSlotSize - 1, PS2_RAM_SIZE - ptr);
            const void *end = std::memchr(rdram + ptr, 0, avail);
            if (!end)
                return; // longer than a slot: as it is
            const size_t len = static_cast<const uint8_t *>(end) - (rdram + ptr);
            const bool tokens = std::memchr(rdram + ptr, '~', len) != nullptr;
            // [sa] YESNO: a question on screen, whatever the device (Y / N answer it while it shows)
            if (tokens)
                yesno::noteDrawnText(reinterpret_cast<const char *>(rdram + ptr));
            if (const uint32_t ring = g_ring & 0x1FFFFFFFu; ring && ptr >= ring && ptr < ring + kSlots * kSlotSize)
                return; // [sa] PADLAYOUT: ours already; twice would name another button
            if (tokens && modernPad())
                noteBumpers(reinterpret_cast<const char *>(rdram + ptr), len);
            const Device d = wordsDevice();
            if (d == Device::Touch || (d == Device::PlayStation && !tokens))
                return;
            char text[kSlotSize];
            std::memcpy(text, rdram + ptr, len + 1);
            g_seen.fetch_add(1, std::memory_order_relaxed);
            if (!hasButtonToken(text, d))
                return;
            const std::string out = rewrite(text, d);
            if (out.size() + 1 > kSlotSize || out == text)
                return;
            if (!g_ring && !g_ringFailed)
            {
                g_ring = ps2MainOf(runtime)->guestMalloc(kSlotSize * kSlots, 16u);
                g_ringFailed = g_ring == 0u;
                if (g_ringFailed)
                    std::fprintf(stderr, "[sa-glyphs] no guest memory for the rewritten text: PS2 symbols stay\n");
            }
            if (!g_ring)
                return;
            const uint32_t slot = (g_ring & 0x1FFFFFFFu) + (g_next++ % kSlots) * kSlotSize;
            std::memcpy(rdram + slot, out.c_str(), out.size() + 1);
            SET_GPR_U32(ctx, reg, slot);
            g_rewritten.fetch_add(1, std::memory_order_relaxed);
        }

        // A prompt that is one button and nothing else ("~X~": the lesson screens of the driving, flying, bike and boat schools) stands
        // in a gap as wide as the symbol, and its word is a text of its own right of it. A key's name is drawn smaller there, and the
        // word moves right by what the name takes more. The word can be drawn before the button, so the gap is the one of a frame ago:
        // by the clock, since the host's frames run ahead of the game's without a frame cap (the word then stood on the name).
        struct Gap
        {
            float x = 0.0f, y = 0.0f, shift = 0.0f;
            int64_t ms = 0; // when it was drawn
        };
        Gap g_gaps[4];
        uint32_t g_nextGap = 0;
        constexpr int64_t kGapMs = 250;
        constexpr float kGapWidth = 48.0f, kGapLine = 6.0f, kGapScale = 0.5f; // in the script's 640 x 448 screen

        bool loneButton(const uint8_t *rdram, uint32_t ptr, Button &b)
        {
            ptr &= 0x1FFFFFFFu;
            if (ptr == 0u || ptr + 4u > PS2_RAM_SIZE)
                return false;
            const char *s = reinterpret_cast<const char *>(rdram + ptr);
            return s[0] == '~' && s[1] && s[2] == '~' && !s[3] && tokenButton(s[1], b) && !isDpad(b);
        }

        PS2_GUEST_CC void printHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const Device d = wordsDevice();
            Button b;
            if (!g_on.load(std::memory_order_relaxed) || d == Device::PlayStation || d == Device::Touch)
            {
                rewriteArg(rdram, ctx, runtime, 4); // [sa] PADLAYOUT: another symbol, as wide
                return g_origPrint(rdram, ctx, runtime);
            }
            const int64_t now = sa_clock::nowMs();
            if (!loneButton(rdram, GPR_U32(ctx, 4), b) || promptName(b, d).empty())
            {
                for (const Gap &g : g_gaps)
                    if (g.ms && now - g.ms <= kGapMs && ctx->f[12] > g.x && ctx->f[12] < g.x + kGapWidth && std::fabs(ctx->f[13] - g.y) < kGapLine)
                    {
                        ctx->f[12] += g.shift;
                        break;
                    }
                rewriteArg(rdram, ctx, runtime, 4);
                return g_origPrint(rdram, ctx, runtime);
            }
            float scale[2], small[2];
            std::memcpy(scale, rdram + addr::kFontScaleX, sizeof(scale));
            small[0] = scale[0] * kGapScale, small[1] = scale[1];
            const float wide = static_cast<float>(promptName(b, d).size() + 2) * scale[0] * kGapScale * 20.0f;
            g_gaps[g_nextGap++ % 4u] = {ctx->f[12], ctx->f[13], std::max(0.0f, wide - 26.0f), now};
            std::memcpy(rdram + addr::kFontScaleX, small, sizeof(small));
            rewriteArg(rdram, ctx, runtime, 4);
            const uint32_t ra = GPR_U32(ctx, 31);
            g_origPrint(rdram, ctx, runtime); // leaves by a tail jump to the line processor: run on until that is done too
            if (ctx->pc != ra && !core::hook::finishGuestCall(ra, rdram, ctx, runtime))
                return; // cut short: the next text sets its own scale
            std::memcpy(rdram + addr::kFontScaleX, scale, sizeof(scale));
        }

        // [sa] PADLAYOUT: the pause menu's picture of the controls names the buttons as Modern has them (padlayout::renamePage)
        PS2Runtime::RecompiledFunction g_origOrientation = nullptr;
        PS2_GUEST_CC void orientationHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            constexpr uint32_t kPlaces = 0x50u, kKeys = 0xF0u, kOnFoot = 0x35u; // on its stack: x, y of a row; its names. Of the menu ($s1): which page
            const uint32_t sp = GPR_U32(ctx, 29) & 0x1FFFFFFFu, menu = GPR_U32(ctx, 17) & 0x1FFFFFFFu;
            if (GPR_U32(ctx, 31) == addr::kControlsPageFilled && controls::modernLayout() && sp < PS2_RAM_SIZE - 0x400u && menu < PS2_RAM_SIZE - 0x40u)
            {
                const bool foot = rdram[menu + kOnFoot] != 0;
                padlayout::renamePage(reinterpret_cast<padlayout::PageRow *>(rdram + sp + kKeys), foot);
                if (!foot) // "Look behind" between L2 and R2: those are gas and brake now
                {
                    const float away = -1000.0f;
                    std::memcpy(rdram + sp + kPlaces + 8u * (padlayout::kPageRows - 1) + 4u, &away, sizeof(away));
                }
            }
            g_origOrientation(rdram, ctx, runtime);
        }

        template <PS2Runtime::RecompiledFunction *Orig, int Reg>
        PS2_GUEST_CC void fontHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            rewriteArg(rdram, ctx, runtime, Reg);
            (*Orig)(rdram, ctx, runtime);
        }
    }

    std::string keyboardName(Button b)
    {
        const int k = keyFor(b);
        return k ? platform::keyName(k, true) : ""; // the game's font too: its characters only
    }

    std::string rewrite(const std::string &text, Device d)
    {
        if (d == Device::PlayStation) // [sa] PADLAYOUT: the symbols of the buttons that do it now
        {
            std::string out = text;
            for (size_t i = 0; i + 2 < out.size(); ++i)
            {
                Button b;
                if (out[i] != '~' || out[i + 2] != '~' || !tokenButton(out[i + 1], b))
                    continue;
                if (const ButtonBit *pad = isDpad(b) ? nullptr : padButtonFor(b); pad && pad->token)
                    out[i + 1] = pad->token;
                i += 2;
            }
            return out;
        }
        if (d == Device::Touch) // the touch controls show the PS2 symbols: the game's own tokens
            return text;
        std::string out;
        out.reserve(text.size() + 32);
        const yesno::Question q = keyQuestion(text, d); // [sa] YESNO
        const bool gangKeys = d == Device::Keyboard && !controls::legacyKeymap() &&
                              text.find('~') != std::string::npos && gang::isGangPrompt(text);
        for (size_t i = 0; i < text.size(); ++i)
        {
            Button b;
            if (gangKeys && text[i] == '~' && i + 2 < text.size() && text[i + 2] == '~')
                if (const char *action = gang::promptAction(text[i + 1]))
                {
                    const int k = bound(action);
                    out += '(';
                    out += k ? platform::keyName(k, true) : "Unbound";
                    out += ')';
                    i += 2;
                    continue;
                }
            if (q.any() && text[i] == '~' && i + 2 < text.size() && text[i + 2] == '~' && (sameToken(q.yes, text[i + 1]) || sameToken(q.no, text[i + 1])))
            {
                out += '(';
                out += platform::keyName(sameToken(q.yes, text[i + 1]) ? platform::KEY_Y : platform::KEY_N);
                out += ')';
                i += 2;
                continue;
            }
            if (text[i] == '~' && i + 2 < text.size() && text[i + 2] == '~' && tokenButton(text[i + 1], b) &&
                !isDpad(b)) // the D-pad's arrows: right for a gamepad, and the arrow keys are the D-pad on the keyboard
            {
                const std::string n = promptName(b, d);
                if (!n.empty()) // a keyboard without a key for it: the PS2 symbol stays
                {
                    // the game's fonts draw '[' and ']' as other symbols; parentheses are in every font
                    out += '(';
                    out += n;
                    out += ')';
                    i += 2;
                    continue;
                }
            }
            out += text[i];
        }
        if (d == Device::Keyboard)
        {
            // [sa] The lesson's Cross prompt is throttle. The roll itself uses the left stick sideways;
            // name both configured actions so a keyboard player can follow the first ring.
            if (text.find("to do a barrel roll") != std::string::npos && controls::context() == controls::Context::Aircraft)
            {
                const int left = bound("left"), gas = bound("forward");
                if (left && gas)
                    out += " " + ui::gametext::trf("Hold {0} to steer left and {1} to accelerate.",
                                                 {platform::keyName(left, true), platform::keyName(gas, true)});
            }
            nameStickDirections(out);
            const std::string move = moveKeys();
            sa_util::replaceEvery(out, "left analog stick", move);
            sa_util::replaceEvery(out, "Left analog stick", move);
            sa_util::replaceEvery(out, "right analog stick", "mouse");
            sa_util::replaceEvery(out, "Right analog stick", "Mouse");
            // [sa] "Supply Lines" explains throttle, rudder and guns, never how to climb: its throttle help (the only one that names
            // Cross and Square to who flies a toy plane) says it too. English like the keys above: the game's font has no other letters for sure
            bool heli = false, remote = false;
            if (text.find("~x~") != std::string::npos && text.find("~q~") != std::string::npos && !controls::legacyKeymap() &&
                controls::flying(heli, remote) && remote && !heli)
            {
                const std::string up = tiltKey(false), down = tiltKey(true);
                if (!up.empty() && !down.empty())
                {
                    out += " Press (" + up + ") to climb, (" + down + ") to dive.";
                    g_climbSaid.store(sa_clock::nowMs());
                }
            }
        }
        return out;
    }

    uint16_t namedBumpers()
    {
        constexpr int64_t kShowsMs = 300;
        const int64_t since = sa_clock::nowMs() - kShowsMs;
        return static_cast<uint16_t>((g_namedL1.load(std::memory_order_relaxed) > since ? padlayout::kL1 : 0) | (g_namedL2.load(std::memory_order_relaxed) > since ? padlayout::kL2 : 0));
    }

    // [sa] The game seldom names the pitch keys. "Supply Lines" explains the
    // throttle, the rudder and the guns only: rewrite() adds it to that help. Every other toy plane a mission hands over ("Beefy Baron"
    // has no help at all) gets it as a message at the right edge for eight seconds, and so do the first plane and the first helicopter
    // of a start, in the first three starts with one (sa.ini's state). "New Model Army" explains its helicopter itself. A hidden run
    // only with SA_FLY_HINT=1.
    static void flyHint()
    {
        static uint32_t last = 0; // the aircraft of the last frame
        static int64_t since = 0;
        static bool toldIt = false, told[2] = {}; // this aircraft; plane, helicopter
        bool heli = false, remote = false;
        const uint32_t veh = controls::flying(heli, remote);
        const int64_t now = sa_clock::nowMs();
        if (veh != last)
            toldIt = false;
        if (!veh || veh != last || active() != Device::Keyboard || controls::legacyKeymap() || controls::heldByScene() || ps2control::gameInputBlocked())
        {
            last = veh;
            since = now;
            return;
        }
        const int64_t kSettleMs = remote ? 5000 : 1500; // remote: the mission's own help comes first
        constexpr float kSeconds = 8.0f;
        if (now - since < kSettleMs || toldIt || (remote && g_climbSaid.load() >= since) || (remote ? heli : told[heli]))
            return;
        const bool forced = sa_env::is1("SA_FLY_HINT");
        const char *const state = heli ? "controls.fly_hint_heli" : "controls.fly_hint";
        const int seen = std::atoi(settings::state(state).c_str());
        toldIt = told[heli] = true;
        if (!forced && (ps2control::hiddenMode() || (!remote && seen >= 3)))
            return;
        const std::string forward = tiltKey(true), back = tiltKey(false);
        if (forward.empty() || back.empty())
            return;
        trainer::notify(heli ? ui::gametext::trf("Helicopter: {0} tilts it forward, {1} back.", {forward, back})
                             : ui::gametext::trf("Flying: {0} goes up, {1} goes down.", {back, forward}), kSeconds);
        if (!forced && seen < 3)
            settings::setState({{state, std::to_string(seen + 1)}});
    }

    void frame()
    {
        flyHint();
        // [sa] After dancing, explain positive replies once when the keyboard's Y is available.
        static int64_t lastDanceHint = 0;
        const int64_t dance = timing::recentDanceEnd();
        if (dance && dance != lastDanceHint && active() == Device::Keyboard &&
            controls::context() == controls::Context::OnFoot && !ps2control::gameInputBlocked() &&
            !trainer::locksGame() && yesno::positiveReplyAvailable())
        {
            lastDanceHint = dance;
            if (!ps2control::hiddenMode())
                trainer::notify(ui::gametext::tr("After dancing, aim at the person and press Y to reply positively."), 8.0f);
        }
        core::prompts::frame();
        padicons::frame();
    }

    void install(PS2Runtime &runtime)
    {
        // (frame() seeds the first device from the real controllers and the screen: it runs before the first text)
        ps2control::addCommand("glyphs", [](const std::string &args, ps2control::Reply reply) {
            // glyphs                     state
            // glyphs on|off              the rewrite (A/B in one run)
            // glyphs icons [on|off]      our pictures of the pad's buttons (off: the disc's, an Xbox or Nintendo pad's in words), which were drawn
            // glyphs last <device>       what Auto thinks was used last (hidden runs have no pad)
            // glyphs text <device> TEXT  TEXT rewritten for a device (keyboard / playstation / xbox / nintendo)
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            auto parseDevice = [](const std::string &s, Device &d) {
                for (Device c : {Device::Keyboard, Device::PlayStation, Device::Xbox, Device::Nintendo, Device::Touch})
                    if (s == deviceName(c))
                        return d = c, true;
                return false;
            };
            if (verb == "on" || verb == "off")
            {
                g_on = verb == "on" && !g_envOff;
                return reply(g_on ? "ok on" : "ok off");
            }
            if (verb == "icons")
            {
                if (!rest.empty())
                    padicons::setIcons(rest != "off");
                return reply("ok " + padicons::iconState() + padicons::drawnPictures());
            }
            if (verb == "last")
            {
                Device d;
                if (!parseDevice(rest, d))
                    return reply("error glyphs last keyboard|playstation|xbox|nintendo|touch");
                core::prompts::setLast(d);
                return reply("ok");
            }
            if (verb == "sim") // glyphs sim mouse|pad|key: one frame of that device's use, as frame() sees it
            {
                if (rest == "mouse")
                    platform::noteRealMouseActivity(40.0f);
                else if (rest == "pad")
                    core::prompts::simulatePad();
                else
                    return reply("error glyphs sim mouse|pad");
                return reply("ok");
            }
            if (verb == "text")
            {
                const size_t sp2 = rest.find(' ');
                Device d;
                if (sp2 != std::string::npos && rest.substr(0, sp2) == "active")
                    d = wordsDevice(); // same choice as the font hook, including pictures
                else if (sp2 == std::string::npos || !parseDevice(rest.substr(0, sp2), d))
                    return reply("error glyphs text active|<device> TEXT");
                return reply("ok " + rewrite(rest.substr(sp2 + 1), d));
            }
            char out[320];
            std::snprintf(out, sizeof out, "ok on=%d env_off=%d setting=%d active=%s last=%s pad=%d family=%d ctx=%s seen=%llu rewritten=%llu icons=%s bumpers=%x",
                          g_on.load() ? 1 : 0, g_envOff ? 1 : 0, settings::value("controls.prompts"), deviceName(active()),
                          deviceName(core::prompts::lastDevice()), platform::gamepadConnected() ? 1 : 0,
                          static_cast<int>(platform::gamepadFamily()), controls::contextName(controls::context()),
                          static_cast<unsigned long long>(g_seen.load()), static_cast<unsigned long long>(g_rewritten.load()), padicons::iconState().c_str(), namedBumpers());
            reply(out);
        });
        if (g_envOff)
        {
            std::fprintf(stderr, "[sa-glyphs] SA_GLYPHS=0: PS2 button symbols\n");
            return;
        }
        padicons::install();
        bool ok = core::hook::replace(runtime, kFnPrintString, &printHook, g_origPrint, "glyphs");
        ok = core::hook::replace(runtime, kFnGetNumberLines, &fontHook<&g_origLines, 4>, g_origLines, "glyphs") && ok;
        ok = core::hook::replace(runtime, kFnProcessString, &fontHook<&g_origProcess, 5>, g_origProcess, "glyphs") && ok;
        ok = core::hook::replace(runtime, kFnGetTextRect, &fontHook<&g_origRect, 5>, g_origRect, "glyphs") && ok;
        ok = core::hook::replace(runtime, kFnGetStringWidth, &fontHook<&g_origWidth, 4>, g_origWidth, "glyphs") && ok;
        ok = core::hook::replace(runtime, addr::kFnFontSetOrientation, &orientationHook, g_origOrientation, "glyphs") && ok;
        std::fprintf(stderr, "[sa-glyphs] button prompts follow the controller%s\n", ok ? "" : " (some font calls not hooked)");
    }
}
