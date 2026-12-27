// [shared] One table of 64x64 prompt pictures matched by indexed upload and
// optional palette. Use on the main thread. A title owns its match list for
// the lifetime of the table. For mod tables, supply a publisher that adapts
// these full keys to the table's namespace.
#pragma once

#include "core/input/button_art.h"
#include "core/input/prompt_art.h"
#include "runtime/gs/gs_hw.h"

#include <optional>

namespace core::prompts
{
    enum class Picture { Single, Inset, Vertical, Horizontal, Arrows };
    struct Texture
    {
        uint64_t pixels, palette;
        Picture layout;
        Button button = Button::Cross; // single and inset only
    };

    template<size_t N>
    class TexturePrompts
    {
        static_assert(N && N <= 31 && platform::KEY_COUNT <= 1024);
        const Texture (&entries)[N];
        std::array<uint64_t, N> previous{};
        bool activeTable = false;
        struct Glyph
        {
            int keys[4]{};
            uint64_t id = 0;

            void draw(const Texture &entry, Device device, uint32_t *rgba) const
            {
                const auto layout = entry.layout;
                if (layout == Picture::Single || layout == Picture::Inset)
                {
                    const auto spec = actionGlyph(entry.button, device, [](Button b) { return std::optional<Button>{b}; },
                                                  [&](Button) { return keys[0]; });
                    if (layout == Picture::Inset)
                        buttonart::render(spec, 56, 56, rgba + 4 * 64 + 2, 64);
                    else
                        buttonart::render(spec, 64, 64, rgba, 64);
                    return;
                }
                if (const char *family = artFamily(device))
                {
                    const char *pad = layout == Picture::Arrows ? "dpad" : layout == Picture::Vertical ? "dpad_ud" : "dpad_lr";
                    buttonart::render(std::string("pad:") + family + ":" + pad, 64, 64, rgba, 64);
                }
                else if (layout == Picture::Arrows)
                {
                    // Keyboard inverted T, in up/down/left/right order.
                    const auto cap = [&](int key, int x, int y) {
                        buttonart::render("keys:" + std::to_string(key), 21, 29, rgba + 64 * y + x, 64);
                    };
                    cap(keys[0], 21, 2);
                    cap(keys[2], 0, 32);
                    cap(keys[1], 21, 32);
                    cap(keys[3], 42, 32);
                }
                else
                    buttonart::render("keys:" + std::to_string(keys[0]) + "," + std::to_string(keys[1]), 64, 64, rgba, 64);
            }
        };

    public:
        explicit TexturePrompts(const Texture (&textures)[N]) : entries(textures) {}

        template<class Key, class Publish = decltype(&gsHwSetTextureReplacements)>
        void update(Device device, Key key, Publish publish = gsHwSetTextureReplacements)
        {
            if (device == Device::Touch)
            {
                if (activeTable)
                    publish(nullptr);
                activeTable = false;
                return;
            }
            std::array<Glyph, N> glyphs{};
            bool changed = !activeTable;
            for (size_t i = 0; i < N; ++i)
            {
                auto &g = glyphs[i];
                const auto &entry = entries[i];
                if (device == Device::Keyboard)
                {
                    switch (entry.layout)
                    {
                    case Picture::Arrows:
                        g.keys[2] = key(Button::Left);
                        g.keys[3] = key(Button::Right);
                        [[fallthrough]];
                    case Picture::Vertical:
                        g.keys[0] = key(Button::Up);
                        g.keys[1] = key(Button::Down);
                        break;
                    case Picture::Horizontal:
                        g.keys[0] = key(Button::Left);
                        g.keys[1] = key(Button::Right);
                        break;
                    default: g.keys[0] = key(entry.button); break;
                    }
                }
                // GS fit prefix | four 10-bit keys | 3 device bits | 5 slot bits.
                g.id = (0xF2F5ull << 48) | (uint64_t(device) << 5) | (i + 1);
                for (unsigned k = 0; k < 4; ++k)
                    g.id |= uint64_t(g.keys[k]) << (8 + 10 * k);
                changed |= g.id != previous[i];
            }
            if (!changed)
                return;
            auto table = std::make_shared<GSHwTexReplaceTable>();
            for (size_t i = 0; i < N; ++i)
            {
                const auto &entry = entries[i];
                const auto &g = glyphs[i];
                previous[i] = g.id;
                auto rgba = std::make_shared<std::vector<uint32_t>>(64 * 64);
                g.draw(entry, device, rgba->data());
                for (auto &pixel : *rgba)
                    pixel = (pixel & 0x00ffffffu) | (((pixel >> 24) * 128u + 127u) / 255u << 24);
                gsHwRegisterHostTexture(g.id, 64, 64, rgba);
                auto &group = table->byUpload[entry.pixels];
                const GSHwTexReplacement picture{uint32_t(i + 1), g.id, g.id, entry.palette};
                // Exact palette matches take priority over a wildcard.
                if (entry.palette)
                    group.insert(group.begin(), picture);
                else
                    group.push_back(picture);
            }
            publish(table);
            activeTable = true;
        }
    };
}
