// [sa] Texture files for texture mods: see sa_teximage.h.
#include "game/sa_teximage.h"

#include "game/sa_rwpc.h"
#include "platform/platform.h"
#include "util/bytes.h" // be32 / le32 / le16
#include "util/png.h"   // pngUnfilterRow

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace sa::teximage
{
    namespace
    {
        constexpr uint32_t kMaxSide = 8192;

        using sa_util::be32; // byte-buffer integers: util/bytes.h
        using sa_util::le16;
        using sa_util::le32;
        uint32_t pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return (r & 0xFFu) | ((g & 0xFFu) << 8) | ((b & 0xFFu) << 16) | ((a & 0xFFu) << 24); }

        std::string lowerExt(const std::string &name)
        {
            const size_t dot = name.find_last_of('.');
            std::string e = dot == std::string::npos ? "" : name.substr(dot);
            for (char &c : e)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return e;
        }

        void finish(Image &out)
        {
            out.hasAlpha = false;
            for (uint32_t v : out.rgba)
                if ((v >> 24) != 0xFFu)
                {
                    out.hasAlpha = true;
                    break;
                }
        }

        bool isPng(const uint8_t *d, size_t n)
        {
            static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
            return n >= 33 && std::memcmp(d, sig, 8) == 0;
        }
        bool isDds(const uint8_t *d, size_t n) { return n >= 128 && std::memcmp(d, "DDS ", 4) == 0 && le32(d + 4) == 124u; }

        // ---- PNG ----
        bool decodePng(const uint8_t *f, size_t n, Image &out, std::string &err, bool headerOnly)
        {
            uint32_t w = 0, h = 0;
            int depth = 0, ctype = 0, interlace = 0;
            std::vector<uint8_t> idat, plte, trns;
            size_t o = 8;
            while (o + 12 <= n)
            {
                const uint32_t len = be32(f + o);
                if (o + 12ull + len > n)
                    break;
                const uint8_t *d = f + o + 8;
                const char *type = reinterpret_cast<const char *>(f + o + 4);
                if (std::memcmp(type, "IHDR", 4) == 0 && len >= 13)
                {
                    w = be32(d), h = be32(d + 4);
                    depth = d[8], ctype = d[9], interlace = d[12];
                    if (headerOnly)
                        break;
                }
                else if (std::memcmp(type, "PLTE", 4) == 0)
                    plte.assign(d, d + len);
                else if (std::memcmp(type, "tRNS", 4) == 0)
                    trns.assign(d, d + len);
                else if (std::memcmp(type, "IDAT", 4) == 0)
                    idat.insert(idat.end(), d, d + len);
                else if (std::memcmp(type, "IEND", 4) == 0)
                    break;
                o += 12ull + len;
            }
            if (!w || !h || w > kMaxSide || h > kMaxSide)
                return err = "PNG: bad or huge size", false;
            const int channels = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
            const bool depthOk = depth == 8 || depth == 16 || ((ctype == 0 || ctype == 3) && (depth == 1 || depth == 2 || depth == 4));
            if (!channels || !depthOk || (ctype == 3 && depth == 16))
                return err = "PNG: unsupported colour type / bit depth", false;
            if (interlace)
                return err = "PNG: interlaced images are not supported (save it without interlacing)", false;
            out.width = w, out.height = h;
            if (headerOnly)
                return true;
            if (ctype == 3 && plte.empty())
                return err = "PNG: palette image without a palette", false;
            const size_t bitsPerPixel = size_t(channels) * depth;
            const size_t stride = (size_t(w) * bitsPerPixel + 7) / 8;
            const size_t bpp = std::max<size_t>(1, bitsPerPixel / 8); // the filters' byte distance
            std::vector<uint8_t> raw;
            if (!platform::inflate(idat.data(), idat.size(), false, (stride + 1) * h + 16, raw) || raw.size() < (stride + 1) * h)
                return err = "PNG: damaged image data", false;
            std::vector<uint8_t> img(stride * h);
            for (uint32_t y = 0; y < h; ++y)
            {
                const uint8_t ft = raw[y * (stride + 1)];
                const uint8_t *src = &raw[y * (stride + 1) + 1];
                uint8_t *dst = &img[y * stride];
                const uint8_t *up = y ? &img[(y - 1) * stride] : nullptr;
                sa_util::pngUnfilterRow(ft, src, dst, up, stride, bpp); // util/png.h
            }
            out.rgba.assign(size_t(w) * h, 0);
            const int bps = depth >= 8 ? depth / 8 : 0;
            const uint32_t maxv = (1u << std::min(depth, 8)) - 1u;
            // tRNS of grey / RGB: one transparent colour (8-bit images)
            const bool keyGrey = ctype == 0 && trns.size() >= 2, keyRgb = ctype == 2 && trns.size() >= 6;
            for (uint32_t y = 0; y < h; ++y)
            {
                const uint8_t *row = &img[y * stride];
                for (uint32_t x = 0; x < w; ++x)
                {
                    uint32_t px[4] = {0, 0, 0, 255};
                    if (depth < 8)
                    {
                        const size_t bit = size_t(x) * depth;
                        const uint32_t s = (row[bit / 8] >> (8 - depth - (bit % 8))) & maxv;
                        if (ctype == 0)
                            px[0] = px[1] = px[2] = s * 255u / maxv;
                        else
                        {
                            if (s * 3 + 2 < plte.size())
                                px[0] = plte[s * 3], px[1] = plte[s * 3 + 1], px[2] = plte[s * 3 + 2];
                            if (s < trns.size())
                                px[3] = trns[s];
                        }
                        if (keyGrey && s == (uint32_t(trns[0] << 8 | trns[1]) & maxv))
                            px[3] = 0;
                    }
                    else
                    {
                        const uint8_t *p = row + size_t(x) * channels * bps;
                        if (ctype == 0)
                        {
                            px[0] = px[1] = px[2] = p[0];
                            if (keyGrey && bps == 1 && p[0] == trns[1])
                                px[3] = 0;
                        }
                        else if (ctype == 2)
                        {
                            px[0] = p[0], px[1] = p[bps], px[2] = p[2 * bps];
                            if (keyRgb && bps == 1 && p[0] == trns[1] && p[1] == trns[3] && p[2] == trns[5])
                                px[3] = 0;
                        }
                        else if (ctype == 3)
                        {
                            const size_t i = p[0];
                            if (i * 3 + 2 < plte.size())
                                px[0] = plte[i * 3], px[1] = plte[i * 3 + 1], px[2] = plte[i * 3 + 2];
                            if (i < trns.size())
                                px[3] = trns[i];
                        }
                        else if (ctype == 4)
                            px[0] = px[1] = px[2] = p[0], px[3] = p[bps];
                        else
                            px[0] = p[0], px[1] = p[bps], px[2] = p[2 * bps], px[3] = p[3 * bps];
                    }
                    out.rgba[size_t(y) * w + x] = pack(px[0], px[1], px[2], px[3]);
                }
            }
            return true;
        }

        // ---- TGA ----
        bool decodeTga(const uint8_t *f, size_t n, Image &out, std::string &err, bool headerOnly)
        {
            if (n < 18)
                return err = "TGA: too short", false;
            const uint8_t idLen = f[0], cmapType = f[1], type = f[2];
            const uint16_t cmapFirst = le16(f + 3), cmapLen = le16(f + 5);
            const uint8_t cmapBits = f[7];
            const uint16_t w = le16(f + 12), h = le16(f + 14);
            const uint8_t bits = f[16], desc = f[17];
            const int base = type & ~8;
            if ((base != 1 && base != 2 && base != 3) || type > 11 || (base == 1 && cmapType != 1))
                return err = "TGA: not a true colour, grey or colour-mapped image", false;
            if (!w || !h || w > kMaxSide || h > kMaxSide)
                return err = "TGA: bad or huge size", false;
            const bool bitsOk = base == 2 ? (bits == 15 || bits == 16 || bits == 24 || bits == 32)
                              : base == 3 ? (bits == 8 || bits == 16)
                                          : (bits == 8 || bits == 16);
            if (!bitsOk)
                return err = "TGA: unsupported bits per pixel", false;
            out.width = w, out.height = h;
            if (headerOnly)
                return true;
            size_t o = 18u + idLen;
            auto readColour = [](const uint8_t *p, int b) -> uint32_t {
                if (b == 32)
                    return pack(p[2], p[1], p[0], p[3]);
                if (b == 24)
                    return pack(p[2], p[1], p[0], 255);
                const uint16_t v = le16(p); // 1555
                const uint32_t r = (v >> 10) & 31u, g = (v >> 5) & 31u, bl = v & 31u;
                return pack(r * 255u / 31u, g * 255u / 31u, bl * 255u / 31u, b == 16 && !(v & 0x8000u) ? 255 : 255);
            };
            std::vector<uint32_t> cmap;
            if (cmapType == 1)
            {
                const int eb = (cmapBits + 7) / 8;
                if (o + size_t(cmapLen) * eb > n)
                    return err = "TGA: truncated colour map", false;
                for (uint32_t i = 0; i < cmapLen; ++i)
                    cmap.push_back(readColour(f + o + size_t(i) * eb, cmapBits == 15 ? 16 : cmapBits));
                o += size_t(cmapLen) * eb;
            }
            const int pb = (bits + 7) / 8;
            auto pixel = [&](const uint8_t *p) -> uint32_t {
                if (base == 2)
                    return readColour(p, bits == 15 ? 16 : bits);
                if (base == 3)
                    return pack(p[0], p[0], p[0], bits == 16 ? p[1] : 255);
                const uint32_t i = (bits == 16 ? le16(p) : p[0]) - cmapFirst;
                return i < cmap.size() ? cmap[i] : 0xFF000000u;
            };
            std::vector<uint32_t> px(size_t(w) * h);
            size_t at = 0;
            const size_t total = px.size();
            if (type & 8) // RLE
            {
                while (at < total)
                {
                    if (o >= n)
                        return err = "TGA: truncated RLE data", false;
                    const uint8_t c = f[o++];
                    const size_t count = (c & 0x7Fu) + 1u;
                    if (c & 0x80u)
                    {
                        if (o + pb > n)
                            return err = "TGA: truncated RLE data", false;
                        const uint32_t v = pixel(f + o);
                        o += pb;
                        for (size_t k = 0; k < count && at < total; ++k)
                            px[at++] = v;
                    }
                    else
                    {
                        if (o + count * pb > n)
                            return err = "TGA: truncated RLE data", false;
                        for (size_t k = 0; k < count && at < total; ++k, o += pb)
                            px[at++] = pixel(f + o);
                    }
                }
            }
            else
            {
                if (o + total * pb > n)
                    return err = "TGA: truncated image data", false;
                for (; at < total; ++at, o += pb)
                    px[at] = pixel(f + o);
            }
            // a 32-bit image whose alpha is 0 everywhere has no alpha (attribute bits not used): opaque
            if (bits == 32)
            {
                bool any = false;
                for (uint32_t v : px)
                    if (v >> 24)
                    {
                        any = true;
                        break;
                    }
                if (!any)
                    for (uint32_t &v : px)
                        v |= 0xFF000000u;
            }
            out.rgba.resize(total);
            const bool topDown = (desc & 0x20u) != 0, rightToLeft = (desc & 0x10u) != 0;
            for (uint32_t y = 0; y < h; ++y)
            {
                const uint32_t sy = topDown ? y : h - 1u - y;
                for (uint32_t x = 0; x < w; ++x)
                    out.rgba[size_t(y) * w + x] = px[size_t(sy) * w + (rightToLeft ? w - 1u - x : x)];
            }
            return true;
        }

        // ---- DDS ----
        int maskShift(uint32_t m)
        {
            int s = 0;
            while (m && !(m & 1u))
                m >>= 1, ++s;
            return s;
        }
        int maskBits(uint32_t m)
        {
            int b = 0;
            for (; m; m &= m - 1u)
                ++b;
            return b;
        }
        uint32_t maskChannel(uint32_t v, uint32_t m, uint32_t def)
        {
            if (!m)
                return def;
            const uint32_t x = (v & m) >> maskShift(m);
            const int b = maskBits(m);
            const uint32_t maxv = b >= 32 ? 0xFFFFFFFFu : (1u << b) - 1u;
            return maxv ? static_cast<uint32_t>((uint64_t(x) * 255u + maxv / 2) / maxv) : def;
        }

        bool decodeDds(const uint8_t *f, size_t n, Image &out, std::string &err, bool headerOnly)
        {
            const uint32_t h = le32(f + 12), w = le32(f + 16);
            const uint32_t pfFlags = le32(f + 80), fourcc = le32(f + 84), rgbBits = le32(f + 88);
            const uint32_t rm = le32(f + 92), gm = le32(f + 96), bm = le32(f + 100), am = le32(f + 104);
            if (!w || !h || w > kMaxSide || h > kMaxSide)
                return err = "DDS: bad or huge size", false;
            size_t o = 128;
            int dxt = 0;
            bool masked = false, swapRb = false;
            if (pfFlags & 0x4u) // FOURCC
            {
                if (fourcc == 0x31545844u) // DXT1
                    dxt = 1;
                else if (fourcc == 0x32545844u || fourcc == 0x33545844u) // DXT2 / DXT3
                    dxt = 3;
                else if (fourcc == 0x34545844u || fourcc == 0x35545844u) // DXT4 / DXT5
                    dxt = 5;
                else if (fourcc == 0x30315844u) // DX10
                {
                    if (n < 148)
                        return err = "DDS: truncated DX10 header", false;
                    const uint32_t dxgi = le32(f + 128);
                    o = 148;
                    if (dxgi == 71 || dxgi == 72)
                        dxt = 1;
                    else if (dxgi == 74 || dxgi == 75)
                        dxt = 3;
                    else if (dxgi == 77 || dxgi == 78)
                        dxt = 5;
                    else if (dxgi == 28 || dxgi == 29)
                        masked = true; // R8G8B8A8: handled below as masks
                    else if (dxgi == 87 || dxgi == 91 || dxgi == 88 || dxgi == 93)
                        masked = true, swapRb = true;
                    else
                        return err = "DDS: unsupported DXGI format " + std::to_string(dxgi), false;
                }
                else
                    return err = "DDS: unsupported compression", false;
            }
            else if ((pfFlags & 0x40u) && (rgbBits == 32 || rgbBits == 24 || rgbBits == 16))
                masked = true;
            else if ((pfFlags & 0x20000u) && (rgbBits == 8 || rgbBits == 16))
                masked = true; // luminance (+ alpha)
            else
                return err = "DDS: unsupported pixel format", false;
            out.width = w, out.height = h;
            if (headerOnly)
                return true;
            if (dxt)
            {
                const size_t bytes = size_t((w + 3) / 4) * ((h + 3) / 4) * (dxt == 1 ? 8u : 16u);
                if (o + bytes > n)
                    return err = "DDS: truncated image data", false;
                sa::rwpc::decodeDxt(f + o, bytes, w, h, dxt, out.rgba);
                if (out.rgba.size() != size_t(w) * h)
                    return err = "DDS: block decode failed", false;
                return true;
            }
            uint32_t bits = rgbBits, r = rm, g = gm, b = bm, a = (pfFlags & 0x1u) ? am : 0u;
            if (o == 148) // DX10 8888
            {
                bits = 32;
                r = swapRb ? 0x00FF0000u : 0x000000FFu, g = 0x0000FF00u, b = swapRb ? 0x000000FFu : 0x00FF0000u;
                a = (le32(f + 128) == 88 || le32(f + 128) == 93) ? 0u : 0xFF000000u;
            }
            const bool lum = (pfFlags & 0x20000u) != 0;
            const size_t pb = bits / 8;
            if (o + size_t(w) * h * pb > n)
                return err = "DDS: truncated image data", false;
            out.rgba.resize(size_t(w) * h);
            for (size_t i = 0; i < out.rgba.size(); ++i)
            {
                const uint8_t *p = f + o + i * pb;
                const uint32_t v = pb == 4 ? le32(p) : pb == 3 ? (p[0] | (p[1] << 8) | (p[2] << 16)) : pb == 2 ? le16(p) : p[0];
                if (lum)
                {
                    const uint32_t l = maskChannel(v, r ? r : 0xFFu, 0);
                    out.rgba[i] = pack(l, l, l, maskChannel(v, a, 255));
                }
                else
                    out.rgba[i] = pack(maskChannel(v, r, 0), maskChannel(v, g, 0), maskChannel(v, b, 0), maskChannel(v, a, 255));
            }
            (void)masked;
            return true;
        }

        bool decodeAny(const uint8_t *data, size_t size, const std::string &nameHint, Image &out, std::string &err, bool headerOnly,
                       std::string *format)
        {
            if (!data || !size)
                return err = "empty file", false;
            bool ok;
            if (isPng(data, size))
            {
                if (format)
                    *format = "PNG";
                ok = decodePng(data, size, out, err, headerOnly);
            }
            else if (isDds(data, size))
            {
                if (format)
                    *format = "DDS";
                ok = decodeDds(data, size, out, err, headerOnly);
            }
            else if (lowerExt(nameHint) == ".tga")
            {
                if (format)
                    *format = "TGA";
                ok = decodeTga(data, size, out, err, headerOnly);
            }
            else
                return err = "not a PNG, DDS or TGA image", false;
            if (ok && !headerOnly)
                finish(out);
            return ok;
        }
    }

    bool decode(const uint8_t *data, size_t size, const std::string &nameHint, Image &out, std::string &err)
    {
        out = Image{};
        return decodeAny(data, size, nameHint, out, err, false, nullptr);
    }

    bool probe(const uint8_t *data, size_t size, const std::string &nameHint, uint32_t &width, uint32_t &height, std::string &format,
               std::string &err)
    {
        Image im;
        if (!decodeAny(data, size, nameHint, im, err, true, &format))
            return false;
        width = im.width, height = im.height;
        return true;
    }

    void resample(const Image &in, uint32_t width, uint32_t height, Image &out)
    {
        out.width = width, out.height = height;
        out.rgba.assign(size_t(width) * height, 0);
        out.hasAlpha = in.hasAlpha;
        if (!in.width || !in.height || !width || !height)
            return;
        if (width == in.width && height == in.height)
        {
            out.rgba = in.rgba;
            return;
        }
        if (width <= in.width && height <= in.height) // area average
        {
            for (uint32_t y = 0; y < height; ++y)
            {
                const uint32_t y0 = uint32_t(uint64_t(y) * in.height / height);
                const uint32_t y1 = std::max(y0 + 1u, uint32_t(uint64_t(y + 1) * in.height / height));
                for (uint32_t x = 0; x < width; ++x)
                {
                    const uint32_t x0 = uint32_t(uint64_t(x) * in.width / width);
                    const uint32_t x1 = std::max(x0 + 1u, uint32_t(uint64_t(x + 1) * in.width / width));
                    uint64_t acc[4] = {0, 0, 0, 0};
                    for (uint32_t sy = y0; sy < y1; ++sy)
                        for (uint32_t sx = x0; sx < x1; ++sx)
                        {
                            const uint32_t v = in.rgba[size_t(sy) * in.width + sx];
                            for (int k = 0; k < 4; ++k)
                                acc[k] += (v >> (8 * k)) & 0xFFu;
                        }
                    const uint64_t cnt = uint64_t(y1 - y0) * (x1 - x0);
                    out.rgba[size_t(y) * width + x] = pack(uint32_t(acc[0] / cnt), uint32_t(acc[1] / cnt), uint32_t(acc[2] / cnt), uint32_t(acc[3] / cnt));
                }
            }
            return;
        }
        for (uint32_t y = 0; y < height; ++y) // bilinear (texel centres)
        {
            const float fy = std::clamp((y + 0.5f) * in.height / height - 0.5f, 0.0f, float(in.height - 1));
            const uint32_t y0 = uint32_t(fy), y1 = std::min(y0 + 1u, in.height - 1u);
            const float ty = fy - y0;
            for (uint32_t x = 0; x < width; ++x)
            {
                const float fx = std::clamp((x + 0.5f) * in.width / width - 0.5f, 0.0f, float(in.width - 1));
                const uint32_t x0 = uint32_t(fx), x1 = std::min(x0 + 1u, in.width - 1u);
                const float tx = fx - x0;
                const uint32_t a = in.rgba[size_t(y0) * in.width + x0], b = in.rgba[size_t(y0) * in.width + x1];
                const uint32_t c = in.rgba[size_t(y1) * in.width + x0], d = in.rgba[size_t(y1) * in.width + x1];
                uint32_t r[4];
                for (int k = 0; k < 4; ++k)
                {
                    const float top = ((a >> (8 * k)) & 0xFFu) * (1 - tx) + ((b >> (8 * k)) & 0xFFu) * tx;
                    const float bot = ((c >> (8 * k)) & 0xFFu) * (1 - tx) + ((d >> (8 * k)) & 0xFFu) * tx;
                    r[k] = uint32_t(std::lround(top * (1 - ty) + bot * ty));
                }
                out.rgba[size_t(y) * width + x] = pack(r[0], r[1], r[2], r[3]);
            }
        }
    }

    // ---- PS2 texture dictionary ----
    namespace
    {
        struct Chunk
        {
            uint32_t type, size;
            size_t body; // offset of the body
        };
        bool chunkAt(const uint8_t *d, size_t n, size_t o, size_t end, Chunk &c)
        {
            if (o + 12 > end || end > n)
                return false;
            c.type = le32(d + o), c.size = le32(d + o + 4), c.body = o + 12;
            return c.body + c.size <= end;
        }

        // The first IMAGE payload of a GIF packet run (A+D register tags, then IMAGE), and how many there are.
        bool firstImage(const uint8_t *d, size_t begin, size_t end, size_t &off, size_t &bytes, uint32_t &images)
        {
            images = 0;
            off = bytes = 0;
            size_t o = begin;
            while (o + 16 <= end)
            {
                uint64_t lo;
                std::memcpy(&lo, d + o, 8);
                const uint32_t nloop = lo & 0x7FFFu, flg = (lo >> 58) & 3u;
                uint32_t nreg = (lo >> 60) & 0xFu;
                if (!nreg)
                    nreg = 16;
                o += 16;
                if (flg == 0) // PACKED (A+D): BITBLTBUF / TRXPOS / TRXREG / TRXDIR
                    o += size_t(nloop) * nreg * 16u;
                else if (flg == 2) // IMAGE
                {
                    const size_t b = size_t(nloop) * 16u;
                    if (o + b > end)
                        return images != 0;
                    if (!images)
                        off = o, bytes = b;
                    ++images;
                    o += b;
                }
                else
                    break;
            }
            return images != 0;
        }
    }

    bool listPs2Txd(const uint8_t *d, size_t n, std::vector<Ps2Texture> &out)
    {
        Chunk dict;
        if (!d || !chunkAt(d, n, 0, n, dict) || dict.type != 0x16u)
            return false;
        bool ps2 = false;
        size_t o = dict.body;
        const size_t dictEnd = dict.body + dict.size;
        Chunk c;
        while (chunkAt(d, n, o, dictEnd, c))
        {
            o = c.body + c.size;
            if (c.type != 0x15u) // TextureNative
                continue;
            Ps2Texture t;
            std::vector<std::string> names;
            size_t q = c.body;
            const size_t end = c.body + c.size;
            Chunk k;
            bool header = false, gotRaster = false;
            while (chunkAt(d, n, q, end, k))
            {
                q = k.body + k.size;
                if (k.type == 0x1u && !header) // platform + filter
                {
                    header = true;
                    if (k.size < 4 || le32(d + k.body) != 0x00325350u) // 'PS2\0'
                        break;
                    ps2 = true;
                }
                else if (k.type == 0x2u)
                {
                    std::string s(reinterpret_cast<const char *>(d + k.body), strnlen(reinterpret_cast<const char *>(d + k.body), k.size));
                    for (char &ch : s)
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    names.push_back(s);
                }
                else if (k.type == 0x1u && header && !gotRaster) // raster: struct header (64 bytes) + struct data
                {
                    gotRaster = true;
                    Chunk hdr, data;
                    if (!chunkAt(d, n, k.body, k.body + k.size, hdr) || hdr.type != 1u || hdr.size < 64 ||
                        !chunkAt(d, n, hdr.body + hdr.size, k.body + k.size, data) || data.type != 1u)
                        break;
                    const uint8_t *h = d + hdr.body;
                    t.width = le32(h), t.height = le32(h + 4), t.depth = le32(h + 8), t.rasterFormat = le32(h + 12);
                    uint64_t tex0;
                    std::memcpy(&tex0, h + 16, 8);
                    t.psm = static_cast<uint32_t>((tex0 >> 20) & 0x3Fu);
                    const uint32_t pixelSize = le32(h + 48), paletteSize = le32(h + 52);
                    const size_t px = data.body, pxEnd = std::min(data.body + size_t(pixelSize), data.body + data.size);
                    const bool headers = (t.rasterFormat & 0x20000u) != 0;
                    if (headers)
                    {
                        firstImage(d, px, pxEnd, t.pixelOffset, t.pixelBytes, t.mipLevels);
                        if (paletteSize)
                        {
                            uint32_t ignored = 0;
                            const size_t pal = data.body + pixelSize, palEnd = std::min(pal + paletteSize, data.body + size_t(data.size));
                            if (pal < palEnd)
                                firstImage(d, pal, palEnd, t.clutOffset, t.clutBytes, ignored);
                        }
                    }
                    else // no GIF headers: the level-0 pixels first, then the palette
                    {
                        const size_t bytes = size_t(t.width) * t.height * t.depth / 8u;
                        if (bytes && px + bytes <= pxEnd)
                            t.pixelOffset = px, t.pixelBytes = bytes;
                        if (paletteSize && data.body + pixelSize + paletteSize <= data.body + data.size)
                            t.clutOffset = data.body + pixelSize, t.clutBytes = paletteSize;
                    }
                }
            }
            if (!ps2 || names.empty() || !t.pixelBytes)
                continue;
            t.name = names[0];
            if (names.size() > 1)
                t.mask = names[1];
            out.push_back(std::move(t));
        }
        return ps2;
    }
}
