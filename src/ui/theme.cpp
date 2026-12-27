// See theme.h.
#include "ui/theme.h"
#include "ui/theme_size.h"
#include "ui/theme_colors.h"
#include "core/host.h"
#include "util/env.h"
#include "ui/menu_fit.h"
#include "ui/gametext.h"

#include "platform/platform.h"
#include "platform/second_screen.h"
#include "settings/settings.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace ui::theme
{
    ImU32 rgba(int r, int g, int b, float a) { return IM_COL32(r, g, b, static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 255.0f)); }
    ImU32 hex(unsigned rgb, float a) { return rgba(static_cast<int>((rgb >> 16) & 0xFF), static_cast<int>((rgb >> 8) & 0xFF), static_cast<int>(rgb & 0xFF), a); }

    ImU32 withAlpha(ImU32 col, float a)
    {
        const float k = std::clamp(a, 0.0f, 1.0f);
        const ImU32 alpha = static_cast<ImU32>(static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFF) * k);
        return (col & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
    }

    namespace
    {
        // the launcher's dark sunset palette (launcher/ui/theme.h kDarkPalette)
        const Palette kSunset = {
            /*fps*/ hex(0xFFB45C),
            /*panel*/ hex(kOverlayPanelRgb), /*header*/ hex(0x1B1520), /*surface*/ hex(0x19141E), /*control*/ hex(kOverlayControlRgb),
            /*controlLine*/ hex(0x4A3E52),
            /*text*/ hex(0xF7F2EC), /*textSel*/ hex(0xFFFFFF), /*dim*/ hex(0xB0A69F), /*faint*/ hex(0x857A7A), /*help*/ hex(0xD9D0C8),
            /*accent*/ hex(0xFF8A2A), /*accentHi*/ hex(0xFFB45C), /*onAccent*/ hex(0x1E0F04), /*green*/ hex(0x4CC27A),
            /*gold*/ hex(0xF2D04B), /*red*/ hex(0xF0605A), /*section*/ hex(0xFFB45C),
            /*edge*/ rgba(255, 255, 255, 0.10f), /*separator*/ rgba(255, 255, 255, 0.06f), /*track*/ rgba(255, 255, 255, 0.10f),
        };

        Metrics g_metrics[2]; // [sa] the window, the second screen (platform/second_screen.h)
        int g_metricsFrame[2] = {-1, -1};
        std::vector<Clip> g_clipCur, g_clipAcc;
        std::mutex g_clipMx;

        void compute(Metrics &out)
        {
            Metrics m;
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const ImGuiIO &io = ImGui::GetIO();
            const platform::UiScreen scr = platform::uiScreen();
            const float fb = io.DisplayFramebufferScale.y > 0.0f ? io.DisplayFramebufferScale.y : 1.0f;
            m.px = 1.0f / fb;
            m.mm = std::max(1.0f, scr.dpi) / 25.4f;
            m.touchDevice = scr.touchDevice;
            m.x0 = vp->Pos.x + scr.insetL;
            m.y0 = vp->Pos.y + scr.insetT;
            m.x1 = vp->Pos.x + vp->Size.x - scr.insetR;
            m.y1 = vp->Pos.y + vp->Size.y - scr.insetB;
            if (!platform::second::inScope() && (m.x1 - m.x0 < vp->Size.x * 0.5f || m.y1 - m.y0 < vp->Size.y * 0.5f)) // a nonsense safe area: the whole viewport
            {
                m.x0 = vp->Pos.x, m.y0 = vp->Pos.y, m.x1 = vp->Pos.x + vp->Size.x, m.y1 = vp->Pos.y + vp->Size.y;
            }
            const Sizes sz = chooseSizes({m.y1 - m.y0, scr.dpi, m.touchDevice, platform::second::inScope() ? platform::second::menuScale(settings::value("ui.scale")) : settings::value("ui.scale"), m.px}); // ui/theme_size.h
            m.body = sz.body;
            m.small = sz.small;
            m.title = sz.title;
            m.scale = sz.scale;
            // [uipolish2] responsive: the settings panel is 30 body sizes wide (the trainer's 24): a text size that would make it
            // wider than the window (Menu size 300 % in a small window) is cut back, so labels keep their room
            const float fitBody = std::max(14.0f, (m.x1 - m.x0) * 0.95f / 22.0f);
            if (m.body > fitBody)
            {
                const float k = fitBody / m.body;
                m.body = std::max(m.px, std::round(m.body * k / m.px) * m.px);
                m.small = std::max(m.px, std::round(m.small * k / m.px) * m.px);
                m.title = std::max(m.px, std::round(m.title * k / m.px) * m.px);
            }
            out = m;
        }
    } // namespace

    const Palette &palette()
    {
        // [shared] Stories selects its title after boot, so resolve the host on each call.
        static const bool titleColors = sa_env::defaultOn("PS2X_MENU_TITLE_COLORS");
        if (!titleColors)
            return kSunset;
        static const auto palettes = [] {
            std::array<Palette, std::size(kTitleAccents)> result{};
            for (std::size_t i = 0; i < result.size(); ++i)
            {
                result[i] = kSunset;
                const auto &colors = kTitleAccents[i];
                result[i].accent = hex(colors.accent);
                result[i].accentHi = hex(colors.highlight);
                result[i].onAccent = hex(colors.onAccent);
                result[i].fps = result[i].section = hex(colors.highlight);
            }
            return result;
        }();
        return palettes[titleAccentIndex(core::host::game().id)];
    }

    const Metrics &metrics()
    {
        const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -2;
        const int screen = platform::second::inScope() ? 1 : 0;
        if (frame != g_metricsFrame[screen])
        {
            g_metricsFrame[screen] = frame;
            std::lock_guard<std::mutex> clipLock(g_clipMx);
            for (Clip &c : g_clipCur) // [uipolish2] kept (once each) until `ui clipped` reads them
            {
                bool seen = false;
                for (const Clip &o : g_clipAcc)
                    seen = seen || (o.text == c.text && o.have == c.have);
                if (!seen && g_clipAcc.size() < 600)
                    g_clipAcc.push_back(std::move(c));
            }
            g_clipCur.clear();
            compute(g_metrics[screen]);
        }
        return g_metrics[screen];
    }

    float snap(float size)
    {
        const float px = metrics().px;
        return std::max(px, std::round(size / px) * px);
    }

    float bodySize(float factor) { return snap(metrics().body * factor); }

    ImFont *font() { return ImGui::GetFont(); }

    std::string describe()
    {
        const Metrics &m = metrics();
        const platform::UiScreen scr = platform::uiScreen();
        char b[200];
        std::snprintf(b, sizeof b, "ui_body=%.2f ui_body_px=%.1f ui_body_mm=%.2f ui_em_mm=%.2f ui_dpi=%.1f ui_scale=%.2f ui_touchdev=%d", m.body,
                      m.body / m.px, m.body / m.mm, m.body / m.mm / 1.21f, scr.dpi, m.scale, m.touchDevice ? 1 : 0);
        return b;
    }

    std::string ellipsize(const std::string &english, float size, float maxW)
    {
        const std::string &s = gametext::tr(english); // [sa] every shared widget looks its text up where it measures / draws it
        ImFont *f = font();
        // [uipolish2] a little slack: a value box is sized to the very width of its text, so the same number measured a
        // fraction of a pixel apart cut "Start" to "St..." (the "..." on the right of the rows)
        if (s.empty() || f->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str()).x <= maxW + std::max(1.0f, metrics().px * 2.0f))
            return s;
        static const char *kDots = "\xE2\x80\xA6"; // U+2026
        const float dotsW = f->CalcTextSizeA(size, FLT_MAX, 0.0f, kDots).x;
        if (maxW <= dotsW)
            return "";
        // the longest prefix (whole UTF-8 characters) that fits with the ellipsis
        size_t lo = 0, hi = s.size();
        while (lo < hi)
        {
            size_t mid = (lo + hi + 1) / 2;
            while (mid > 0 && mid < s.size() && (static_cast<unsigned char>(s[mid]) & 0xC0) == 0x80)
                --mid;
            if (mid <= lo)
            {
                hi = lo;
                break;
            }
            if (f->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str(), s.c_str() + mid).x + dotsW <= maxW)
                lo = mid;
            else
                hi = mid - 1;
        }
        while (lo > 0 && (static_cast<unsigned char>(s[lo]) & 0xC0) == 0x80)
            --lo;
        size_t end = lo;
        while (end > 0 && s[end - 1] == ' ')
            --end;
        return s.substr(0, end) + kDots;
    }

    std::string fitSentences(const std::string &english, float size, float wrapW, float boxH)
    {
        const std::string &s = gametext::tr(english);
        ImFont *f = font();
        if (f->CalcTextSizeA(size, FLT_MAX, wrapW, s.c_str()).y <= boxH)
            return s;
        // the longest run of whole sentences (cut after ". ") that fits; none fits: the text as it is
        std::string best;
        for (size_t at = s.find(". "); at != std::string::npos; at = s.find(". ", at + 1))
        {
            // [sa] F5 help card 2026-11-29 (SA_MENU_ROWS_FIRST): "1. " numbers a step, it ends no sentence (the Mods tab's install
            // note showed just "1.")
            size_t w = at;
            while (w > 0 && std::isdigit(static_cast<unsigned char>(s[w - 1])))
                --w;
            if (w < at && (w == 0 || s[w - 1] == ' ' || s[w - 1] == '\n') && menufit::rowsFirstOn())
                continue;
            const std::string head = s.substr(0, at + 1);
            if (f->CalcTextSizeA(size, FLT_MAX, wrapW, head.c_str()).y > boxH)
                break;
            best = head;
        }
        return best.empty() ? s : best;
    }

    void noteClip(const std::string &text, float need, float have)
    {
        if (g_clipCur.size() < 400)
            g_clipCur.push_back({text, need, have});
    }

    std::vector<Clip> lastClips()
    {
        std::lock_guard<std::mutex> lk(g_clipMx);
        std::vector<Clip> out;
        out.swap(g_clipAcc);
        return out;
    }

    void text(ImDrawList *dl, float size, float x, float y, float maxX, ImU32 col, const std::string &english, float align)
    {
        const std::string &s = gametext::tr(english);
        if (s.empty() || maxX <= x)
            return;
        const std::string t = ellipsize(s, size, maxX - x);
        if (t != s)
            noteClip(s, font()->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str()).x, maxX - x);
        if (align > 0.0f)
        {
            const float w = font()->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str()).x;
            x += std::max(0.0f, (maxX - x - w) * align);
        }
        dl->AddText(font(), size, ImVec2(x, y), col, t.c_str());
    }

    void bold(ImDrawList *dl, float size, float x, float y, ImU32 col, const char *english)
    {
        const char *s = gametext::tr(english).c_str();
        const float d = std::max(metrics().px, size * 0.03f);
        dl->AddText(font(), size, ImVec2(x, y), col, s);
        dl->AddText(font(), size, ImVec2(x + d, y), col, s);
    }

    float lineAdvance(float size)
    {
        ImFont *f = font();
        return f->CalcTextSizeA(size, FLT_MAX, 0.0f, "A\nB").y - f->CalcTextSizeA(size, FLT_MAX, 0.0f, "A").y;
    }

    bool wrapFits(const std::string &english, float size, float wrapW, float boxH)
    {
        const std::string &s = gametext::tr(english);
        return s.empty() || font()->CalcTextSizeA(snap(size * 0.8f), FLT_MAX, wrapW, s.c_str()).y <= boxH;
    }

    float wrapped(ImDrawList *dl, float size, float x0, float y0, float x1, float y1, ImU32 col, const std::string &english, bool noteCut)
    {
        const std::string &s = gametext::tr(english);
        if (s.empty() || x1 <= x0 || y1 <= y0)
            return size;
        ImFont *f = font();
        const float wrap = x1 - x0, boxH = y1 - y0, px = metrics().px;
        float sz = snap(size);
        const float minSz = snap(size * 0.8f);
        while (sz > minSz && f->CalcTextSizeA(sz, FLT_MAX, wrap, s.c_str()).y > boxH)
            sz = snap(sz - std::max(px, size * 0.04f));
        // still too long: as many whole lines as fit, the last one ending in an ellipsis
        std::string t = s;
        if (f->CalcTextSizeA(sz, FLT_MAX, wrap, t.c_str()).y > boxH)
        {
            const float twoH = lineAdvance(sz);
            const float lineH = twoH > 0.0f ? twoH : f->CalcTextSizeA(sz, FLT_MAX, 0.0f, "Ag").y;
            const int lines = std::max(1, static_cast<int>(boxH / lineH));
            const char *p = s.c_str(), *end = p + s.size();
            for (int i = 0; i < lines - 1 && p < end; ++i)
            {
                if (*p == '\n')
                {
                    ++p;
                    continue;
                }
                const char *next = f->CalcWordWrapPosition(sz, p, end, wrap);
                if (next == p)
                    break;
                p = next;
                while (p < end && *p == ' ')
                    ++p;
                if (p < end && *p == '\n')
                    ++p;
            }
            if (noteCut)
                noteClip(s, f->CalcTextSizeA(sz, FLT_MAX, wrap, s.c_str()).y, boxH);
            const std::string head = s.substr(0, static_cast<size_t>(p - s.c_str()));
            const char *nl = p;
            while (nl < end && *nl != '\n')
                ++nl;
            std::string tail(p, nl);
            if (nl < end) // more lines after this one: force ellipsis on the last visible line
                tail = ellipsize(tail + " ...", sz, wrap);
            else
                tail = ellipsize(tail, sz, wrap);
            t = head + (head.empty() || head.back() == '\n' ? "" : "\n") + tail;
        }
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1 + px, y1), true);
        dl->AddText(f, sz, ImVec2(x0, y0), col, t.c_str(), nullptr, wrap + px);
        dl->PopClipRect();
        return sz;
    }

    void panel(ImDrawList *dl, float x0, float y0, float x1, float y1, float headH, float alpha)
    {
        const Palette &p = palette();
        const Metrics &m = metrics();
        const float r = snap(m.body * 0.55f);
        // a soft shadow outside the card (rings, so a see-through panel shows no dark patch through it)
        const float ring = m.body * 0.12f;
        for (int i = 1; i <= 4; ++i)
        {
            const float d = ring * (static_cast<float>(i) - 0.5f);
            dl->AddRect(ImVec2(x0 - d, y0 - d), ImVec2(x1 + d, y1 + d), rgba(0, 0, 0, (0.22f - 0.05f * static_cast<float>(i)) * alpha), r + d, 0, ring);
        }
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), withAlpha(p.panel, alpha), r);
        if (headH > 0.0f)
        {
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + headH), withAlpha(p.header, std::min(1.0f, alpha + 0.06f)), r, ImDrawFlags_RoundCornersTop);
            const float lh = std::max(m.px * 2.0f, snap(m.body * 0.09f));
            dl->AddRectFilledMultiColor(ImVec2(x0, y0 + headH - lh), ImVec2(x1, y0 + headH), p.accent, p.accentHi, p.accentHi, p.accent);
        }
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), p.edge, r, 0, std::max(m.px, 1.0f));
    }

    bool helpSideRoom(float px0, float px1)
    {
        if (settings::value("ui.help_panel") == 0)
            return false;
        const Metrics &m = metrics();
        return m.x1 - px1 - m.body * 0.6f - (px0 - m.x0) * 0.5f >= m.body * 13.0f;
    }

    HelpBox helpBoxFor(float px0, float py0, float px1, float py1)
    {
        HelpBox b;
        if (settings::value("ui.help_panel") == 0)
            return b;
        const Metrics &m = metrics();
        const float gap = m.body * 0.6f, wantW = m.body * 21.0f, minW = m.body * 13.0f;
        const float roomR = m.x1 - px1 - gap - (px0 - m.x0) * 0.5f; // right of the panel, a margin like the left one
        if (roomR >= minW)
        {
            b.x0 = px1 + gap;
            b.x1 = b.x0 + std::min(wantW, roomR);
            b.y0 = py0;
            b.y1 = std::min(m.y1 - m.body * 0.5f, py0 + std::max(py1 - py0, m.body * 14.0f));
            b.valid = b.y1 - b.y0 > m.body * 5.0f;
            return b;
        }
        const float roomB = m.y1 - py1 - gap - m.body * 0.5f;
        if (roomB >= m.small * 1.3f * 4.0f + m.body * 2.4f)
        {
            b.x0 = px0;
            b.x1 = px1;
            b.y0 = py1 + gap;
            b.y1 = std::min(m.y1 - m.body * 0.5f, b.y0 + m.small * 1.3f * 6.0f + m.body * 2.4f);
            b.valid = true;
        }
        return b;
    }

    void helpPanel(ImDrawList *dl, const HelpBox &box, const std::string &titleEnglish, const std::string &bodyEnglish)
    {
        if (!box.valid)
            return;
        const std::string &title = gametext::tr(titleEnglish), &body = gametext::tr(bodyEnglish);
        const Palette &p = palette();
        const Metrics &m = metrics();
        panel(dl, box.x0, box.y0, box.x1, box.y1, 0.0f, 0.90f);
        const float pad = std::round(m.body * 0.8f);
        float y = box.y0 + pad * 0.8f;
        if (!title.empty())
        {
            float tsz = snap(m.body * 1.0f);
            // a long name steps down to 80 %, then takes a second line
            const float tw = box.x1 - box.x0 - pad * 2.0f;
            auto tlen = [&](float z) { return font()->CalcTextSizeA(z, FLT_MAX, 0.0f, title.c_str()).x; };
            while (tsz > snap(m.body * 0.8f) && tlen(tsz) > tw)
                tsz = snap(tsz - std::max(m.px, m.body * 0.04f));
            if (tlen(tsz) > tw)
            {
                const float lh = font()->CalcTextSizeA(tsz, FLT_MAX, 0.0f, "Ag").y;
                wrapped(dl, tsz, box.x0 + pad, y, box.x1 - pad, y + lh * 2.0f + 2.0f, p.accentHi, title);
                y += tsz * 1.2f;
            }
            else
                text(dl, tsz, box.x0 + pad, y, box.x1 - pad, p.accentHi, title);
            y += tsz * 1.5f;
            dl->AddLine(ImVec2(box.x0 + pad, y - tsz * 0.3f), ImVec2(box.x1 - pad, y - tsz * 0.3f), p.separator, std::max(m.px, 1.0f));
        }
        // the part after a blank line is extra (values, lists): left out when it does not fit, never reported as clipped
        std::string t = body;
        const float wrapW = box.x1 - box.x0 - pad * 2.0f, boxH = box.y1 - pad * 0.6f - y;
        if (font()->CalcTextSizeA(m.small, FLT_MAX, wrapW, t.c_str()).y > boxH)
            if (const size_t cut = t.find("\n\n"); cut != std::string::npos)
                t.resize(cut);
        wrapped(dl, m.small, box.x0 + pad, y, box.x1 - pad, box.y1 - pad * 0.6f, p.help, t);
    }

    namespace
    {
        // [sa] a heading as section() draws it: capitals, one character (UTF-8 sequence) at a time with a little letter spacing.
        // Latin (accents, the Turkish dotted / dotless i) and Cyrillic letters are raised by their code point; a letter without a
        // capital stays as it is.
        std::string sectionCaps(const std::string &label)
        {
            const bool turkish = gametext::codeInUse() == "tr";
            std::string up;
            for (size_t i = 0; i < label.size();)
            {
                const unsigned char c = static_cast<unsigned char>(label[i]);
                if (c < 0x80)
                {
                    if (turkish && c == 'i')
                        up += "\xC4\xB0"; // U+0130 I with dot above
                    else
                        up += static_cast<char>(std::toupper(c));
                    ++i;
                    continue;
                }
                const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
                unsigned cp = n == 2 ? (c & 0x1Fu) : n == 3 ? (c & 0x0Fu) : (c & 0x07u);
                for (size_t k = 1; k < n && i + k < label.size(); ++k)
                    cp = (cp << 6) | (static_cast<unsigned char>(label[i + k]) & 0x3Fu);
                i += n;
                if (cp == 0xDF) // sharp s: SS
                {
                    up += "SS";
                    continue;
                }
                if (cp == 0x131) // dotless i -> I
                    cp = 'I';
                else if ((cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) || (cp >= 0x430 && cp <= 0x44F))
                    cp -= 0x20;
                else if (cp == 0xFF)
                    cp = 0x178;
                else if (cp >= 0x450 && cp <= 0x45F)
                    cp -= 0x50;
                else if (((cp >= 0x100 && cp <= 0x137) || (cp >= 0x14A && cp <= 0x177)) && (cp & 1)) // Latin Extended-A pairs
                    cp -= 1;
                else if (((cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E)) && !(cp & 1))
                    cp -= 1;
                if (cp < 0x80)
                    up += static_cast<char>(cp);
                else if (cp < 0x800)
                {
                    up += static_cast<char>(0xC0 | (cp >> 6));
                    up += static_cast<char>(0x80 | (cp & 0x3F));
                }
                else
                {
                    up += static_cast<char>(0xE0 | (cp >> 12));
                    up += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    up += static_cast<char>(0x80 | (cp & 0x3F));
                }
            }
            return up;
        }
        // one UTF-8 sequence from `at`
        std::string utf8At(const std::string &s, size_t at)
        {
            const unsigned char c = static_cast<unsigned char>(s[at]);
            const size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
            return s.substr(at, n);
        }
        float capsWidth(const std::string &up, float sz)
        {
            float w = 0.0f;
            for (size_t i = 0; i < up.size(); i += utf8At(up, i).size())
                w += font()->CalcTextSizeA(sz, FLT_MAX, 0.0f, utf8At(up, i).c_str()).x + sz * 0.06f;
            return w;
        }
    }

    std::string capitals(const std::string &s) { return sectionCaps(s); }

    float sectionWidth(const std::string &english) { return capsWidth(sectionCaps(gametext::tr(english)), snap(metrics().body * 0.74f)); }

    void section(ImDrawList *dl, float x0, float x1, float y0, float y1, const std::string &english)
    {
        const std::string &label = gametext::tr(english);
        const Palette &p = palette();
        const Metrics &m = metrics();
        std::string up = sectionCaps(label);
        const float sz = snap(m.body * 0.74f);
        // [sa] too long for the row: cut deliberately with an ellipsis (noted for ui_audit), not dropped letter by letter
        const float room = x1 - x0, full = capsWidth(up, sz);
        if (menufit::fitFullOn() && full > room + std::max(1.0f, m.px * 2.0f))
        {
            noteClip(label, full, room);
            const float dots = font()->CalcTextSizeA(sz, FLT_MAX, 0.0f, "...").x;
            while (!up.empty() && capsWidth(up, sz) + dots > room)
            {
                size_t last = up.size() - 1; // a whole character
                while (last > 0 && (static_cast<unsigned char>(up[last]) & 0xC0) == 0x80)
                    --last;
                up.resize(last);
            }
            while (!up.empty() && up.back() == ' ')
                up.pop_back();
            up += "...";
        }
        // a little letter spacing: the capitals one by one
        float x = x0;
        const float ty = y1 - sz * 1.35f;
        const float spacing = sz * 0.06f;
        for (size_t i = 0; i < up.size();)
        {
            const std::string s = utf8At(up, i);
            i += s.size();
            if (!menufit::fitFullOn() && x > x1 - sz) // SA_MENU_FIT_FULL=0: the letters that do not fit are left out
                break;
            dl->AddText(font(), sz, ImVec2(x, ty), p.section, s.c_str());
            x += font()->CalcTextSizeA(sz, FLT_MAX, 0.0f, s.c_str()).x + spacing;
        }
        const float ly = std::round((ty + sz * 0.55f) / m.px) * m.px;
        if (x + sz < x1)
            dl->AddLine(ImVec2(x + sz * 0.6f, ly), ImVec2(x1, ly), withAlpha(p.section, 0.25f), std::max(m.px, 1.0f));
        (void)y0;
    }

    void selected(ImDrawList *dl, float x0, float y0, float x1, float y1)
    {
        const Palette &p = palette();
        const Metrics &m = metrics();
        const float r = snap(m.body * 0.3f);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), withAlpha(p.accent, 0.16f), r);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), withAlpha(p.accent, 0.35f), r, 0, std::max(m.px, 1.0f));
        const float bw = std::max(m.px * 3.0f, snap(m.body * 0.16f));
        dl->AddRectFilled(ImVec2(x0, y0 + r * 0.6f), ImVec2(x0 + bw, y1 - r * 0.6f), p.accent, bw * 0.5f);
    }

    void separator(ImDrawList *dl, float x0, float x1, float y)
    {
        const Metrics &m = metrics();
        const float ly = std::round(y / m.px) * m.px;
        dl->AddLine(ImVec2(x0, ly), ImVec2(x1, ly), palette().separator, std::max(m.px, 1.0f));
    }

    void scrollbar(ImDrawList *dl, float x, float y0, float y1, float first, float shown, float total, float width)
    {
        if (total <= shown || total <= 0.0f || y1 <= y0)
            return;
        const Palette &p = palette();
        const Metrics &m = metrics();
        const float w = width > 0.0f ? width : std::max(m.px * 3.0f, snap(m.body * 0.22f)); // `width`: one a finger pulls
        const float h = y1 - y0;
        dl->AddRectFilled(ImVec2(x - w, y0), ImVec2(x, y1), p.track, w * 0.5f);
        const float th = std::max(h * shown / total, w * 3.0f);
        const float ty = y0 + (h - th) * std::clamp(first / std::max(1.0f, total - shown), 0.0f, 1.0f);
        dl->AddRectFilled(ImVec2(x - w, ty), ImVec2(x, ty + th), p.accent, w * 0.5f);
    }
} // namespace ui::theme
