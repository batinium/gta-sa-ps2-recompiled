// [sa] See sa_padicons.h.
#include "game/sa_padicons.h"

#include "core/input/button_art.h"
#include "core/input/prompt_device.h"
#include "core/mods/texture_swap.h" // setOwn
#include "core/rw/teximage.h"
#include "core/rw/texture_host.h" // toPs2
#include "game/sa_mods.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_disc_image.h"
#include "util/env.h"
#include "util/str.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <memory>
#include <vector>

namespace gtasa::padicons
{
    using core::prompts::Device;
    namespace teximage = core::rw::teximage;

    namespace
    {
        // The rectangle the game draws a button in, units of its 640 x 448 screen on a 4:3 picture: a unit is 14 / 15 as wide as high
        constexpr float kUnitAspect = (4.0f / 640.0f) / (3.0f / 448.0f);
        struct Picture
        {
            const char *texture; // in ps2btns.txd
            const char *button;  // button_art.h, by its place on the pad
            float width, height;
        };
        constexpr Picture kPictures[] = {
            {"cross", "south", 17, 19}, {"circle", "east", 17, 19}, {"square", "west", 17, 19}, {"triangle", "north", 17, 19},
            {"up", "dpad_u", 17, 19},   {"down", "dpad_d", 17, 19}, {"left", "dpad_l", 17, 19}, {"right", "dpad_r", 17, 19},
            {"l1", "lb", 34, 19},       {"l2", "lt", 34, 19},       {"l3", "ls", 22, 22},       {"r1", "rb", 34, 19},
            {"r2", "rt", 34, 19},       {"r3", "rs", 22, 22},
        };
        constexpr size_t kCount = std::size(kPictures);
        constexpr uint32_t kHigh = 128;                     // our pictures: a line of text is about 92 pixels high at 4K
        constexpr uint64_t kOurs = 1ull << 39;              // apart from the keys sa_texmod.cpp counts from 1
        constexpr uint32_t kFirstId = 0xFFFF0000u;          // and from its numbers

        struct Upload // what the renderer knows a texture by: the pixels' and the palette's content, both kinds (gsHwUploadHashes)
        {
            uint64_t pixels[2] = {}, palette[2] = {};
            uint32_t width = 0, height = 0;
        };
        std::array<Upload, kCount> g_uploads;
        bool g_ready = false;
        std::atomic<bool> g_on{false};
        std::atomic<int> g_shown{-1}; // a pad's Device, -1: the disc's pictures
        std::shared_ptr<const GSHwTexReplaceTable> g_tables[3];

        int makerIndex(Device d) { return d == Device::PlayStation ? 0 : d == Device::Xbox ? 1 : d == Device::Nintendo ? 2 : -1; }

        bool findButtonTextures()
        {
            // the disc's own, not a mod's dictionary in its place: that one's pictures stay
            std::vector<uint8_t> bytes;
            if (const mods::ModDisc *disc = mods::current())
            {
                for (const std::string &path : disc->discLooseFiles(".txd"))
                    if (sa_util::endsWith(sa_util::lower(path), "/ps2btns.txd") && disc->discLooseFile(path, bytes))
                        break;
            }
            else if (IPS2DiscImage *image = ps2_disc::image()) // without mods there is only the disc
            {
                uint32_t lsn = 0, size = 0;
                bool folder = false;
                if (image->findFile("MODELS/PS2BTNS.TXD", lsn, size, folder) && !folder)
                {
                    bytes.resize(size);
                    if (!image->readBytes(uint64_t(lsn) * 2048u, size, bytes.data()))
                        return false;
                }
            }
            std::vector<teximage::Ps2Texture> list;
            if (!teximage::listPs2Txd(bytes.data(), bytes.size(), list))
                return false;
            for (size_t i = 0; i < kCount; ++i)
            {
                const auto t = std::find_if(list.begin(), list.end(), [&](const auto &e) { return e.name == kPictures[i].texture; });
                if (t == list.end() || !t->pixelBytes || !t->clutBytes)
                    return false;
                Upload &u = g_uploads[i];
                gsHwUploadHashes(bytes.data() + t->pixelOffset, static_cast<uint32_t>(t->pixelBytes), u.pixels[0], u.pixels[1]);
                gsHwUploadHashes(bytes.data() + t->clutOffset, static_cast<uint32_t>(t->clutBytes), u.palette[0], u.palette[1]);
                u.width = t->width, u.height = t->height;
            }
            return true;
        }

        // the button as large as its rectangle lets it be, in the middle, not stretched
        teximage::Image draw(const Picture &p, const char *family)
        {
            const std::string spec = std::string("small:") + family + ":" + p.button;
            teximage::Image out;
            const float shape = p.width * kUnitAspect / p.height, natural = core::buttonart::width(spec);
            out.height = kHigh, out.width = static_cast<uint32_t>(std::lround(kHigh * shape));
            out.hasAlpha = true;
            out.rgba.assign(size_t(out.width) * out.height, 0u);
            const int h = std::min<int>(kHigh, static_cast<int>(static_cast<float>(out.width) / natural));
            const int w = std::min<int>(static_cast<int>(out.width), static_cast<int>(std::lround(h * natural)));
            core::buttonart::render(spec, w, h, out.rgba.data() + (kHigh - h) / 2 * out.width + (out.width - w) / 2, static_cast<int>(out.width));
            return out;
        }

        std::shared_ptr<const GSHwTexReplaceTable> tableFor(int family)
        {
            static constexpr const char *kFamilies[] = {"ps", "xbox", "nintendo"};
            auto table = std::make_shared<GSHwTexReplaceTable>();
            for (size_t i = 0; i < kCount; ++i)
            {
                const uint64_t serial = kOurs | (uint64_t(family) * kCount + i);
                GSHwTexReplacement r;
                r.id = kFirstId + static_cast<uint32_t>(family * kCount + i);
                r.fullKey = (0xF2F4ull << 48) | serial, r.fitKey = (0xF2F5ull << 48) | serial;
                const teximage::Image whole = draw(kPictures[i], kFamilies[family]);
                teximage::Image fit; // for a draw that counts in the texels of the game's own
                teximage::resample(whole, g_uploads[i].width, g_uploads[i].height, fit);
                gsHwRegisterHostTexture(r.fitKey, fit.width, fit.height, teximage::toPs2(fit.rgba));
                const auto pixels = teximage::toPs2(whole.rgba);
                const auto smaller = std::make_shared<std::vector<uint32_t>>();
                gsHwBuildMipChain(*pixels, whole.width, whole.height, *smaller);
                gsHwRegisterHostTextureMips(r.fullKey, whole.width, whole.height, pixels, smaller);
                for (int kind = 0; kind < 2; ++kind)
                {
                    r.clutHash = g_uploads[i].palette[kind];
                    table->byUpload[g_uploads[i].pixels[kind]].push_back(r);
                }
            }
            return table;
        }
    }

    bool iconsShown() { return g_shown.load(std::memory_order_relaxed) >= 0; }
    void setIcons(bool on) { g_on = on && g_ready; }

    std::string iconState()
    {
        const int now = g_shown.load();
        return !g_ready ? "none" : !g_on ? "off" : now < 0 ? "disc" : core::prompts::deviceName(static_cast<Device>(now));
    }

    std::string drawnPictures()
    {
        uint64_t total = 0;
        std::string out;
        for (const auto &[id, n] : gsHwTextureReplaceHits(false, total))
            if (id >= kFirstId && id < kFirstId + 3 * kCount)
                out += std::string(" ") + kPictures[(id - kFirstId) % kCount].texture + ":" + std::to_string(n);
        return out;
    }

    void frame()
    {
        if (!g_ready)
            return;
        const Device d = core::prompts::active();
        const int family = !g_on.load(std::memory_order_relaxed) || core::prompts::originalIcons() ? -1 : makerIndex(d), want = family < 0 ? -1 : static_cast<int>(d);
        if (want == g_shown.load(std::memory_order_relaxed))
            return;
        if (family >= 0 && !g_tables[family])
            g_tables[family] = tableFor(family);
        core::texswap::setOwn(family < 0 ? nullptr : g_tables[family], true);
        g_shown = want;
    }

    void install()
    {
        // another renderer, or this one without the uploads' content as its keys, cannot tell the textures
        if (!sa_env::defaultOn("SA_PAD_ICONS") || sa_env::off("PS2X_HW_BLOCK_KEYS") || sa_env::off("SA_BLOCK_KEYS") || sa_env::strOr("PS2X_GS", "hw") != "hw")
            return;
        g_ready = findButtonTextures();
        g_on = g_ready;
        if (!g_ready)
            std::fprintf(stderr, "[sa-padicons] ps2btns.txd cannot be read: the game's own button pictures, an Xbox or Nintendo pad's buttons in words\n");
    }
}
