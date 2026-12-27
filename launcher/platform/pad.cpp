#include "pad.h"

#include "platform.h"

#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

#if defined(SA_LAUNCHER_SDL3)
#include "platform_sdl3.h"
#elif defined(_WIN32)
#include <windows.h>
#include <xinput.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <linux/input.h>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace platform::pad
{
    unsigned stickButtons(float x, float y) // -1..1, down and right positive
    {
        constexpr float kPush = 0.6f;
        return (y < -kPush ? kUp : y > kPush ? kDown : 0u) | (x < -kPush ? kLeft : x > kPush ? kRight : 0u);
    }

    namespace
    {
        constexpr double kFirstRepeat = 0.4, kRepeat = 0.12;
        [[maybe_unused]] constexpr double kLookEvery = 2.0; // for a pad plugged in later
        unsigned g_held = 0;
        double g_repeatAt = 0;
        bool g_shiftSet = false;

        void tapKey(int key, bool shift = false)
        {
            input.keyPressed[key] = true;
            if (shift && !input.shift)
                input.shift = g_shiftSet = true;
            window.needsRedraw = true;
        }
    }

    void feedPads(unsigned now_, double now, bool listen, bool list)
    {
        // Require a neutral sample after startup, focus changes or a game.
        static bool rearm = true;
        if (!listen || rearm)
        {
            rearm = !listen || now_ != 0;
            g_held = now_;
            return;
        }
        unsigned fresh = now_ & ~g_held;
        const unsigned moves = kUp | kDown | kLeft | kRight | kPrevious | kNext;
        if (fresh)
            g_repeatAt = now + kFirstRepeat;
        else if ((now_ & moves) && now >= g_repeatAt)
        {
            fresh = now_ & moves;
            g_repeatAt = now + kRepeat;
        }
        g_held = now_;
        if (!fresh)
            return;
        if (fresh & kA)
        {
            input.padActivate = true;
            tapKey(kKeyEnter);
        }
        else if (fresh & kB)
            tapKey(kKeyEscape);
        else if (list && (fresh & (kUp | kDown)))
            tapKey(fresh & kUp ? kKeyUp : kKeyDown);
        else if (fresh & (kPrevious | kNext))
        {
            input.padStep = true;
            tapKey(kKeyTab, (fresh & kPrevious) != 0);
        }
        else if (list)
            tapKey(fresh & kLeft ? kKeyBackspace : kKeyPageDown);
        else
        {
            input.padDirection = fresh & kUp ? kKeyUp : fresh & kDown ? kKeyDown : fresh & kLeft ? kKeyLeft : kKeyRight;
            window.needsRedraw = true;
        }
    }

    void feedPads(double now, bool listen, bool list)
    {
        // Never poll while the game owns the devices.
        feedPads(listen ? heldButtons(now) : 0u, now, listen, list);
    }

    namespace
    {
        std::vector<std::pair<double, std::string>> g_script;
    }

    void setTestScript(const std::string &text)
    {
        for (size_t at = 0; at < text.size();)
        {
            const size_t end = std::min(text.find(',', at), text.size());
            const std::string step = text.substr(at, end - at);
            if (const size_t sign = step.find('@'); sign != std::string::npos)
                g_script.push_back({std::atof(step.c_str() + sign + 1), step.substr(0, sign)});
            at = end + 1;
        }
    }

    bool playTestScript(double seconds)
    {
        static constexpr std::pair<const char *, unsigned> kNames[] = {{"up", kUp}, {"down", kDown}, {"left", kLeft}, {"right", kRight}, {"a", kA}, {"b", kB}, {"lb", kPrevious}, {"rb", kNext}};
        if (g_script.empty() || seconds < g_script.front().first)
            return false;
        const std::string name = g_script.front().second;
        g_script.erase(g_script.begin());
        if (name == "quit")
            window.quitRequested = true;
        for (const auto &[known, button] : kNames)
            if (name == known)
            {
                feedPads(0u, seconds, true, false);
                feedPads(button, seconds, true, false);
            }
        return name == "play";
    }

    void endPadFrame()
    {
        input.padStep = false;
        input.padDirection = 0;
        if (g_shiftSet)
            input.shift = g_shiftSet = false;
    }

#if defined(__linux__) && !defined(__ANDROID__) && !defined(SA_LAUNCHER_SDL3)
    namespace
    {
        struct Device
        {
            int number, fd;
        };
        std::vector<Device> g_devices;

        bool keyBitSet(const uint8_t *bits, int n) { return bits[n / 8] & (1u << (n % 8)); }

        void findPads()
        {
            for (int n = 0; n < 64; ++n)
            {
                bool known = false;
                for (const Device &d : g_devices)
                    known = known || d.number == n;
                if (known)
                    continue;
                const int fd = open(("/dev/input/event" + std::to_string(n)).c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
                if (fd < 0)
                    continue;
                uint8_t keys[KEY_MAX / 8 + 1] = {};
                if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && keyBitSet(keys, BTN_GAMEPAD))
                    g_devices.push_back({n, fd});
                else
                    close(fd);
            }
        }

        float axis(int fd, int code)
        {
            input_absinfo a{};
            if (ioctl(fd, EVIOCGABS(code), &a) < 0 || a.maximum <= a.minimum)
                return 0;
            return 2.0f * float(a.value - a.minimum) / float(a.maximum - a.minimum) - 1.0f;
        }
    }
#elif defined(__APPLE__) && !defined(SA_LAUNCHER_SDL3)
    unsigned gameControllerButtons(); // pad_macos.mm
#endif

    unsigned heldButtons([[maybe_unused]] double now)
    {
#if defined(SA_LAUNCHER_SDL3)
        return platform::gamepadButtons();
#elif defined(_WIN32)
        using GetState = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
        static const GetState getState = [] {
            HMODULE dll = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!dll)
                dll = LoadLibraryExW(L"xinput9_1_0.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            return dll ? reinterpret_cast<GetState>(reinterpret_cast<void *>(GetProcAddress(dll, "XInputGetState"))) : nullptr;
        }();
        static bool there[4] = {true, true, true, true};
        static double lookAt = 0;
        unsigned out = 0;
        if (!getState)
            return 0;
        const bool look = now >= lookAt; // asking an empty place is slow: now and then only
        if (look)
            lookAt = now + kLookEvery;
        for (DWORD i = 0; i < 4; ++i)
        {
            if (!there[i] && !look)
                continue;
            XINPUT_STATE s{};
            there[i] = getState(i, &s) == ERROR_SUCCESS;
            if (!there[i])
                continue;
            const WORD b = s.Gamepad.wButtons;
            const auto on = [&](WORD bit, unsigned to) { return b & bit ? to : 0u; };
            out |= on(XINPUT_GAMEPAD_DPAD_UP, kUp) | on(XINPUT_GAMEPAD_DPAD_DOWN, kDown) | on(XINPUT_GAMEPAD_DPAD_LEFT, kLeft) |
                   on(XINPUT_GAMEPAD_DPAD_RIGHT, kRight) | on(XINPUT_GAMEPAD_A, kA) | on(XINPUT_GAMEPAD_B, kB) |
                   on(XINPUT_GAMEPAD_LEFT_SHOULDER, kPrevious) | on(XINPUT_GAMEPAD_RIGHT_SHOULDER, kNext) |
                   stickButtons(float(s.Gamepad.sThumbLX) / 32768.0f, -float(s.Gamepad.sThumbLY) / 32768.0f);
        }
        return out;
#elif defined(__linux__) && !defined(__ANDROID__)
        static double lookAt = 0;
        if (now >= lookAt)
        {
            lookAt = now + kLookEvery;
            findPads();
        }
        unsigned out = 0;
        for (size_t i = 0; i < g_devices.size();)
        {
            const int fd = g_devices[i].fd;
            uint8_t keys[KEY_MAX / 8 + 1] = {};
            if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0) // unplugged
            {
                close(fd);
                g_devices.erase(g_devices.begin() + long(i));
                continue;
            }
            const auto on = [&](int code, unsigned to) { return keyBitSet(keys, code) ? to : 0u; };
            out |= on(BTN_SOUTH, kA) | on(BTN_EAST, kB) | on(BTN_TL, kPrevious) | on(BTN_TR, kNext) | on(BTN_DPAD_UP, kUp) |
                   on(BTN_DPAD_DOWN, kDown) | on(BTN_DPAD_LEFT, kLeft) | on(BTN_DPAD_RIGHT, kRight) |
                   stickButtons(axis(fd, ABS_X), axis(fd, ABS_Y)) | stickButtons(axis(fd, ABS_HAT0X), axis(fd, ABS_HAT0Y));
            ++i;
        }
        return out;
#elif defined(__APPLE__) && !defined(SA_LAUNCHER_SDL3)
        return gameControllerButtons();
#else
        return 0;
#endif
    }
}
