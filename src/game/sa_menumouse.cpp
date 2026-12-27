// [sa] The mouse in the game's own menus. See sa_menumouse.h.
#include "game/sa_menumouse.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_mapmenu.h"
#include "util/clock.h"
#include "core/guest/hook.h"
#include "core/input/picture_mouse.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::menumouse
{
    namespace
    {
        using namespace ::gtasa::addr::byfile::menumouse;
        using core::picturemouse::Pointer; // the mouse in the game's 640 x 448 picture
        
        constexpr uint16_t PAD_UP = 0x0010u, PAD_RIGHT = 0x0020u, PAD_DOWN = 0x0040u, PAD_LEFT = 0x0080u;
        constexpr uint16_t PAD_TRIANGLE = 0x1000u, PAD_CROSS = 0x4000u;
        constexpr uint16_t kPadKeys = PAD_UP | PAD_RIGHT | PAD_DOWN | PAD_LEFT | PAD_TRIANGLE | PAD_CROSS;

        // ---- the rows of the screen the game is on
        struct Row
        {
            int index = 0;        // the game's number (kRow)
            int action = 0;       // the item's action
            bool choose = false;  // a row to point at (not a title or a label)
            bool value = false;   // it has a value on the right: left and right change it
            float x = 0, y = 0;   // where its text starts
            float left = 0, top = 0, right = 0, bottom = 0;
        };

        // actions whose row shows a value (an on / off, a choice, a slider): what DrawStandardMenus prints at the right edge (and 0xF, 0x10:
        // the Audio page's radio and sound effects volume, bars)
        bool hasValue(int a)
        {
            switch (a)
            {
            case 7: case 8: case 9: case 0xA: case 0xB: case 0xC: case 0xD: case 0xF: case 0x10: case 0x11: case 0x12: case 0x13: case 0x1C: case 0x1D:
            case 0x1E: case 0x1F: case 0x23: case 0x24:
                return true;
            default:
                return false;
            }
        }

        std::vector<Row> frontRows(const uint8_t *ram)
        {
            std::vector<Row> out;
            const int screen = static_cast<int8_t>(ram[kScreen]);
            if (screen < 0 || screen > 0x30)
                return out;
            const uint32_t base = kScreens + static_cast<uint32_t>(screen) * kScreenSize;
            for (uint32_t i = 0; i < kItemMax; ++i)
            {
                const uint32_t it = base + kItemsAt + i * kItemSize;
                Row r;
                r.index = static_cast<int>(i);
                r.action = ram[it];
                if (r.action == 0)
                    break;
                r.x = sa_guest::rd16s(it + 0xC);
                r.y = sa_guest::rd16s(it + 0xE);
                r.choose = r.action != 1 && r.action != 3 && ram[it + 1] != 0u && r.y > 0.0f && r.y < 440.0f;
                r.value = hasValue(r.action);
                out.push_back(r);
            }
            // each row owns the space down to the next one (the game spaces them by 30 and fewer for long lists)
            for (size_t i = 0; i < out.size(); ++i)
            {
                float pitch = 28.0f;
                for (size_t j = i + 1; j < out.size(); ++j)
                    if (out[j].y > out[i].y + 4.0f)
                    {
                        pitch = std::clamp(out[j].y - out[i].y, 14.0f, 40.0f);
                        break;
                    }
                Row &r = out[i];
                r.top = r.y - pitch * 0.2f;
                r.bottom = r.y + pitch * 0.8f;
                if (std::fabs(r.x - 320.0f) < 70.0f) // centred
                    r.left = r.x - 230.0f, r.right = r.x + 230.0f;
                else // from the left edge (or the right one) to its mirror image: the label and its value on the right
                    r.left = std::min(r.x, 640.0f - r.x) - 14.0f, r.right = std::max(r.x, 640.0f - r.x) + 14.0f;
            }
            return out;
        }

        // ---- the pause menu's tabs: their names are printed by the game in order (1..8, two rows of four); where is noted
        constexpr int kTabs = 8;
        std::mutex g_tabMutex;
        struct TabSpot
        {
            float x = 0, y = 0;
        } g_tabSpots[kTabs];
        int g_tabCount = 0;
        int64_t g_tabsAtMs = -100000;
        bool g_tabsDrawing = false; // the game thread is inside the tab drawing
        std::atomic<uint8_t *> g_ram{nullptr}; // seen by a hook, for the `menumouse` command
        PS2Runtime::RecompiledFunction g_origTabs = nullptr, g_origPrint = nullptr;

                PS2_GUEST_CC void tabNameHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_ram.store(rdram, std::memory_order_relaxed);
            if (g_tabsDrawing)
            {
                const std::lock_guard<std::mutex> lock(g_tabMutex);
                if (g_tabCount < kTabs)
                    g_tabSpots[g_tabCount++] = {ctx->f[12], ctx->f[13]};
            }
            g_origPrint(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void tabsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                const std::lock_guard<std::mutex> lock(g_tabMutex);
                g_tabCount = 0;
            }
            g_tabsDrawing = true;
            g_origTabs(rdram, ctx, runtime);
            g_tabsDrawing = false;
            const std::lock_guard<std::mutex> lock(g_tabMutex);
            if (g_tabCount == kTabs)
                g_tabsAtMs = sa_clock::nowMs();
        }

        struct TabBox
        {
            int tab = 0; // 1..8
            float left = 0, top = 0, right = 0, bottom = 0;
        };
        std::vector<TabBox> tabBoxes()
        {
            std::vector<TabBox> out;
            const std::lock_guard<std::mutex> lock(g_tabMutex);
            if (g_tabCount != kTabs || sa_clock::nowMs() - g_tabsAtMs > 600)
                return out;
            for (int i = 0; i < kTabs; ++i)
            {
                const TabSpot &s = g_tabSpots[i];
                TabBox b;
                b.tab = i + 1;
                b.left = s.x - 10.0f;
                b.top = s.y; // the name's middle is 10 below its y; the two rows are 20 apart
                b.bottom = s.y + 20.0f;
                // up to the next name of the row (they sit 20 apart), the last one as far as the first one's mirror image
                const int next = (i % 4 == 3) ? -1 : i + 1, first = (i / 4) * 4;
                b.right = next >= 0 ? g_tabSpots[next].x - 10.0f : 640.0f - g_tabSpots[first].x + 10.0f;
                out.push_back(b);
            }
            return out;
        }

        // ---- buttons the mouse presses on the pad: down for a while, up for a while (the game reads the pad once a frame)
        struct Step
        {
            uint16_t mask;
            int holdMs, gapMs;
        };
        struct State
        {
            std::vector<Step> seq;
            size_t at = 0;
            int64_t phaseStart = 0;
            bool down = false;
            // what the click is after
            enum class Goal { None, Tab, EnterRow } goal = Goal::None;
            int target = 0;      // the tab, or the row
            int tries = 0;
            int64_t goalAt = 0;
            int64_t keepRowUntil = 0; // after entering a page the game sets the row to 0: set it again
            int keepRow = -1;
            Pointer last;
            bool pointing = false; // the mouse moved after the last key
            bool wheelPrev[2] = {false, false};
            int hoverRow = -1, hoverTab = 0;
            uint32_t polls = 0, clicks = 0, backs = 0, wheels = 0, moves = 0;
            bool wasOn = false;
        } g_s;

        bool steps(const State &s) { return s.at < s.seq.size(); } // a press is queued
        void pulse(State &s, uint16_t mask, int hold = 70, int gap = 70)
        {
            if (s.seq.size() - std::min(s.at, s.seq.size()) > 8)
                return;
            if (!steps(s))
                s.seq.clear(), s.at = 0;
            s.seq.push_back({mask, hold, gap});
        }
        void cancel(State &s)
        {
            s.seq.clear();
            s.at = 0;
            s.down = false;
            s.goal = State::Goal::None;
            s.keepRow = -1;
        }
        // the pad press of the step that is on now (0: none); moves on to the next step when the time is over
        uint16_t stepNow(State &s, int64_t now)
        {
            if (!steps(s))
                return 0;
            const Step &st = s.seq[s.at];
            if (!s.down)
            {
                s.down = true;
                s.phaseStart = now;
            }
            const int64_t t = now - s.phaseStart;
            if (t < st.holdMs)
                return st.mask;
            if (t >= st.holdMs + st.gapMs)
            {
                ++s.at;
                s.down = false;
                if (!steps(s))
                {
                    s.seq.clear();
                    s.at = 0;
                }
            }
            return 0;
        }

        // the D-pad presses that bring the pause menu from tab `from` to tab `to`: Up / Down go to the other row, Left / Right
        // step round a row of four (read off the game's tables of the tab change: 1 2 3 4, 5 6 7 8)
        uint16_t tabStep(int from, int to)
        {
            if (from < 1 || from > kTabs)
                return PAD_RIGHT;
            const int row = (from - 1) / 4, col = (from - 1) % 4, row2 = (to - 1) / 4, col2 = (to - 1) % 4;
            if (row != row2)
                return PAD_DOWN;
            const int right = (col2 - col + 4) % 4;
            return right <= 2 ? PAD_RIGHT : PAD_LEFT;
        }
    }

    void apply(uint8_t *ram, uint16_t &btns, bool on, bool (*keyDown)(int))
    {
        State &s = g_s;
        const bool menu = ram && on && ram[kMenuOn] != 0u;
        if (!menu)
        {
            if (s.wasOn)
                cancel(s);
            s.wasOn = false;
            s.last = Pointer{};
            s.pointing = false;
            return;
        }
        s.wasOn = true;
        ++s.polls;
        const int64_t now = sa_clock::nowMs();
        const bool startMenu = ram[kStart] != 0u, entered = ram[kEntered] != 0u || startMenu; // the start menu has no tabs: its rows are always lit
        const int cur = static_cast<int32_t>(sa_guest::rd32(kRow)), tab = ram[kTab];

        // a key or the pad was used: the mouse waits until it moves again
        if (const uint16_t used = static_cast<uint16_t>(~btns) & kPadKeys; used != 0u && !steps(s))
        {
            s.pointing = false;
            s.goal = State::Goal::None;
        }

        const Pointer p = gtasa::mapmenu::pointer(); // the real mouse, or the one `mapmouse` pretends in a hidden run
        if (p.valid && (std::fabs(p.x - s.last.x) + std::fabs(p.y - s.last.y) > 0.5f))
        {
            if (!s.pointing)
                ++s.moves;
            s.pointing = true;
        }
        const bool left = p.valid && (p.buttons & core::picturemouse::kLeft);
        const bool lastLeft = s.last.valid && (s.last.buttons & core::picturemouse::kLeft);
        const bool lastRight = s.last.valid && (s.last.buttons & core::picturemouse::kRight);
        const bool clicked = left && !lastLeft;
        const bool back = p.valid && (p.buttons & core::picturemouse::kRight) && !lastRight;
        s.last = p;

        const std::vector<Row> rows = frontRows(ram);
        const std::vector<TabBox> tabs = startMenu ? std::vector<TabBox>{} : tabBoxes();
        const bool anyRow = std::any_of(rows.begin(), rows.end(), [](const Row &r) { return r.choose; });
        s.hoverRow = -1;
        s.hoverTab = 0;
        if (p.valid)
        {
            for (const Row &r : rows)
                if (r.choose && p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom)
                {
                    s.hoverRow = r.index;
                    break;
                }
            for (const TabBox &t : tabs)
                if (p.x >= t.left && p.x < t.right && p.y >= t.top && p.y < t.bottom)
                {
                    s.hoverTab = t.tab;
                    break;
                }
            if (s.hoverTab != 0)
                s.hoverRow = -1;
        }
        // the Cross press goes on while the row is held where the click was
        const bool selecting = steps(s) && s.goal == State::Goal::None && s.keepRow >= 0;

        // ---- buttons
        if (back && !steps(s))
        {
            cancel(s);
            pulse(s, PAD_TRIANGLE);
            ++s.backs;
        }
        else if (clicked)
        {
            ++s.clicks;
            cancel(s);
            if (s.hoverTab != 0 && !startMenu)
            {
                s.goal = State::Goal::Tab;
                s.target = s.hoverTab;
                s.tries = 0;
                s.goalAt = 0;
            }
            else if (s.hoverRow >= 0)
            {
                if (entered)
                {
                    s.keepRow = s.hoverRow;
                    s.keepRowUntil = now + 400;
                    sa_guest::wr32(kRow, s.hoverRow);
                    pulse(s, PAD_CROSS);
                }
                else // the page is not entered yet: Cross enters it, then the row clicked is the one chosen
                {
                    s.goal = State::Goal::EnterRow;
                    s.target = s.hoverRow;
                    s.goalAt = now;
                    pulse(s, PAD_CROSS);
                }
            }
            else if (!anyRow && p.valid) // a page with no rows (the stats, the brief, the map ...): Cross is what there is to press
                pulse(s, PAD_CROSS);
        }

        // ---- a click on a tab: step to it with the D-pad (leave the page first), one press at a time
        if (s.goal == State::Goal::Tab && !steps(s) && now >= s.goalAt)
        {
            if (!entered && tab == s.target)
                s.goal = State::Goal::None;
            else if (++s.tries > 12)
                s.goal = State::Goal::None;
            else
            {
                pulse(s, entered ? PAD_TRIANGLE : tabStep(tab, s.target));
                s.goalAt = now + 160 + 70 + 70; // the page changes in the frames after the press
            }
        }
        // ---- a click on a row of a page that was not entered: once it is, that row is chosen (a second click opens it)
        if (s.goal == State::Goal::EnterRow && !steps(s))
        {
            if (entered)
            {
                s.keepRow = s.target;
                s.keepRowUntil = now + 350;
                s.goal = State::Goal::None;
            }
            else if (now - s.goalAt > 1500)
                s.goal = State::Goal::None;
        }

        // ---- pointing: the highlight follows the pointer
        const bool setRow = s.keepRow >= 0 && now < s.keepRowUntil;
        if (setRow)
            sa_guest::wr32(kRow, s.keepRow);
        else
        {
            s.keepRow = -1;
            if (entered && s.pointing && !steps(s) && s.hoverRow >= 0 && cur != s.hoverRow && s.goal == State::Goal::None)
                sa_guest::wr32(kRow, s.hoverRow);
        }
        (void)selecting;

        // ---- the wheel
        if (keyDown)
        {
            const bool up = keyDown(platform::KEY_WHEEL_UP), down = keyDown(platform::KEY_WHEEL_DOWN);
            const bool upNew = up && !s.wheelPrev[0], downNew = down && !s.wheelPrev[1];
            s.wheelPrev[0] = up;
            s.wheelPrev[1] = down;
            if ((upNew || downNew) && p.valid && !steps(s))
            {
                ++s.wheels;
                const Row *over = nullptr;
                for (const Row &r : rows)
                    if (r.index == (entered ? cur : s.hoverRow))
                        over = &r;
                const bool onTabs = !entered && !startMenu && !tabs.empty() && p.y >= tabs.front().top;
                if (onTabs || (entered && over && over->value && s.hoverRow == cur))
                    pulse(s, upNew ? PAD_LEFT : PAD_RIGHT, 50, 50); // the tabs and a value: up is "more", the tabs go back
                else
                    pulse(s, upNew ? PAD_UP : PAD_DOWN, 50, 50);
                s.pointing = false; // the wheel moves the highlight itself
            }
        }

        // ---- the press that is on now goes into the pad
        if (const uint16_t mask = stepNow(s, now); mask != 0u)
            btns = static_cast<uint16_t>(btns & ~mask);
    }

    void install(PS2Runtime &runtime)
    {
        if (!core::hook::tryReplace(runtime, kFnRenderTabs, &tabsHook, g_origTabs) ||
            !core::hook::tryReplace(runtime, ::gtasa::addr::kFnFontPrintString, &tabNameHook, g_origPrint))
            std::fprintf(stderr, "[sa-menumouse] cannot hook the pause menu's tabs: the mouse cannot change tabs\n");
        ps2control::addCommand("menumouse", [](const std::string &args, ps2control::Reply reply) {
            // the state: where the game is and what the pointer is over (`rows`: the rows and the tabs too)
            const State &s = g_s;
            const uint8_t *ram = g_ram.load();
            char buf[500];
            std::string out;
            if (ram)
            {
                std::snprintf(buf, sizeof(buf), "game menuOn=%u userPause=%u screen=%d row=%d entered=%u start=%u tab=%u ctxOn=%d\n", ram[kMenuOn], ram[::gtasa::addr::kMenuActive],
                              static_cast<int8_t>(ram[kScreen]), static_cast<int32_t>(sa_guest::rd32(kRow)), ram[kEntered], ram[kStart], ram[kTab], s.wasOn ? 1 : 0);
                out += buf;
            }
            std::snprintf(buf, sizeof(buf), "ok polls=%u clicks=%u backs=%u wheels=%u moves=%u hoverRow=%d hoverTab=%d goal=%d steps=%d pointing=%d",
                          s.polls, s.clicks, s.backs, s.wheels, s.moves, s.hoverRow, s.hoverTab, static_cast<int>(s.goal), steps(s) ? 1 : 0,
                          s.pointing ? 1 : 0);
            out += buf;
            if (args.rfind("rows", 0) == 0 && ram)
            {
                for (const Row &r : frontRows(ram))
                {
                    const uint32_t it = kScreens + static_cast<uint32_t>(static_cast<int8_t>(ram[kScreen])) * kScreenSize + kItemsAt + r.index * kItemSize;
                    char key[9] = {};
                    std::memcpy(key, ram + it + 1, 8);
                    std::snprintf(buf, sizeof(buf), "\nrow %d action=%d choose=%d value=%d key=%s kind=%u target=%d xy=%.0f,%.0f align=%d box=[%.0f,%.0f %.0f,%.0f]",
                                  r.index, r.action, r.choose, r.value, key, ram[it + 9], static_cast<int8_t>(ram[it + 0xA]), r.x, r.y,
                                  static_cast<int8_t>(ram[it + 0x10]), r.left, r.top, r.right, r.bottom);
                    out += buf;
                }
                for (const TabBox &t : tabBoxes())
                {
                    std::snprintf(buf, sizeof(buf), "\ntab %d [%.0f,%.0f %.0f,%.0f]", t.tab, t.left, t.top, t.right, t.bottom);
                    out += buf;
                }
            }
            reply(out);
        });
    }
}
