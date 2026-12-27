// [sa] Effects of mods (docs/MODS.md "Effects"): the job of the PC plug-in Effects Loader, done by the mod loader.
//
// On the PC an effect mod puts `models/effects/<folder>/<name>.fxs` (one FX_SYSTEM_DATA block of effects.fxp, as text) and
// the pictures it names (.png / .dds / .tga) beside it; the plug-in adds the systems to the game's effects list and the
// pictures to its effects textures. Here the mod loader serves MODELS/EFFECTS.FXP with the mod's systems put in (a system of
// a name the disc has replaces it, like the plug-in) and MODELS/EFFECTS.TXD with the pictures as console (PS2) textures, 32
// bits a pixel, at most kMaxSide pixels a side (the GS has 4 MB; the game uploads them like its own). Both files are read by
// the game at start, so a change needs a restart. SA_MODS_FX=0: .fxs files are not used (as before).
// The file format is the disc's own: the console's EFFECTS.FXP is the same text as the PC's effects.fxp (version 109).
// Header-only apart from the picture decoder (core/rw/teximage.cpp); test: tools/tests/fxmod_test.cpp (tools/fxmod_check.py).
#pragma once

#include "core/rw/teximage.h"
#include "util/bytes.h" // le32 / putLe32 / putLe64
#include "util/str.h"   // lower / trim / split

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace sa::fxmod
{
    namespace teximage = ::core::rw::teximage; // core/rw/teximage.h
    constexpr uint32_t kMaxSide = 128;   // the largest side of a texture made from a mod's picture (a 512 picture is made 128)
    constexpr size_t kMaxNameChars = 31; // RenderWare's texture name field holds 32 bytes

    struct System
    {
        std::string name; // as written after NAME: (the game finds it by this name)
        std::string text; // the block from "FX_SYSTEM_DATA:" to its end, CR LF line ends
    };

    namespace detail
    {
        using sa_util::lower, sa_util::trim, sa_util::le32, sa_util::putLe32, sa_util::putLe64;
        // the text's lines without their ends (CR LF or LF), trailing empty lines left out
        inline std::vector<std::string> lines(const std::string &text)
        {
            std::vector<std::string> out = sa_util::split(text, '\n');
            for (std::string &l : out)
                if (!l.empty() && l.back() == '\r')
                    l.pop_back();
            while (!out.empty() && out.back().empty())
                out.pop_back();
            return out;
        }
        inline uint32_t fileU32(const std::vector<uint8_t> &v, size_t at) { return at + 4 <= v.size() ? le32(v.data() + at) : 0u; }
        inline void set32(std::vector<uint8_t> &v, size_t at, uint32_t x)
        {
            for (int i = 0; i < 4; ++i)
                v[at + static_cast<size_t>(i)] = static_cast<uint8_t>(x >> (8 * i));
        }
        // a RenderWare chunk header: type, size, version
        inline void rwHeader(std::vector<uint8_t> &v, uint32_t type, uint32_t size, uint32_t version)
        {
            putLe32(v, type);
            putLe32(v, size);
            putLe32(v, version);
        }
        inline uint32_t log2of(uint32_t x)
        {
            uint32_t n = 0;
            while ((1u << n) < x)
                ++n;
            return n;
        }
    }

    // The FX_SYSTEM_DATA blocks of a text (an .fxs file holds one; effects.fxp many), CR LF line ends. Empty: none found.
    inline std::vector<System> systemsOf(const std::string &text)
    {
        std::vector<System> out;
        const std::vector<std::string> ls = detail::lines(text);
        for (size_t i = 0; i < ls.size(); ++i)
        {
            if (detail::trim(ls[i]) != "FX_SYSTEM_DATA:")
                continue;
            System s;
            size_t j = i;
            for (; j < ls.size(); ++j)
            {
                const std::string t = detail::trim(ls[j]);
                if (j > i && (t == "FX_SYSTEM_DATA:" || t == "FX_PROJECT_DATA_END:"))
                    break;
                if (s.name.empty() && t.rfind("NAME:", 0) == 0)
                    s.name = detail::trim(t.substr(5));
                s.text += ls[j] + "\r\n";
            }
            while (s.text.size() >= 4 && s.text.compare(s.text.size() - 4, 4, "\r\n\r\n") == 0)
                s.text.resize(s.text.size() - 2);
            s.text += "\r\n";
            if (!s.name.empty())
                out.push_back(std::move(s));
            i = j - 1;
        }
        return out;
    }

    // The texture names a system's parts use (TEXTURE..TEXTURE4, not NULL), lower case.
    inline std::vector<std::string> texturesOf(const System &s)
    {
        std::vector<std::string> out;
        for (const std::string &l : detail::lines(s.text))
        {
            const std::string t = detail::trim(l);
            if (t.rfind("TEXTURE", 0) != 0)
                continue;
            const size_t c = t.find(':');
            if (c == std::string::npos || c > 8)
                continue;
            const std::string v = detail::lower(detail::trim(t.substr(c + 1)));
            if (!v.empty() && v != "null" && std::find(out.begin(), out.end(), v) == out.end())
                out.push_back(v);
        }
        return out;
    }

    // `disc` (effects.fxp) with `add` put in: a system of a name the project has takes that one's place, the others go before
    // FX_PROJECT_DATA_END:. `replaced` gets the names that took a place. False: `disc` is not an effects project.
    inline bool mergeProject(const std::string &disc, const std::vector<System> &add, std::string &out, std::vector<std::string> &replaced)
    {
        const size_t end = disc.rfind("FX_PROJECT_DATA_END:");
        if (disc.rfind("FX_PROJECT_DATA:", 0) != 0 || end == std::string::npos)
            return false;
        std::vector<bool> used(add.size(), false);
        out.clear();
        out.reserve(disc.size() + add.size() * 8192);
        // walk the disc's blocks in order: [head][block]...[block][tail from END]
        size_t at = disc.find("FX_SYSTEM_DATA:");
        if (at == std::string::npos || at > end)
            at = end;
        out.append(disc, 0, at);
        while (at < end)
        {
            size_t next = disc.find("FX_SYSTEM_DATA:", at + 1);
            if (next == std::string::npos || next > end)
                next = end;
            const std::string block = disc.substr(at, next - at);
            const std::vector<System> one = systemsOf(block);
            size_t k = add.size();
            if (!one.empty())
                for (size_t i = 0; i < add.size(); ++i)
                    if (!used[i] && detail::lower(add[i].name) == detail::lower(one[0].name))
                    {
                        k = i;
                        break;
                    }
            if (k < add.size())
            {
                used[k] = true;
                replaced.push_back(add[k].name);
                out += add[k].text; // systemsOf: ends in one empty line, as the disc's blocks do
            }
            else
                out += block;
            at = next;
        }
        for (size_t i = 0; i < add.size(); ++i)
            if (!used[i])
                out += add[i].text;
        out.append(disc, end, std::string::npos);
        return true;
    }

    // The names of a console texture dictionary's textures, lower case. False: not a PS2 dictionary.
    inline bool dictionaryTextures(const std::vector<uint8_t> &txd, std::set<std::string> &names)
    {
        std::vector<teximage::Ps2Texture> t;
        if (!teximage::listPs2Txd(txd.data(), txd.size(), t))
            return false;
        for (const teximage::Ps2Texture &x : t)
            names.insert(x.name);
        return true;
    }

    struct NewTexture
    {
        std::string name; // lower case, at most kMaxNameChars
        std::string mask; // the mask name RenderWare keeps beside it (empty: none, as several of the game's own)
        uint32_t width = 0, height = 0;
        std::vector<uint32_t> rgba; // teximage::Image's words, alpha 0..255
    };

    // A picture made into a texture's size: sides a power of two, at most maxSide (larger pictures are scaled down).
    inline NewTexture fromImage(const std::string &name, const teximage::Image &img, uint32_t maxSide = kMaxSide)
    {
        NewTexture t;
        t.name = detail::lower(name).substr(0, kMaxNameChars);
        const auto side = [maxSide](uint32_t s) {
            uint32_t p = 8;
            while (p < s && p < maxSide)
                p *= 2;
            return p;
        };
        t.width = side(img.width);
        t.height = side(img.height);
        if (t.width == img.width && t.height == img.height)
            t.rgba = img.rgba;
        else
        {
            teximage::Image r;
            teximage::resample(img, t.width, t.height, r);
            t.rgba = std::move(r.rgba);
        }
        return t;
    }

    // One console TextureNative chunk (PSMCT32, no palette, no mip levels, GIF headers as the game's own effects textures have
    // them: TRXPOS / TRXREG / TRXDIR, then the IMAGE payload; alpha 0..128). `version`: the dictionary's chunk version.
    inline std::vector<uint8_t> ps2Texture(const NewTexture &t, uint32_t version)
    {
        using namespace detail;
        const uint32_t w = t.width, h = t.height, bytes = w * h * 4u;
        const uint32_t tbw = std::max(1u, w / 64u);
        // TEX0: TBP0 0, TBW, PSM 0 (PSMCT32), TW, TH, TCC 1 (alpha from the texture)
        const uint64_t tex0 = (static_cast<uint64_t>(tbw) << 14) | (static_cast<uint64_t>(log2of(w)) << 26) | (static_cast<uint64_t>(log2of(h)) << 30) |
                              (1ull << 34);
        const uint64_t miptbp = (static_cast<uint64_t>(tbw) << 14) | (static_cast<uint64_t>(tbw) << 34) | (static_cast<uint64_t>(tbw) << 54);
        const uint32_t words = bytes / 4u, gpu = std::max(2048u, (words + 2047u) / 2048u * 2048u);
        std::vector<uint8_t> px; // GIF headers + pixels
        putLe64(px, 0x1000000000000003ull); // GIF tag: 3 registers, A+D
        putLe64(px, 0x0Eull);
        putLe64(px, 0); // TRXPOS (the game sends BITBLTBUF itself at upload)
        putLe64(px, 0x51);
        putLe64(px, static_cast<uint64_t>(w) | static_cast<uint64_t>(h) << 32); // TRXREG
        putLe64(px, 0x52);
        putLe64(px, 0); // TRXDIR host -> local
        putLe64(px, 0x53);
        putLe64(px, 0x0800000000000000ull | (bytes / 16u)); // GIF tag IMAGE
        putLe64(px, 0);
        for (uint32_t c : t.rgba)
        {
            uint32_t a = (c >> 24) & 0xFFu;
            a = (a * 128u + 127u) / 255u;
            putLe32(px, ((c << 8) >> 8) | (a << 24)); // R G B kept, the alpha made 0..128
        }
        std::vector<uint8_t> hdr; // the raster's 64-byte header
        putLe32(hdr, w);
        putLe32(hdr, h);
        putLe32(hdr, 32);
        putLe32(hdr, 0x00020504u); // 8888, a texture, with GIF headers
        putLe64(hdr, tex0);
        putLe64(hdr, 0); // TEX1
        putLe64(hdr, miptbp);
        putLe64(hdr, miptbp);
        putLe32(hdr, static_cast<uint32_t>(px.size()));
        putLe32(hdr, 0); // palette bytes
        putLe32(hdr, gpu);
        putLe32(hdr, 0xFC0u); // the sky mipmap value the game's own textures carry
        auto str = [&](std::vector<uint8_t> &v, const std::string &s) {
            const uint32_t n = static_cast<uint32_t>((s.size() + 4u) / 4u * 4u);
            rwHeader(v, 2, n, version);
            for (uint32_t i = 0; i < n; ++i)
                v.push_back(i < s.size() ? static_cast<uint8_t>(s[i]) : 0);
        };
        std::vector<uint8_t> body;
        rwHeader(body, 1, 8, version);
        putLe32(body, 0x00325350u); // 'PS2\0' (dup-ok: a RenderWare platform tag, not a game address)
        putLe32(body, 0x00001102u); // linear filter, wrap U and V (as the game's effects textures)
        str(body, t.name);
        str(body, t.mask);
        rwHeader(body, 1, static_cast<uint32_t>(12 + hdr.size() + 12 + px.size()), version);
        rwHeader(body, 1, static_cast<uint32_t>(hdr.size()), version);
        body.insert(body.end(), hdr.begin(), hdr.end());
        rwHeader(body, 1, static_cast<uint32_t>(px.size()), version);
        body.insert(body.end(), px.begin(), px.end());
        rwHeader(body, 3, 16, version); // extension: the sky mipmap value
        rwHeader(body, 0x110, 4, version);
        putLe32(body, 0xFC0u);
        std::vector<uint8_t> out;
        rwHeader(out, 0x15, static_cast<uint32_t>(body.size()), version);
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }

    // `txd` (a console texture dictionary) with `add` put in before its extension; the count is raised. False + err: not one.
    inline bool addTextures(std::vector<uint8_t> &txd, const std::vector<NewTexture> &add, std::string &err)
    {
        using namespace detail;
        if (txd.size() < 40 || fileU32(txd, 0) != 0x16u || fileU32(txd, 12) != 1u || fileU32(txd, 16) != 4u)
            return err = "not a texture dictionary", false;
        const uint32_t version = fileU32(txd, 8);
        const uint32_t count = fileU32(txd, 24) & 0xFFFFu, device = fileU32(txd, 24) >> 16;
        if (device != 6u)
            return err = "not a PS2 texture dictionary", false;
        // find the dictionary's extension (the last chunk of its body)
        const size_t bodyEnd = 12u + fileU32(txd, 4);
        if (bodyEnd > txd.size())
            return err = "the dictionary is cut short", false;
        size_t at = 28, ext = bodyEnd;
        while (at + 12 <= bodyEnd)
        {
            const uint32_t type = fileU32(txd, at), size = fileU32(txd, at + 4);
            if (at + 12u + size > bodyEnd)
                return err = "a chunk runs past the dictionary", false;
            if (type == 3u)
                ext = at;
            at += 12u + size;
        }
        std::vector<uint8_t> ins;
        for (const NewTexture &t : add)
        {
            if (t.width == 0 || t.height == 0 || t.rgba.size() != size_t(t.width) * t.height)
                return err = "texture " + t.name + " has no pixels", false;
            const std::vector<uint8_t> c = ps2Texture(t, version);
            ins.insert(ins.end(), c.begin(), c.end());
        }
        if (count + add.size() > 0xFFFFu)
            return err = "too many textures", false;
        txd.insert(txd.begin() + static_cast<std::ptrdiff_t>(ext), ins.begin(), ins.end());
        set32(txd, 4, fileU32(txd, 4) + static_cast<uint32_t>(ins.size()));
        set32(txd, 24, (count + static_cast<uint32_t>(add.size())) | (device << 16));
        return true;
    }

    // [sa] An empty console texture dictionary (no textures, an empty extension) of chunk version `version`, for addTextures:
    // a script's own dictionary (models/txd/<name>.txd of a mod, served as a console file; sa_mods.cpp).
    inline std::vector<uint8_t> emptyDictionary(uint32_t version)
    {
        std::vector<uint8_t> v;
        detail::rwHeader(v, 0x16, 12 + 4 + 12, version);
        detail::rwHeader(v, 1, 4, version);
        detail::putLe32(v, 6u << 16); // 0 textures, device 6 (PS2)
        detail::rwHeader(v, 3, 0, version);
        return v;
    }

    // SA_MODS_FX (default on)
    bool effectsOn();
}
