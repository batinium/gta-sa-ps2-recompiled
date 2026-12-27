// See hud_probe.h.
#include "debug/hud_probe.h"

#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_control.h"
#include "util/strfmt.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace core::debug::hudprobe
{
    namespace
    {
        struct Seen
        {
            uint64_t count = 0;
            uint32_t program = 0;
            int tme = 0, ztst = 0, rt = 0, scissored = 0;
        };
        using Box = std::tuple<int, int, int, int>; // l, t, r, b rounded to 4 units
        std::mutex g_lock;
        std::map<Box, Seen> g_boxes;
        uint64_t g_asked = 0, g_without3d = 0;
        std::vector<std::string> g_frame, g_lastFrame; // `hudprobe frame`: the draws over the 3D picture in their order

        int round4(float v) { return static_cast<int>(std::lround(v / 4.0f)) * 4; }

        uint16_t noteDraw(const float *xy, uint32_t count, const GSHwDrawInfo &info) // the GS thread
        {
            std::lock_guard<std::mutex> lock(g_lock);
            ++g_asked;
            if (!info.had3d)
            {
                ++g_without3d; // a menu or a fade
                if (!g_frame.empty()) // the next frame has begun
                    g_lastFrame.swap(g_frame), g_frame.clear();
                return GSHwAnchorNone;
            }
            float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
            for (uint32_t i = 0; i < count; ++i)
            {
                l = std::min(l, xy[2 * i]), r = std::max(r, xy[2 * i]);
                t = std::min(t, xy[2 * i + 1]), b = std::max(b, xy[2 * i + 1]);
            }
            Seen &s = g_boxes[{round4(l), round4(t), round4(r), round4(b)}];
            ++s.count;
            s.program = info.program, s.tme = info.tme, s.ztst = info.ztst, s.rt = info.texIsRt;
            if (g_frame.size() < 1500)
                g_frame.push_back(sa_str::fmt("%.0f,%.0f-%.0f,%.0f t%d z%d f%d %dx%d", l, t, r, b, info.tme, info.ztst, info.zFar, info.texW, info.texH));
            s.scissored = info.scx0 > 0 || info.scx1 < 639 || info.scy0 > 0 || info.scy1 < 447;
            return GSHwAnchorNone;
        }

        // `area`: only the boxes that lie inside it (l, t, r, b); all when r <= l
        std::string mostSeen(const float area[4])
        {
            std::lock_guard<std::mutex> lock(g_lock);
            std::vector<std::pair<Box, Seen>> all;
            for (const auto &e : g_boxes)
                if (area[2] <= area[0] || (std::get<0>(e.first) >= area[0] && std::get<1>(e.first) >= area[1] && std::get<2>(e.first) <= area[2] &&
                                           std::get<3>(e.first) <= area[3]))
                    all.push_back(e);
            // all: the most frequent first; inside a box: the biggest first (a block's frame before the letters of its text), after
            // the union of them all
            const bool inBox = area[2] > area[0];
            auto size = [](const Box &b) { return (std::get<2>(b) - std::get<0>(b) + 1) * (std::get<3>(b) - std::get<1>(b) + 1); };
            std::sort(all.begin(), all.end(), [&](const auto &a, const auto &b) {
                return inBox ? size(a.first) > size(b.first) : a.second.count > b.second.count;
            });
            std::string out = sa_str::fmt("ok asked %llu, without 3d %llu, boxes %zu", static_cast<unsigned long long>(g_asked),
                                          static_cast<unsigned long long>(g_without3d), all.size());
            if (inBox && !all.empty())
            {
                int l = 1 << 20, t = 1 << 20, r = -(1 << 20), b = -(1 << 20);
                for (const auto &e : all)
                    l = std::min(l, std::get<0>(e.first)), t = std::min(t, std::get<1>(e.first)), r = std::max(r, std::get<2>(e.first)),
                    b = std::max(b, std::get<3>(e.first));
                out += sa_str::fmt(", all within %d,%d - %d,%d", l, t, r, b);
            }
            for (size_t i = 0; i < all.size() && i < 80; ++i)
            {
                const auto &[box, s] = all[i];
                out += sa_str::fmt("\n%4d,%4d - %4d,%4d  x%llu  prog %u tex %d ztst %d rt %d sc %d", std::get<0>(box), std::get<1>(box), std::get<2>(box),
                                   std::get<3>(box), static_cast<unsigned long long>(s.count), s.program, s.tme, s.ztst, s.rt, s.scissored);
            }
            return out;
        }
    }

    void install()
    {
        ps2control::addCommand("hudprobe", [](const std::string &args, ps2control::Reply reply) {
            if (args == "on")
            {
                {
                    std::lock_guard<std::mutex> lock(g_lock);
                    g_boxes.clear(), g_asked = g_without3d = 0;
                }
                gsHwSetHudClassifierEx(&noteDraw);
                return reply("ok on");
            }
            if (args == "off")
            {
                gsHwSetHudClassifierEx(nullptr);
                return reply("ok off");
            }
            if (args == "frame")
            {
                std::lock_guard<std::mutex> lock(g_lock);
                std::string out = "ok " + std::to_string(g_lastFrame.size());
                for (const std::string &d : g_lastFrame)
                    out += "\n" + d;
                return reply(out);
            }
            float area[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            if (args.empty() || args == "list" ||
                std::sscanf(args.c_str(), "list %f %f %f %f", &area[0], &area[1], &area[2], &area[3]) == 4)
                return reply(mostSeen(area));
            reply("error hudprobe on|off|list [left top right bottom]|frame");
        });
    }
}
