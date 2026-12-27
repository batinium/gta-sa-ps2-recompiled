// See card.h.
#include "core/achievements/card.h"

#include "platform/touch/touch.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/picture_rect.h"
#include "ui/theme.h"
#include "ui/toast.h" // the cards keep clear of the toasts
#include "util/settings_rows.h"

#include "imgui.h"
#include "imgui_internal.h" // RegisterUserTexture: the badge picture (as the Mod Bay cards do)

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace ui::achcard
{
    namespace
    {
        Host g_host; // main thread, set once
        int hudLayout() { return g_host.hudLayout ? g_host.hudLayout() : 0; }

        constexpr int kMaxWaiting = 4000; // a list that long is a bug in the sender: the oldest is not dropped, new ones are

        std::mutex g_mutex;
        std::vector<Card> g_incoming;
        std::atomic<bool> g_hasIncoming{false};
        std::atomic<bool> g_clearRequested{false}; // `achcard clear`: the main thread drops the queue (it owns it)
        Queue g_queue;                 // main thread
        uint64_t g_shownSerial = 0;    // the card the layout / sound were made for
        Placed g_placed;               // its layout and place
        float g_placedFor[6] = {};     // screen w, h, safe l, t, fs, hud layout the place was made for
        int g_lastRule = 0;
        float g_lastRowBottom = 0.0f; // the touch top row's bottom the last placement used (achcard state)
        float g_lastSlide = 0.0f, g_lastAlpha = 0.0f;
        std::string g_lastTitle;
        bool g_lastDrawn = false;

        // the badge picture of the card on show; retired when it ends (a user texture is destroyed by hand: Dear ImGui does not)
        ImTextureData *g_tex = nullptr;
        std::vector<ImTextureData *> g_retired;

        void retireTexture()
        {
            if (!g_tex)
                return;
            g_tex->Status = g_tex->Status == ImTextureStatus_WantCreate ? ImTextureStatus_Destroyed : ImTextureStatus_WantDestroy;
            g_tex->UnusedFrames = 1;
            g_retired.push_back(g_tex);
            g_tex = nullptr;
        }
        // frees what the renderer is done with
        void sweepRetired()
        {
            for (size_t i = 0; i < g_retired.size();)
            {
                ImTextureData *t = g_retired[i];
                if (t->Status == ImTextureStatus_Destroyed)
                {
                    ImGui::UnregisterUserTexture(t);
                    IM_DELETE(t);
                    g_retired.erase(g_retired.begin() + static_cast<long>(i));
                }
                else
                    ++i;
            }
        }
        ImTextureData *badgeTexture(const Card &c)
        {
            if (c.badgeW <= 0 || c.badgeH <= 0 || c.badgeRgba.size() < static_cast<size_t>(c.badgeW) * static_cast<size_t>(c.badgeH) * 4u)
                return nullptr;
            ImTextureData *td = IM_NEW(ImTextureData)();
            td->Create(ImTextureFormat_RGBA32, c.badgeW, c.badgeH);
            std::memcpy(td->Pixels, c.badgeRgba.data(), static_cast<size_t>(c.badgeW) * static_cast<size_t>(c.badgeH) * 4u);
            ImGui::RegisterUserTexture(td);
            return td;
        }

        // ---- the badge's placeholder: a drawn icon of the kind ----
        void drawBadgeIcon(ImDrawList *dl, Kind kind, bool ok, ImVec2 a, ImVec2 b, ImU32 tint, float alpha)
        {
            using namespace ui::theme;
            const Palette &P = palette();
            const float s = b.x - a.x, r = s * 0.2f;
            dl->AddRectFilled(a, b, withAlpha(P.header, alpha), r);
            dl->AddRect(a, b, withAlpha(tint, 0.55f * alpha), r, 0, std::max(1.0f, metrics().px));
            const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const ImU32 col = withAlpha(tint, alpha);
            const float th = std::max(1.5f, s * 0.07f);
            switch (kind)
            {
            case Kind::Unlocked:
            case Kind::Progress:
            {
                // a star
                ImVec2 pts[10];
                for (int i = 0; i < 10; ++i)
                {
                    const float ang = -1.5707963f + static_cast<float>(i) * 0.6283185f;
                    const float rad = s * (i % 2 == 0 ? 0.32f : 0.14f);
                    pts[i] = ImVec2(c.x + std::cos(ang) * rad, c.y + 0.03f * s + std::sin(ang) * rad);
                }
                // a star is not convex: a fan of triangles from the middle
                for (int i = 0; i < 10; ++i)
                {
                    const ImVec2 tri[3] = {c, pts[i], pts[(i + 1) % 10]};
                    dl->AddConvexPolyFilled(tri, 3, col);
                }
                break;
            }
            case Kind::SignedIn:
                dl->AddCircleFilled(ImVec2(c.x, c.y - s * 0.12f), s * 0.14f, col, 20);
                dl->PathArcTo(ImVec2(c.x, c.y + s * 0.34f), s * 0.27f, 3.14159265f, 6.2831853f, 16);
                dl->PathFillConvex(col);
                break;
            case Kind::Locked:
                dl->AddRectFilled(ImVec2(c.x - s * 0.22f, c.y - s * 0.02f), ImVec2(c.x + s * 0.22f, c.y + s * 0.28f), col, s * 0.05f);
                dl->PathArcTo(ImVec2(c.x, c.y - s * 0.04f), s * 0.14f, 3.14159265f, 6.2831853f, 14);
                dl->PathStroke(col, 0, th);
                break;
            case Kind::Connection:
                for (int i = 0; i < 3; ++i) // signal arcs
                {
                    dl->PathArcTo(ImVec2(c.x, c.y + s * 0.2f), s * (0.14f + 0.12f * static_cast<float>(i)), 3.9269908f, 5.4977871f, 12);
                    dl->PathStroke(col, 0, th);
                }
                dl->AddCircleFilled(ImVec2(c.x, c.y + s * 0.2f), th * 0.9f, col, 10);
                if (!ok)
                    dl->AddLine(ImVec2(c.x - s * 0.3f, c.y - s * 0.3f), ImVec2(c.x + s * 0.3f, c.y + s * 0.34f), withAlpha(palette().red, alpha), th);
                break;
            }
        }

        ImU32 accentOf(const Card &c)
        {
            const ui::theme::Palette &P = ui::theme::palette();
            switch (c.kind)
            {
            case Kind::Unlocked: return P.gold;
            case Kind::Progress: return P.accent;
            case Kind::SignedIn: return P.green;
            case Kind::Locked: return P.red;
            case Kind::Connection: return c.ok ? P.green : P.red;
            }
            return P.accent;
        }

        // ---- the places the card keeps clear of ----
        Env cardEnv(float fs)
        {
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const ui::theme::Metrics &m = ui::theme::metrics();
            Env e;
            e.screen = {vp->Pos.x, vp->Pos.y, vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y};
            e.safe = {m.x0, m.y0, m.x1, m.y1};
            e.fs = fs;
            e.pic = ui::pictureRect();
            touch::KeepOut ko;
            if (touch::hudKeepOut(ko))
                for (const touch::KeepOut::Rect &b : ko.boxes)
                    e.blockers.push_back({b.l + vp->Pos.x, b.t + vp->Pos.y, b.r + vp->Pos.x, b.b + vp->Pos.y});
            e.topRowBottom = touch::topRowReserve() + (vp->Pos.y > 0 ? vp->Pos.y : 0.0f);
            g_lastRowBottom = e.topRowBottom;
            if (g_host.hudZones)
                e.hud = g_host.hudZones(e.pic);
            float l, t, r, b;
            if (ui::toast::rect(l, t, r, b))
                e.blockers.push_back({l, t, r, b});
            return e;
        }
    }

    namespace
    {
        // the card's own words in the menu language; a title and description from the website stay as they are
        Card inMenuLanguage(const Card &card)
        {
            static const char *const heads[] = {TR_NOOP("Achievement unlocked"), TR_NOOP("Achievement progress"), TR_NOOP("Signed in"), TR_NOOP("Achievements off"), TR_NOOP("Achievements")}; // = cardHeading()
            Card c = card;
            c.head = gametext::trs(heads[static_cast<size_t>(c.kind)]);
            c.pointsWord = gametext::tr("points");
            if (c.kind == Kind::SignedIn && c.unlocked >= 0)
                c.description = gametext::trf("{0} of {1} unlocked", {std::to_string(c.unlocked), std::to_string(c.total)});
            else if (c.kind == Kind::Locked)
                c.description = gametext::tr("Strict eligibility paused achievements for this session"); // = lockedText()
            else if (c.kind == Kind::Connection)
                c.title = gametext::tr(c.ok ? "Back online" : "Connection lost");
            return c;
        }
    }

    void setCardHost(const Host &host) { g_host = host; }
    bool hasSound() { return g_host.unlockSound != nullptr; }
    bool popupsOn() { return settings::value("ui.achievement_popups") != 0; }
    bool soundOn() { return g_host.unlockSound && settings::value("audio.achievement_sound") != 0; }

    void push(Card card) // dup-ok: the public entry point named in the brief (a free function; Queue::push is the core's)
    {
        sanitizeCard(card); // the text came from a website: safe before it waits in the list (any thread)
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_incoming.size() < static_cast<size_t>(kMaxWaiting))
            g_incoming.push_back(std::move(card));
        g_hasIncoming.store(true, std::memory_order_release);
    }

    void draw()
    {
        if (!g_hasIncoming.load(std::memory_order_acquire) && !g_clearRequested.load(std::memory_order_acquire) && g_queue.empty() && g_retired.empty() &&
            !g_tex)
            return; // nothing to show: a flag test per frame
        sweepRetired();
        if (g_clearRequested.exchange(false))
        {
            g_queue.reset(); // keeps the card counter going: the next card is placed afresh (see Queue::reset)
            retireTexture();
            g_shownSerial = 0;
        }
        if (g_hasIncoming.load(std::memory_order_acquire))
        {
            std::vector<Card> in;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                in.swap(g_incoming);
                g_hasIncoming.store(false, std::memory_order_release);
            }
            if (popupsOn())
                for (Card &c : in)
                    g_queue.push(std::move(c));
        }
        if (!popupsOn())
        {
            g_queue.reset();
            retireTexture();
            g_lastDrawn = false;
            return;
        }
        if (g_queue.empty())
        {
            retireTexture();
            g_shownSerial = 0;
            g_lastDrawn = false;
            return;
        }
        // the picture is hidden (pause menu, loading, a fade to black): the card waits where it is
        const bool covered = g_host.pictureCovered && g_host.pictureCovered();
        g_queue.advance(ImGui::GetIO().DeltaTime, !covered);
        const Queue::View v = g_queue.view();
        g_lastDrawn = false;
        if (!v.card)
            return;
        if (covered)
            return;

        using namespace ui::theme;
        const Metrics &m = metrics();
        const Palette &P = palette();
        ImFont *font = ImGui::GetFont();
        const float fs = bodySize(1.0f);
        const Measure measure = [font](float size, const std::string &s) { return font->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str()).x; };

        // the card's layout and place, once per card and screen
        const float key[6] = {m.x1 - m.x0, m.y1 - m.y0, m.x0, m.y0, fs, static_cast<float>(hudLayout())};
        // a Progress card replaced on show: its numbers changed; another menu language: other words
        const std::string signature = v.card->title + "\x1f" + v.card->progress + "\x1f" + gametext::codeInUse();
        // the touch controls' top row came up while the card stands there: it moves under it
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        const float row = touch::topRowReserve() + (vp->Pos.y > 0 ? vp->Pos.y : 0.0f);
        const bool rowOnCard = row > g_lastRowBottom && g_placed.rect.t < row;
        if (g_shownSerial != g_queue.started() || rowOnCard || std::memcmp(key, g_placedFor, sizeof key) != 0 || g_lastTitle != signature)
        {
            const bool newCard = g_shownSerial != g_queue.started();
            g_placed = arrange(cardEnv(fs), inMenuLanguage(*v.card), measure);
            std::memcpy(g_placedFor, key, sizeof key);
            g_lastTitle = signature;
            if (newCard)
            {
                g_shownSerial = g_queue.started();
                retireTexture();
                g_tex = badgeTexture(*v.card);
                if (v.card->kind == Kind::Unlocked && soundOn() && g_host.unlockSound)
                    g_host.unlockSound();
            }
        }
        const Placed &pl = g_placed;
        const Layout &L = pl.layout;
        const Card &c = *v.card;
        const std::string &pointsWord = gametext::tr("points");
        g_lastRule = pl.rule;
        g_lastSlide = v.slide;
        g_lastAlpha = v.alpha;

        // slides in from the nearer screen edge and fades
        const float margin = std::round(0.6f * fs);
        const bool fromTop = (pl.rect.t + pl.rect.b) * 0.5f < (m.y0 + m.y1) * 0.5f;
        const float dy = (fromTop ? -1.0f : 1.0f) * (1.0f - v.slide) * (L.h + margin) * 0.6f;
        const float a = v.alpha;
        const float x0 = std::round(pl.rect.l), y0 = std::round(pl.rect.t + dy), x1 = x0 + L.w, y1 = y0 + L.h;
        const float r = snap(fs * 0.4f), px = m.px;
        const ImU32 accent = accentOf(c);
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(ImVec2(x0, y0 + fs * 0.1f), ImVec2(x1, y1 + fs * 0.2f), rgba(0, 0, 0, 0.3f * a), r);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), withAlpha(P.panel, 0.95f * a), r);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), withAlpha(P.edge, a), r, 0, std::max(1.0f, px));
        const float bar = std::max(3.0f * px, snap(fs * 0.16f));
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + bar, y1), withAlpha(accent, a), r, ImDrawFlags_RoundCornersLeft);

        // the badge
        const float bx = x0 + L.pad + bar * 0.5f, by = y0 + (L.h - L.badge) * 0.5f;
        if (g_tex && g_tex->Status != ImTextureStatus_Destroyed)
            dl->AddImageRounded(g_tex->GetTexRef(), ImVec2(bx, by), ImVec2(bx + L.badge, by + L.badge), ImVec2(0, 0), ImVec2(1, 1), rgba(255, 255, 255, a),
                                L.badge * 0.2f);
        else
            drawBadgeIcon(dl, c.kind, c.ok, ImVec2(bx, by), ImVec2(bx + L.badge, by + L.badge), accent, a);

        // the text column, centred on the card
        float th = 0.0f;
        if (!L.head.empty())
            th += L.lineH[0] + std::round(fs * 0.08f);
        th += L.lineH[1] * static_cast<float>(L.titleLines.size()) + L.lineH[2] * static_cast<float>(L.descLines.size());
        if (L.progress && L.barH > 0.0f)
            th += std::round(fs * 0.25f) + L.barH;
        float ty = y0 + (L.h - th) * 0.5f;
        const float tx = x0 + L.textX + bar * 0.5f;
        if (!L.head.empty())
        {
            dl->AddText(font, L.headSize, ImVec2(tx, ty + (L.lineH[0] - L.headSize) * 0.15f), withAlpha(accent, a), L.head.c_str());
            ty += L.lineH[0] + std::round(fs * 0.08f);
        }
        const float titleTop = ty;
        for (const std::string &ln : L.titleLines)
        {
            bold(dl, L.titleSize, tx, ty, withAlpha(P.text, a), ln.c_str());
            ty += L.lineH[1];
        }
        for (const std::string &ln : L.descLines)
        {
            dl->AddText(font, L.descSize, ImVec2(tx, ty), withAlpha(c.kind == Kind::Locked ? P.text : P.dim, a), ln.c_str());
            ty += L.lineH[2];
        }
        if (L.progress && L.barH > 0.0f)
        {
            const float by0 = ty + std::round(fs * 0.25f) - std::round(fs * 0.1f), bw = L.textW;
            dl->AddRectFilled(ImVec2(tx, by0), ImVec2(tx + bw, by0 + L.barH), withAlpha(P.track, a), L.barH * 0.5f);
            dl->AddRectFilled(ImVec2(tx, by0), ImVec2(tx + bw * std::clamp(c.fraction, 0.0f, 1.0f), by0 + L.barH), withAlpha(accent, a), L.barH * 0.5f);
        }
        // points / the counter at the right
        if (L.ptsW > 0.0f)
        {
            const float rx = x1 - L.pad;
            if (L.progress)
            {
                const float w = measure(L.descSize, c.progress);
                dl->AddText(font, L.descSize, ImVec2(rx - w, titleTop + (L.lineH[1] - L.descSize) * 0.5f), withAlpha(P.text, a), c.progress.c_str());
            }
            else
            {
                const std::string pts = std::to_string(c.points);
                const float ps = L.titleSize * 1.15f, lw = measure(L.headSize, pointsWord), nw = measure(ps, pts);
                const float blockH = ps * 1.2f + L.lineH[0];
                const float py = y0 + (L.h - blockH) * 0.5f;
                bold(dl, ps, rx - lw * 0.5f - nw * 0.5f, py, withAlpha(P.gold, a), pts.c_str());
                dl->AddText(font, L.headSize, ImVec2(rx - lw, py + ps * 1.2f), withAlpha(P.dim, a), pointsWord.c_str());
            }
        }
        g_lastDrawn = true;
    }

    // ---- settings ----
    void registerSettings()
    {
        // hidden: the Achievements page has them; the keys are saved and the environment works
        const settings::Rows menus{"Display", "Menus"};
        settings::Spec s = menus.spec("ui.achievement_popups", "Achievement pop-ups",
                                      "Shows a card when an achievement is unlocked, its progress moves, you sign in or cheats turn achievements off.",
                                      settings::Type::Toggle, 1, "SA_ACH_POPUPS");
        s.hidden = true;
        settings::add(s);
        if (!g_host.unlockSound)
            return;
        settings::Spec t = menus.spec("audio.achievement_sound", "Pop-up sound", "A short game sound when an achievement is unlocked.", settings::Type::Toggle, 1,
                                      "SA_ACH_SOUND");
        t.hidden = true;
        settings::add(t);
    }

    // ---- control channel ----
    void install()
    {
        ps2control::addCommand("achcard", [](const std::string &args, ps2control::Reply reply) {
            char verb[16] = {}, what[16] = {};
            std::sscanf(args.c_str(), "%15s %15s", verb, what);
            auto is = [](const char *a, const char *b) { return std::strcmp(a, b) == 0; };
            if (is(verb, "state"))
            {
                const Queue::View v = g_queue.view();
                char buf[400];
                std::snprintf(buf, sizeof buf, "ok enabled=%d sound=%d active=%d pending=%zu drawn=%d started=%llu title=%s slide=%.2f alpha=%.2f rule=%d rect=%.0f,%.0f,%.0f,%.0f rowused=%.0f rownow=%.0f",
                              popupsOn() ? 1 : 0, soundOn() ? 1 : 0, v.card ? 1 : 0, g_queue.pending(), g_lastDrawn ? 1 : 0,
                              static_cast<unsigned long long>(g_queue.started()), v.card ? v.card->title.c_str() : "-", g_lastSlide, g_lastAlpha, g_lastRule,
                              g_placed.rect.l, g_placed.rect.t, g_placed.rect.r, g_placed.rect.b, g_lastRowBottom, touch::topRowReserve());
                return reply(buf);
            }
            if (is(verb, "clear"))
            {
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_incoming.clear();
                }
                g_clearRequested.store(true, std::memory_order_release); // the main thread does the rest
                return reply("ok");
            }
            if (!is(verb, "demo"))
                return reply("error usage: achcard demo unlock|progress|signedin|locked|offline|online|many|long|badge | achcard state | achcard clear");
            if (!popupsOn())
                return reply("error achievement pop-ups are off (ui.achievement_popups)");
            auto unlock = [](int i, const char *title, const char *desc, int pts) {
                Card c;
                c.kind = Kind::Unlocked;
                c.title = i > 0 ? std::string(title) + " " + std::to_string(i) : title;
                c.description = desc;
                c.points = pts;
                return c;
            };
            if (is(what, "unlock"))
                push(unlock(0, "Test achievement", "A made-up description that is long enough to need two lines in the card.", 10));
            else if (is(what, "long"))
                push(unlock(0, "Hochgeschwindigkeitsverfolgungsjagd bestanden mit allen Sternen",
                            "Eine sehr lange erfundene Beschreibung mit Donaudampfschifffahrtsgesellschaftskapitaenspatent, die in keinem Fall in zwei "
                            "Zeilen passt und deshalb sauber abgeschnitten werden muss.",
                            250));
            else if (is(what, "badge"))
            {
                Card c = unlock(0, "Test badge", "A made-up picture: a gradient with a ring.", 25);
                c.badgeW = c.badgeH = 64;
                c.badgeRgba.resize(64 * 64 * 4);
                for (int y = 0; y < 64; ++y)
                    for (int x = 0; x < 64; ++x)
                    {
                        const float dx = static_cast<float>(x) - 31.5f, dy = static_cast<float>(y) - 31.5f, d = std::sqrt(dx * dx + dy * dy);
                        uint8_t *p = &c.badgeRgba[static_cast<size_t>(y * 64 + x) * 4];
                        const bool ring = d > 20.0f && d < 26.0f;
                        p[0] = ring ? 250 : static_cast<uint8_t>(40 + x * 3);
                        p[1] = ring ? 230 : static_cast<uint8_t>(90 + y * 2);
                        p[2] = ring ? 120 : 200;
                        p[3] = 255;
                    }
                push(std::move(c));
            }
            else if (is(what, "progress"))
            {
                Card c;
                c.kind = Kind::Progress;
                c.title = "Test counter";
                c.progress = "3 / 10";
                c.fraction = 0.3f;
                push(std::move(c));
            }
            else if (is(what, "signedin"))
                push(signedInCard("Test player", 12, 261));
            else if (is(what, "locked"))
                push(lockedCard());
            else if (is(what, "offline"))
                push(connectionCard(false));
            else if (is(what, "online"))
                push(connectionCard(true));
            else if (is(what, "many"))
                for (int i = 1; i <= 8; ++i)
                    push(unlock(i, "Test achievement", "A made-up description.", i * 5));
            else
                return reply("error usage: achcard demo unlock|progress|signedin|locked|offline|online|many|long|badge");
            reply("ok");
        });
    }
}
