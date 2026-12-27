// See stats_bar.h.
#include "ui/stats_bar.h"

#include "ui/gametext.h"
#include "ui/theme.h"

#include "platform/platform.h"
#include "platform/touch/touch.h"
#include "runtime/ps2_control.h"
#include "util/clock.h"
#include "util/strfmt.h"
#if defined(__ANDROID__)
#include "android/power.h"
#include "android/stats.h"
#endif

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <optional>

namespace ui::statsbar
{
    namespace
    {
        constexpr double kEvery = 0.5; // seconds between two updates

        struct State // main thread; there only while the strip is on
        {
            Meter meter;
            Line line;
            Placer placer;
            float size = 0.0f; // of the letters: what was chosen, or smaller when that has no room
            int cornerThen = Off, sizeThen = Medium;
            Rect viewThen;
            Numbers numbers;
            std::vector<Piece> pieces;
            Rect at;
            double next = 0.0;
            bool detailed = false;
        };
        std::optional<State> g_state;
        struct Pretend // `stats phone HEAT BATTERY GPU` (tests on a computer)
        {
            int heat = -1, battery = -1;
            float gpu = -1.0f;
        };
        std::optional<Pretend> g_pretend;
        bool g_wantedThere = false, g_drawnThere = false; // setElsewhere

        void wantGpuTime(bool on)
        {
#if defined(__ANDROID__)
            sa_android::wantGpuFrameMs(on);
#else
            static_cast<void>(on);
#endif
        }
        void readDevice(Numbers &n)
        {
#if defined(__ANDROID__)
            n.gpuMs = sa_android::gpuFrameMs();
            n.heat = sa_android::thermalStatus();
#endif
            if (theme::metrics().touchDevice)
                n.battery = platform::batteryPercent();
            if (g_pretend)
                n.heat = g_pretend->heat, n.battery = g_pretend->battery, n.gpuMs = g_pretend->gpu;
        }

        bool blocked(const Host &host, const Rect &r)
        {
            const ImVec2 origin = ImGui::GetMainViewport()->Pos;
            touch::KeepOut ko;
            if (touch::hudKeepOut(ko))
                for (const touch::KeepOut::Rect &b : ko.boxes)
                    if (overlaps(r, Rect{b.l, b.t, b.r, b.b}.moved(origin.x, origin.y)))
                        return true;
            return host.taken && host.taken(r);
        }

        float padX(float size) { return std::round(size * 0.5f); }
        float padY(float size) { return std::round(size * 0.18f); }

        // ---- the drawing: one pass measures (dl null), one draws ----
        struct Pen
        {
            ImDrawList *dl;
            ImFont *font;
            float size, x, y, digit; // digit: the widest one's advance, every digit gets it
            void glyphs(const std::string &s, ImU32 col, bool even)
            {
                if (!even)
                {
                    put(s.c_str(), s.c_str() + s.size(), x, col);
                    x += width(s.c_str(), s.c_str() + s.size());
                    return;
                }
                for (const char &c : s)
                {
                    const float w = width(&c, &c + 1), room = c >= '0' && c <= '9' ? digit : w;
                    put(&c, &c + 1, x + (room - w) * 0.5f, col);
                    x += room;
                }
            }
            float width(const char *a, const char *b) const { return font->CalcTextSizeA(size, FLT_MAX, 0.0f, a, b).x; }
            void put(const char *a, const char *b, float at, ImU32 col) const
            {
                if (!dl)
                    return;
                const float px = theme::metrics().px;
                dl->AddText(font, size, {at + px, y + px}, theme::rgba(0, 0, 0, 0.55f), a, b);
                dl->AddText(font, size, {at, y}, col, a, b);
            }
        };

        float drawBattery(const Pen &p, int percent, ImU32 line, ImU32 fill)
        {
            const float px = theme::metrics().px, h = std::round(p.size * 0.48f), w = std::round(p.size * 0.86f), nub = std::max(px, std::round(p.size * 0.08f));
            if (p.dl)
            {
                const float l = std::round(p.x), t = std::round(p.y + (p.size - h) * 0.5f), th = std::max(px, std::round(p.size * 0.07f)), in = th * 2.0f;
                p.dl->AddRect({l + px * 0.5f, t + px * 0.5f}, {l + w - px * 0.5f, t + h - px * 0.5f}, line, h * 0.22f, 0, th);
                p.dl->AddRectFilled({l + w, t + h * 0.3f}, {l + w + nub, t + h * 0.7f}, line);
                p.dl->AddRectFilled({l + in, t + in}, {l + in + (w - 2.0f * in) * static_cast<float>(percent) / 100.0f, t + h - in}, fill);
            }
            return w + nub;
        }

        float draw(ImDrawList *dl, const std::vector<Piece> &pieces, float size, float x, float y)
        {
            const theme::Palette &c = theme::palette();
            Pen p{dl, theme::font(), size, x, y, 0.0f};
            for (char d = '0'; d <= '9'; ++d)
                p.digit = std::max(p.digit, p.width(&d, &d + 1));
            const ImU32 dim = theme::withAlpha(c.text, 0.78f);
            bool first = true;
            for (const Piece &piece : pieces)
            {
                p.x += first ? 0.0f : size * (piece.joined ? 0.5f : 0.95f);
                first = false;
                const ImU32 col = piece.level == Level::Bad ? theme::hex(0xFF938C) : piece.level == Level::Low ? c.accentHi : c.text;
                if (!piece.before.empty())
                    p.glyphs(piece.before, dim, false), p.x += size * 0.28f;
                if (piece.battery >= 0)
                    p.x += drawBattery(p, piece.battery, dim, col) + size * 0.24f;
                const size_t point = std::min(piece.value.find('.'), piece.value.size());
                if (piece.digits > static_cast<int>(point))
                    p.x += p.digit * static_cast<float>(piece.digits - static_cast<int>(point));
                p.glyphs(piece.value, col, piece.digits > 0);
                if (!piece.after.empty())
                    p.x += piece.after == "%" ? 0.0f : size * 0.22f, p.glyphs(piece.after, dim, false);
            }
            return p.x - x;
        }

        void plateAndText(ImDrawList *dl, const std::vector<Piece> &pieces, const Rect &r, float size)
        {
            const Rect at{std::round(r.l), std::round(r.t), std::round(r.r), std::round(r.b)};
            dl->AddRectFilled({at.l, at.t}, {at.r, at.b}, theme::withAlpha(theme::palette().panel, 0.62f), r.h() * 0.32f);
            draw(dl, pieces, size, at.l + padX(size), at.t + padY(size));
        }

        // `stats`: what the strip says and where it is; `stats set CORNER STYLE SIZE`; `stats phone HEAT BATTERY GPU`: a phone's numbers on a computer, `stats phone` the real ones
        void command(const std::string &args, ps2control::Reply reply)
        {
            Pretend p;
            if (args.rfind("phone", 0) == 0)
            {
                g_pretend.reset();
                if (std::sscanf(args.c_str(), "phone %d %d %f", &p.heat, &p.battery, &p.gpu) == 3)
                    g_pretend = p;
                return reply("ok");
            }
            if (int corner = 0, style = 0, size = 0; std::sscanf(args.c_str(), "set %d %d %d", &corner, &style, &size) == 3) // the three rows
                return reply(settings::set(kCorner, corner) && settings::set(kStyle, style) && settings::set(kSize, size) ? "ok" : "error refused");
            if (!g_state)
                return reply("ok off");
            const Rect &r = g_state->at;
            reply(sa_str::fmt("ok spot=%d box=%.0f,%.0f,%.0f,%.0f there=%d text=%s", g_state->placer.spot(), r.l, r.t, r.r, r.b, g_drawnThere ? 1 : 0, g_state->line.text().c_str()));
        }
    }

    void setElsewhere(bool wanted, bool drawn) { g_wantedThere = wanted, g_drawnThere = drawn; }

    void drawIn(ImDrawList *list, const Rect &area, float size)
    {
        if (!g_state || g_state->pieces.empty())
            return;
        const auto width = [&] { return std::ceil(draw(nullptr, g_state->pieces, size, 0.0f, 0.0f)) + 2.0f * padX(size); };
        if (const float w = width(); w > area.w())
            size = std::floor(size * area.w() / w);
        const float w = width(), h = size + 2.0f * padY(size), x = (area.l + area.r - w) * 0.5f, y = (area.t + area.b - h) * 0.5f;
        g_state->at = {x, y, x + w, y + h};
        plateAndText(list, g_state->pieces, g_state->at, size);
    }

    void frame(const Host &host)
    {
        static const bool told = (ps2control::addCommand("stats", command), true);
        static_cast<void>(told);
        const int corner = settings::value(kCorner);
        if (corner == Off && !g_wantedThere)
        {
            if (g_state)
                g_state.reset(), wantGpuTime(false);
            return;
        }
        const double now = sa_clock::nowSeconds();
        const bool detailed = settings::value(kStyle) != 0;
        if (!g_state)
        {
            g_state.emplace();
            if (host.pictures)
                g_state->meter.start(host.pictures(), now);
            g_state->next = now + kEvery;
            wantGpuTime(detailed);
        }
        State &s = *g_state;
        if (host.pictures)
            s.meter.frame(host.pictures(), now);
        const bool update = now >= s.next;
        if (update)
        {
            s.next = now + kEvery;
            s.numbers = {};
            if (host.pictures)
                s.meter.take(now, s.numbers);
            if (host.read)
                host.read(s.numbers);
            if (detailed)
                readDevice(s.numbers);
        }
        if (detailed != s.detailed)
            s.detailed = detailed, wantGpuTime(detailed);
        else if (!update && s.pieces.empty())
            return; // the first half second
        if (update)
            s.pieces = s.line.update(s.numbers, detailed);
        if (s.pieces.empty() || g_drawnThere || corner == Off)
            return;

        const theme::Metrics &m = theme::metrics();
        // the place is looked at with each update, not each picture: a button that blinks does not move it
        const int sizeWanted = settings::value(kSize);
        const Rect view{m.x0, m.y0, m.x1, m.y1};
        const auto place = [&](int sizeNow) {
            const float size = s.size = stripTextSize(view.h(), m.mm, m.px, m.touchDevice, sizeNow);
            const float w = std::ceil(draw(nullptr, s.pieces, size, 0.0f, 0.0f)) + 2.0f * padX(size), h = size + 2.0f * padY(size);
            const float gap = std::round(m.touchDevice ? 2.0f * m.mm : size * 0.4f); // a phone's screen has round corners
            const float above = std::round(m.touchDevice ? 0.8f * m.mm : size * 0.4f); // little, so that it fits over the upper buttons
            s.at = s.placer.place(corner, w, h, {view.l + gap, view.t + above, view.r - gap, view.b - above}, [&](const Rect &r) { return blocked(host, r); });
            return s.placer.fits();
        };
        // no room between the buttons: smaller letters, then the rate alone
        const auto placeSmaller = [&] {
            return place(sizeWanted) || (sizeWanted == Large && place(Medium)) || (sizeWanted != Small && place(Small));
        };
        if (update || corner != s.cornerThen || sizeWanted != s.sizeThen || view.r != s.viewThen.r || view.b != s.viewThen.b)
        {
            if (!placeSmaller() && s.pieces.size() > 1)
                s.pieces.resize(1), placeSmaller();
            s.cornerThen = corner, s.sizeThen = sizeWanted, s.viewThen = view;
        }
        plateAndText(ImGui::GetForegroundDrawList(), s.pieces, s.at, s.size);
    }
}
