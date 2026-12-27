// See record_second.h.
#include "core/capture/record_second.h"

#include "core/capture/record_encoder.h"
#include "render/second_screen.h"
#include "util/clock.h"
#include "util/u8path.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <vector>

namespace core::record
{
    namespace
    {
        constexpr int kFps = 30;
        std::unique_ptr<Encoder> g_encoder;
        double g_start = 0.0;
        int64_t g_next = 0, g_taken = 0;
        int g_w = 0, g_h = 0;
        std::vector<uint8_t> g_rgba;

        bool readPicture(int &w, int &h) // the picture with even sides, as the encoders want it
        {
            std::vector<uint8_t> rgb;
            int fullW = 0;
            if (!present::second::readOutput(rgb, fullW, h))
                return false;
            w = fullW & ~1, h &= ~1;
            g_rgba.resize(static_cast<size_t>(w) * h * 4);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    const uint8_t *from = &rgb[(static_cast<size_t>(y) * fullW + x) * 3];
                    uint8_t *to = &g_rgba[(static_cast<size_t>(y) * w + x) * 4];
                    to[0] = from[0], to[1] = from[1], to[2] = from[2], to[3] = 255;
                }
            return true;
        }
    }

    std::string secondStart(const std::string &path)
    {
        if (g_encoder)
            return "error it records already";
        if (path.empty() || !readPicture(g_w, g_h))
            return "error no second screen, or no file named";
        std::error_code gone;
        std::filesystem::remove(sa_util::pathOf(path), gone); // an encoder may not write over a file
        EncoderConfig c;
        c.path = path, c.width = g_w, c.height = g_h, c.fps = kFps;
        std::string why;
        for (std::unique_ptr<Encoder> (*make)() : {&makeSystemEncoder, &makeFfmpegEncoder})
        {
            c.ffmpeg = findFfmpeg();
            g_encoder = make();
            if (g_encoder && g_encoder->start(c, why))
                break;
            g_encoder.reset();
        }
        if (!g_encoder)
            return "error no encoder: " + why;
        g_start = sa_clock::nowSeconds();
        g_next = g_taken = 0;
        return "ok " + std::to_string(g_w) + "x" + std::to_string(g_h);
    }

    void secondFrame()
    {
        if (!g_encoder)
            return;
        const int64_t now = static_cast<int64_t>((sa_clock::nowSeconds() - g_start) * kFps);
        if (now < g_next)
            return;
        g_next = now + 1;
        int w = 0, h = 0;
        if (!readPicture(w, h) || w != g_w || h != g_h) // another display: the file ends here
        {
            std::fprintf(stderr, "[screen2] %s\n", secondStop().c_str());
            return;
        }
        g_taken += g_encoder->video(g_rgba.data(), static_cast<uint32_t>(w) * 4u, now);
    }

    std::string secondStop()
    {
        if (!g_encoder)
            return "error nothing records";
        std::string why;
        const bool good = g_encoder->finish(g_next, why);
        g_encoder.reset();
        return good ? "ok " + std::to_string(g_taken) + " pictures in " + std::to_string(g_next) + " places" : "error " + why;
    }
}
