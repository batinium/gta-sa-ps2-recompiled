#include "disc_icon.h"

#include "disc/iso_image.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace discicon
{
    namespace
    {
        constexpr int kSrc = 128;
        constexpr size_t kTexBytes = size_t(kSrc) * kSrc * 2;

        double sinc(double x)
        {
            if (std::fabs(x) < 1e-9)
                return 1.0;
            const double p = 3.14159265358979323846 * x;
            return std::sin(p) / p;
        }

        double lanczos3(double x)
        {
            x = std::fabs(x);
            return x < 3.0 ? sinc(x) * sinc(x / 3.0) : 0.0;
        }

        struct Taps
        {
            int first = 0;
            std::vector<float> w;
        };

        // the weights of every output sample along one axis (pixel centres, edge pixels repeat past the border)
        std::vector<Taps> makeTaps(int from, int to)
        {
            std::vector<Taps> out(static_cast<size_t>(to));
            const double scale = double(from) / to; // < 1 here: an enlargement, so the filter is not widened
            for (int i = 0; i < to; ++i)
            {
                const double centre = (i + 0.5) * scale - 0.5;
                Taps &t = out[size_t(i)];
                t.first = int(std::floor(centre)) - 2;
                double sum = 0;
                for (int k = 0; k < 6; ++k)
                {
                    const double w = lanczos3(centre - (t.first + k));
                    t.w.push_back(float(w));
                    sum += w;
                }
                for (float &w : t.w)
                    w = float(w / sum);
            }
            return out;
        }
    }

    bool fromIcn(const std::vector<uint8_t> &icn, std::vector<uint32_t> &argb)
    {
        if (icn.size() != kIcnSize || icn[0] != 0 || icn[1] != 0 || icn[2] != 1 || icn[3] != 0)
            return false;
        // 5-bit channels to 8, rows bottom to top in the file
        std::vector<float> src(size_t(kSrc) * kSrc * 3);
        auto S = [&](int y, int x, int k) -> float & { return src[(size_t(y) * kSrc + x) * 3 + k]; };
        const uint8_t *tex = icn.data() + icn.size() - kTexBytes;
        for (int y = 0; y < kSrc; ++y)
            for (int x = 0; x < kSrc; ++x)
            {
                const uint32_t v = tex[(size_t(y) * kSrc + x) * 2] | uint32_t(tex[(size_t(y) * kSrc + x) * 2 + 1]) << 8;
                const uint32_t c[3] = {v & 31, (v >> 5) & 31, (v >> 10) & 31};
                for (int k = 0; k < 3; ++k)
                    S(kSrc - 1 - y, x, k) = float((c[k] << 3) | (c[k] >> 2));
            }
        const std::vector<Taps> taps = makeTaps(kSrc, kOutSize);
        auto clampI = [](int v) { return std::clamp(v, 0, kSrc - 1); };
        std::vector<float> mid(size_t(kSrc) * kOutSize * 3); // rows still kSrc, columns enlarged
        auto M = [&](int y, int x, int k) -> float & { return mid[(size_t(y) * kOutSize + x) * 3 + k]; };
        for (int y = 0; y < kSrc; ++y)
            for (int x = 0; x < kOutSize; ++x)
                for (int k = 0; k < 3; ++k)
                {
                    float s = 0;
                    for (size_t j = 0; j < 6; ++j)
                        s += taps[size_t(x)].w[j] * S(y, clampI(taps[size_t(x)].first + int(j)), k);
                    M(y, x, k) = s;
                }
        argb.assign(size_t(kOutSize) * kOutSize, 0);
        for (int y = 0; y < kOutSize; ++y)
            for (int x = 0; x < kOutSize; ++x)
            {
                uint32_t px = 0xFF000000u;
                for (int k = 0; k < 3; ++k)
                {
                    float s = 0;
                    for (size_t j = 0; j < 6; ++j)
                        s += taps[size_t(y)].w[j] * M(clampI(taps[size_t(y)].first + int(j)), x, k);
                    const uint32_t b = uint32_t(std::clamp(int(std::lround(s)), 0, 255));
                    px |= b << (16 - 8 * k); // k 0 = red
                }
                argb[size_t(y) * kOutSize + x] = px;
            }
        return true;
    }

    bool fromDisc(const std::filesystem::path &iso, std::vector<uint32_t> &argb)
    {
        gtasa::IsoImage img;
        gtasa::IsoEntry e;
        if (!img.open(iso) || !img.find("DATA/ICONS/SAICON.ICN", e) || e.isDirectory || e.size != kIcnSize)
            return false;
        std::vector<uint8_t> icn(kIcnSize);
        if (!img.readBytes(uint64_t(e.lba) * gtasa::IsoImage::kSectorSize, icn.size(), icn.data()))
            return false;
        return fromIcn(icn, argb);
    }
}
