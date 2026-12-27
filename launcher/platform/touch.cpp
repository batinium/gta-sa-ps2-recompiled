// Touch for every backend, written once (docs/LAUNCHER.md, "Touch"): fingers become the pointer the widgets already
// read, and a list of the frame's touch events for what needs more than one finger. A phone's backend calls touchFeed()
// with what the OS reports; on a desktop with touchSimulate() the left mouse button is a finger,
// which is also how the touch UI is run and photographed on a computer. Nothing here knows an OS.
#include "platform/platform.h"

#include <cmath>
#include <deque>
#include <utility>

namespace platform
{
    namespace
    {
        // What the pointer shows in one frame. A finger has no hover, so a tap is spread over frames the way a mouse
        // makes it: the pointer arrives (inside, not pressed), then it presses, then it lets go. The widgets pick what is
        // under the pointer from the frame before, and this is what makes that work for a finger that lands and presses
        // at once.
        struct PointerFrame
        {
            float x = 0, y = 0;
            bool inside = false, down = false, pressed = false, released = false, moved = false;
        };

        bool g_sim = false;
        bool g_fed = false;              // the most recent pointer was a real finger
        std::deque<PointerFrame> g_queue;
        std::vector<Touch> g_incoming;   // events since the last frame
        int g_primary = -1;              // the finger that drives the pointer
        bool g_simDown = false;
        float g_simX = 0, g_simY = 0;
        float g_simKeyboard = 0;
        bool g_wantText = false, g_wantNext = false;
        TextKind g_kind = TextKind::Plain, g_kindNext = TextKind::Plain;
        PointerFrame g_last;

        void push(const PointerFrame &f)
        {
            // moves in a row are one: only where the finger is now matters
            if (f.moved && !f.pressed && !f.released && !g_queue.empty() && g_queue.back().moved && g_queue.back().down == f.down &&
                !g_queue.back().pressed && !g_queue.back().released)
                g_queue.back() = f;
            else
                g_queue.push_back(f);
        }

        void fingerDown(int id, float x, float y)
        {
            g_incoming.push_back({Touch::Down, id, x, y});
            if (g_primary >= 0)
                return; // a second finger: only an event
            g_primary = id;
            PointerFrame arrive;
            arrive.x = x, arrive.y = y, arrive.inside = true, arrive.moved = true;
            push(arrive);
            PointerFrame press = arrive;
            press.down = press.pressed = true, press.moved = false;
            push(press);
        }

        void fingerMove(int id, float x, float y)
        {
            g_incoming.push_back({Touch::Move, id, x, y});
            if (id != g_primary)
                return;
            PointerFrame f;
            f.x = x, f.y = y, f.inside = f.down = f.moved = true;
            push(f);
        }

        void fingerUp(int id, Touch::Phase phase, float x, float y)
        {
            g_incoming.push_back({phase, id, x, y});
            if (id != g_primary)
                return;
            g_primary = -1;
            if (phase == Touch::Cancel)
            {
                // A cancelled contact is neither a click nor a drop. Discard just its queued
                // press/moves, preserving complete taps that arrived in the same event batch.
                while (!g_queue.empty() && g_queue.back().inside && !g_queue.back().released)
                    g_queue.pop_back();
                push({}); // clear active widgets even when another finger arrives immediately
                return;
            }
            PointerFrame f;
            f.x = x, f.y = y, f.inside = true, f.released = true;
            push(f);
        }
    }

    void touchFeed(int id, Touch::Phase phase, float x, float y)
    {
        g_fed = true;
        if (phase == Touch::Down)
            fingerDown(id, x, y);
        else if (phase == Touch::Move)
            fingerMove(id, x, y);
        else
            fingerUp(id, phase, x, y);
        window.needsRedraw = true;
    }

    void resetTouchPointer()
    {
        g_queue.clear();
        g_incoming.clear();
        g_primary = -1;
        g_simDown = g_fed = false;
        g_last = {};
        input.touches.clear();
        input.mouseInside = input.mouseMoved = false;
        input.mouseX = input.mouseY = -1e6f;
        input.down[kMouseLeft] = input.pressed[kMouseLeft] = input.released[kMouseLeft] = false;
        input.clicks = 0;
        window.touchPointer = g_sim;
    }

    void touchSimulate(bool on) { g_sim = on; }

    void wantTextInput(bool want, TextKind kind)
    {
        if (want && (!g_wantNext || kind > g_kindNext)) // the more secret kind wins
            g_kindNext = kind;
        g_wantNext = g_wantNext || want;
    }
    bool textInputWanted() { return g_wantText; }
    TextKind textInputKind() { return g_kind; }
    void setKeyboardHeight(float pixels) { window.keyboardHeight = pixels; }
    void touchSimulateKeyboard(float pixels) { g_simKeyboard = pixels; }
    void setSafeArea(const Insets &pixels) { window.safeArea = pixels; }

    SizeClass sizeClassFor(float widthPixels, float scale)
    {
        const float dp = widthPixels / (scale > 0 ? scale : 1.0f);
        return dp < 600 ? SizeClass::Compact : dp < 840 ? SizeClass::Medium : SizeClass::Expanded;
    }

    void touchFrame()
    {
        window.portrait = window.height >= window.width;
        window.sizeClass = sizeClassFor(float(window.width), window.dpiScale);
        g_wantText = g_wantNext;
        g_kind = g_wantNext ? g_kindNext : TextKind::Plain;
        g_wantNext = false;
        g_kindNext = TextKind::Plain;
        if (g_simKeyboard > 0)
            window.keyboardHeight = g_wantText ? g_simKeyboard : 0.0f;

        if (g_sim)
        {
            // the mouse as the backend left it: its presses and moves
            const bool pressed = input.pressed[kMouseLeft], released = input.released[kMouseLeft];
            if ((pressed || released || input.mouseMoved) && std::fabs(input.mouseX) < 1e5f)
            {
                g_simX = input.mouseX;
                g_simY = input.mouseY;
            }
            if (pressed)
            {
                g_simDown = true;
                fingerDown(0, g_simX, g_simY);
            }
            else if (g_simDown && input.mouseMoved)
                fingerMove(0, g_simX, g_simY);
            if (released && g_simDown)
            {
                g_simDown = false;
                fingerUp(0, Touch::Up, g_simX, g_simY);
            }
        }
        // Real mouse activity after a gesture takes the pointer back. SDL filters
        // the synthetic mouse events from a finger before updating these fields.
        if (g_primary < 0 && g_queue.empty() &&
            (input.mouseMoved || input.pressed[kMouseLeft] || input.pressed[kMouseRight] || input.pressed[kMouseMiddle] || input.wheel))
            g_fed = false;
        window.touchPointer = g_sim || g_fed;
        input.touches = std::move(g_incoming);
        g_incoming.clear();
        if (!window.touchPointer)
            return;

        // the pointer of this frame
        if (!g_queue.empty())
        {
            g_last = g_queue.front();
            g_queue.pop_front();
        }
        else
        {
            g_last.pressed = g_last.released = g_last.moved = false;
            if (g_primary < 0)
                g_last.inside = g_last.down = false; // let go, or never there: nothing under the pointer
        }
        input.mouseInside = g_last.inside;
        input.mouseX = g_last.inside ? g_last.x : -1e6f;
        input.mouseY = g_last.inside ? g_last.y : -1e6f;
        input.mouseMoved = g_last.moved;
        input.down[kMouseLeft] = g_last.down;
        input.pressed[kMouseLeft] = g_last.pressed;
        input.released[kMouseLeft] = g_last.released;
        input.clicks = g_last.pressed ? 1 : 0;
        if (!g_queue.empty())
            window.needsRedraw = true; // the rest of a tap is still to come
    }
}
