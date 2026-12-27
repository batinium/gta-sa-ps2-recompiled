// [shared] Map a game's action or font token to a pad button, then resolve the
// current glyph at draw time. Keep token decoding and text layout in the game.
#pragma once

#include "core/input/pad_chord_core.h"
#include "core/input/pad_lock.h"
#include "core/input/prompt_device.h"
#include "platform/platform.h"

#include <array>
#include <iterator>
#include <cstdint>
#include <string>

namespace core::prompts
{
    namespace detail
    {
        struct Control
        {
            uint16_t mask;
            const char *art;
        };
        // In Button order. Names are button_art.h positions, not printed legends.
        inline constexpr Control controls[] = {
            {padlock::kCross, "south"}, {padlock::kCircle, "east"}, {padlock::kSquare, "west"}, {padlock::kTri, "north"},
            {padlock::kUp, "dpad_u"}, {padlock::kDown, "dpad_d"}, {padlock::kLeft, "dpad_l"}, {padlock::kRight, "dpad_r"},
            {padlock::kL1, "lb"}, {padlock::kL2, "lt"}, {padchord::kL3, "ls"},
            {padlock::kR1, "rb"}, {padlock::kR2, "rt"}, {padchord::kR3, "rs"},
            {padlock::kStart, "start"}, {padlock::kSelect, "back"}};
        static_assert(std::size(controls) == static_cast<unsigned>(Button::Select) + 1);

        inline const Control *buttonControl(Button button)
        {
            const auto i = static_cast<unsigned>(button);
            return i < std::size(controls) ? &controls[i] : nullptr;
        }
    }

    template<class Bindings>
    int boundKey(Button button, const Bindings &bindings)
    {
        if (const auto *c = detail::buttonControl(button))
            for (const auto &binding : bindings)
                if (binding.mask == c->mask)
                    return binding.current.load();
        return 0;
    }

    template<class Bindings>
    std::string boundKeyName(Button button, const Bindings &bindings)
    {
        const int key = boundKey(button, bindings);
        return key ? platform::keyName(key) : std::string{};
    }

    inline const char *artFamily(Device device)
    {
        switch (device)
        {
        case Device::Xbox: return "xbox";
        case Device::Nintendo: return "nintendo";
        case Device::PlayStation: return "ps";
        default: return nullptr;
        }
    }

    // A title's resolver returns std::optional<Button> for a token in the
    // current context. Empty spec keeps the original glyph and its advance.
    template<class Token, class Resolve, class Key>
    std::string actionGlyph(const Token &token, Device device, Resolve resolve, Key key, bool small = false)
    {
        const auto button = resolve(token);
        const auto *c = button ? detail::buttonControl(*button) : nullptr;
        if (!c)
            return {};
        if (device == Device::Keyboard)
            return "keys:" + std::to_string(key(*button));
        const auto *family = artFamily(device);
        return family ? std::string(small ? "small:" : "pad:") + family + ":" + c->art : std::string{};
    }
}
