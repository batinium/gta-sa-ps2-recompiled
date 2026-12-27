// Plain C++ check of the achievement pop-ups' queue, text cut and place (src/ui/achievement_card_core.*, docs/UX_MENUS.md
// "Achievement pop-ups"): no Dear ImGui, no game, no RetroAchievements code. Run by tools/achcards_check.py.
#include "ui/achievement_card_core.h"
#include "game/sa_hudplace.h" // cardZones: San Andreas' HUD as the cards see it

#include <cmath>
#include <cstdio>
#include <string>

using namespace ui::achcard;

static int g_fail = 0;
#define CHECK(c)                                                  \
    do                                                            \
    {                                                             \
        if (!(c))                                                 \
        {                                                         \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);      \
            ++g_fail;                                             \
        }                                                         \
    } while (0)

// a fixed advance: half the size per byte of UTF-8 start (continuation bytes are free)
static float adv(float size, const std::string &s)
{
    int n = 0;
    for (unsigned char c : s)
        n += (c & 0xC0) != 0x80;
    return size * 0.5f * static_cast<float>(n);
}

static Card makeUnlock(const char *t, const char *d, int pts = 10)
{
    Card c{Kind::Unlocked, t, d, pts};
    return c;
}

// runs a queue for `seconds` in 1/60 s steps; the titles seen on show, in order
static std::vector<std::string> run(Queue &q, float seconds, bool visible = true)
{
    std::vector<std::string> seen;
    for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f)
    {
        q.advance(1.0f / 60.0f, visible);
        const Queue::View v = q.view();
        if (v.card && (seen.empty() || seen.back() != v.card->title))
            seen.push_back(v.card->title);
    }
    return seen;
}

static Env makeEnv(float w, float h, float picW, float picH, float fs, bool top = true)
{
    Env e;
    e.screen = {0, 0, w, h};
    e.safe = e.screen;
    const float pw = std::min(w, h * picW / picH), ph = pw * picH / picW;
    const float l = (w - pw) / 2, t = top && h > w ? 0.0f : (h - ph) / 2;
    e.pic = {l, t, l + pw, t + ph};
    e.fs = fs;
    e.hud = gtasa::hudplace::cardZones(e.pic, 2, false, nullptr); // San Andreas' HUD at its places, Screen edges
    return e;
}

int main()
{
    // ---- text ----
    bool cut = false;
    auto l = wrapLines("one two three", 10.0f, 1000.0f, 2, adv, cut);
    CHECK(l.size() == 1 && l[0] == "one two three" && !cut);
    l = wrapLines("alpha beta gamma delta epsilon zeta eta theta", 10.0f, 60.0f, 2, adv, cut); // 12 chars a line
    CHECK(l.size() == 2 && cut);
    CHECK(l.size() == 2 && l[1].size() >= 3 && l[1].compare(l[1].size() - 3, 3, "\xE2\x80\xA6") == 0);
    CHECK(l.size() == 2 && adv(10.0f, l[0]) <= 60.0f && adv(10.0f, l[1]) <= 60.0f);
    CHECK(l.size() == 2 && l[0].find(' ') != std::string::npos); // cut at words
    l = wrapLines("Donaudampfschifffahrtsgesellschaftskapitaen", 10.0f, 60.0f, 3, adv, cut); // a word wider than a line
    CHECK(l.size() == 4 - 1 && cut);
    for (const std::string &s : l)
        CHECK(adv(10.0f, s) <= 60.0f);
    l = wrapLines("Gr\xC3\xBC\xC3\x9F" "e \xC3\xA4\xC3\xB6\xC3\xBC \xC3\xA4\xC3\xB6\xC3\xBC \xC3\xA4\xC3\xB6\xC3\xBC \xC3\xA4\xC3\xB6\xC3\xBC", 10.0f, 30.0f, 4, adv, cut);
    for (const std::string &s : l) // no half UTF-8 sequence: each line is whole characters
        for (size_t i = 0; i < s.size(); ++i)
            CHECK(!((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80 && i == 0));
    l = wrapLines("", 10.0f, 60.0f, 2, adv, cut);
    CHECK(l.empty() && !cut);
    l = wrapLines("exactly two lines here", 10.0f, 60.0f, 2, adv, cut);
    CHECK(!cut || l.size() == 2);

    // ---- the exact locked text ----
    CHECK(std::string(lockedText()) == "Strict eligibility paused achievements for this session");
    CHECK(lockedCard().description == lockedText() && lockedCard().kind == Kind::Locked);
    CHECK(signedInCard("Name", 12, 261).description == "12 of 261 unlocked");
    {
        // the locked text is whole (three lines allowed) on a phone-wide card
        const Layout L = layoutCard(lockedCard(), 16.0f, 330.0f, adv);
        CHECK(!L.cut);
        CHECK(L.descLines.size() <= 3);
    }

    // ---- the queue ----
    {
        Queue q;
        CHECK(q.empty());
        q.advance(0.5f, true);
        CHECK(q.view().card == nullptr); // nothing on show: nothing to draw
        q.push(makeUnlock("A", "a"));
        q.push(makeUnlock("B", "b"));
        q.push(makeUnlock("C", "c"));
        CHECK(q.pending() == 2);
        const std::vector<std::string> seen = run(q, 40.0f);
        CHECK(seen.size() == 3 && seen[0] == "A" && seen[1] == "B" && seen[2] == "C"); // one after another, none dropped
        CHECK(q.empty());
        // one card alone: about five seconds
        Queue one;
        one.push(makeUnlock("Solo", "x"));
        float t = 0;
        while (!one.empty())
            one.advance(1.0f / 60.0f, true), t += 1.0f / 60.0f;
        CHECK(t > 4.8f && t < 5.3f);
        // long queue: shorter each
        CHECK(Queue::timingFor(Kind::Unlocked, 0).life > Queue::timingFor(Kind::Unlocked, 3).life);
        CHECK(Queue::timingFor(Kind::Unlocked, 3).life > Queue::timingFor(Kind::Unlocked, 12).life);
        CHECK(Queue::timingFor(Kind::Unlocked, 50).life >= 1.3f);
        CHECK(Queue::timingFor(Kind::Progress, 0).life < Queue::timingFor(Kind::Unlocked, 0).life);
        // many: 30 cards, all shown, in order
        Queue many;
        for (int i = 0; i < 30; ++i)
            many.push(makeUnlock(("M" + std::to_string(i)).c_str(), "d"));
        const std::vector<std::string> all = run(many, 120.0f);
        CHECK(all.size() == 30);
        bool ordered = all.size() == 30;
        for (size_t i = 0; i < all.size() && ordered; ++i)
            ordered = all[i] == "M" + std::to_string(i);
        CHECK(ordered);
        // hidden: time stands still, no card starts, then it goes on
        Queue h;
        h.push(makeUnlock("H", "d"));
        run(h, 2.0f);
        const float age = h.view().age;
        run(h, 30.0f, false);
        CHECK(h.view().card && h.view().age == age);
        Queue h2;
        h2.push(makeUnlock("H2", "d"));
        run(h2, 30.0f, false);
        CHECK(h2.view().card != nullptr || h2.pending() > 0); // pushed while hidden: it waits (starts on push, time frozen)
        CHECK(h2.view().age == 0.0f);
        // progress replaces progress, waiting or on show
        Queue p;
        p.push(makeUnlock("U1", "d"));
        Card pr;
        pr.kind = Kind::Progress;
        pr.title = "P1";
        p.push(pr);
        pr.title = "P2";
        p.push(pr);
        pr.title = "P3";
        p.push(pr);
        CHECK(p.pending() == 1);
        const std::vector<std::string> ps = run(p, 30.0f);
        CHECK(ps.size() == 2 && ps[0] == "U1" && ps[1] == "P3");
        Queue q2;
        pr.title = "Q1";
        q2.push(pr);
        run(q2, 1.5f);
        pr.title = "Q2";
        q2.push(pr);
        CHECK(q2.pending() == 0 && q2.view().card && q2.view().card->title == "Q2");
        CHECK(q2.view().age <= Queue::timingFor(Kind::Progress, 0).in + 0.001f); // holds again
        // slide and fade: in, in place, out
        Queue s;
        s.push(makeUnlock("S", "d"));
        CHECK(s.view().card && s.view().slide == 0.0f && s.view().alpha == 0.0f);
        run(s, 1.0f);
        CHECK(s.view().slide == 1.0f && s.view().alpha == 1.0f);
        run(s, 3.8f);
        CHECK(s.view().card && s.view().slide < 1.0f && s.view().alpha < 1.0f);
        // a stalled frame does not eat a card
        Queue st;
        st.push(makeUnlock("T", "d"));
        st.advance(30.0f, true);
        CHECK(st.view().card != nullptr);
    }

    // ---- size ----
    {
        const Layout a = layoutCard(makeUnlock("Short", "One line"), 16.0f, 800.0f, adv);
        const Layout b = layoutCard(makeUnlock("A very long title that goes on and on and on and on and on and on and on",
                                           "Eine sehr lange Beschreibung mit Donaudampfschifffahrtsgesellschaftskapitaenspatent und noch viel mehr Wortern darin, "
                                           "die niemals in zwei Zeilen passen werden, wirklich nicht",
                                           1000),
                                    16.0f, 330.0f, adv);
        CHECK(a.w <= 800.0f && b.w <= 330.0f);
        CHECK(b.titleLines.size() <= 2 && b.descLines.size() <= 2 && b.cut);
        CHECK(b.h > a.h);
        CHECK(b.textW > 0 && b.textX + b.textW + b.ptsW + b.pad <= b.w + 0.5f);
        Card pr;
        pr.kind = Kind::Progress;
        pr.title = "Collect things";
        pr.progress = "3 / 10";
        pr.fraction = 0.3f;
        const Layout p = layoutCard(pr, 16.0f, 800.0f, adv);
        CHECK(p.h < a.h && p.w < a.w); // smaller
    }

    // ---- place ----
    {
        // wide window, 16:9 picture, desktop: the top, centred, clear of the HUD
        Env e = makeEnv(1920, 1080, 16, 9, 18);
        const Placed p = arrange(e, makeUnlock("T", "d"), adv);
        CHECK(p.rule == 2);
        CHECK(p.rect.t >= 0 && p.rect.b < 300);
        CHECK(std::fabs((p.rect.l + p.rect.r) / 2 - 960) < 2);
        for (const Rect &z : e.hud)
        {
            const Rect s{e.pic.l + z.l / 640 * e.pic.w(), e.pic.t + z.t / 448 * e.pic.h(), e.pic.l + z.r / 640 * e.pic.w(), e.pic.t + z.b / 448 * e.pic.h()};
            CHECK(!overlaps(s, p.rect));
        }
        // 4:3 window: the free middle of the top is narrow, so under the HUD's top block
        Env e43 = makeEnv(1280, 960, 4, 3, 16);
        const Placed p43 = arrange(e43, makeUnlock("T", "d"), adv);
        CHECK(p43.rule >= 2);
        for (const Rect &z : e43.hud)
        {
            const Rect s{e43.pic.l + z.l / 640 * e43.pic.w(), e43.pic.t + z.t / 448 * e43.pic.h(), e43.pic.l + z.r / 640 * e43.pic.w(), e43.pic.t + z.b / 448 * e43.pic.h()};
            CHECK(p43.rule == 5 || !overlaps(s, p43.rect));
        }
        CHECK(p43.rect.l >= e43.pic.l && p43.rect.r <= e43.pic.r && p43.rect.b <= e43.pic.b);
        // a portrait phone: the picture on top, the card under it
        Env ph = makeEnv(390, 844, 4, 3, 16);
        ph.safe = {0, 47, 390, 810};
        const Placed pp = arrange(ph, makeUnlock("T", "d"), adv);
        CHECK(pp.rule == 1 && pp.rect.t >= ph.pic.b);
        CHECK(pp.rect.l >= 0 && pp.rect.r <= 390 && pp.rect.b <= 810);
        // ... with a touch control under the picture's middle: still clear of it
        ph.blockers.push_back({120, ph.pic.b, 270, ph.pic.b + 200});
        const Placed pb = arrange(ph, makeUnlock("T", "d"), adv);
        for (const Rect &b : ph.blockers)
            CHECK(pb.rule == 5 || !overlaps(b, pb.rect));
        // a notch: the card stays inside the safe area
        Env nt = makeEnv(2400, 1080, 16, 9, 18);
        nt.safe = {120, 0, 2280, 1080};
        const Placed pn = arrange(nt, makeUnlock("T", "d"), adv);
        CHECK(pn.rect.l >= 120 && pn.rect.r <= 2280);
        // the touch top row: below it
        Env tr = makeEnv(1920, 1080, 16, 9, 18);
        tr.topRowBottom = 80;
        CHECK(arrange(tr, makeUnlock("T", "d"), adv).rect.t >= 80);
        // a toast stack at the right edge
        Env ts = makeEnv(1920, 1080, 16, 9, 18);
        ts.blockers.push_back({1300, 300, 1900, 500});
        const Placed pt = arrange(ts, makeUnlock("T", "d"), adv);
        CHECK(pt.rule == 5 || !overlaps(ts.blockers[0], pt.rect));
        // 4K and a 360 px phone: the card always inside the screen
        for (const float w : {360.0f, 640.0f, 3840.0f})
        {
            Env big = makeEnv(w, w * 9 / 16, 16, 9, w / 100.0f + 12);
            big.safe = big.screen;
            const Placed pg = arrange(big, makeUnlock("A long title for a narrow screen", "And a long description for the same narrow screen, two lines"), adv);
            CHECK(pg.rect.l >= 0 && pg.rect.r <= w + 0.5f && pg.rect.t >= 0 && pg.rect.b <= big.screen.b + 0.5f);
        }
        // HUD zones follow the picture: wide picture, edges layout: the zones hug the sides and the middle is free
        Env w2 = makeEnv(2560, 1080, 64, 27, 18);
        const std::vector<Rect> zw = w2.hud;
        CHECK(!zw.empty() && zw[0].l > 500.0f); // the cluster at the right (squeezed toward the right edge)
        CHECK(gtasa::hudplace::cardZones(w2.pic, 0, false, nullptr)[0].l > 400.0f); // keep 4:3: the HUD stays in the middle 4:3 frame
    }
    // ---- the card counter survives a reset (the stale-place bug: 09_touch_16x9 of the first live check) ----
    {
        // The drawing layer decides "this card still has the layout and place worked out for it" from started(). A queue that
        // was dropped (`achcard clear`, popups switched off and on) and restarted its counter at 1 made the next card look like the
        // one already placed, and it kept that card's place: made before the touch overlay was on, so over the touch top row.
        Queue q;
        q.push(makeUnlock("Same title", "same text"));
        q.advance(0.5f, true);
        const uint64_t before = q.started();
        CHECK(before == 1);
        q.reset();
        CHECK(q.empty() && q.view().card == nullptr);
        q.push(makeUnlock("Same title", "same text"));
        q.advance(0.5f, true);
        CHECK(q.started() > before); // a different number: the layer places the card again
        // and the place follows the env it is made for: with the touch row there, the second card is below it
        Env noRow = makeEnv(1920, 1080, 16, 9, 18);
        Env row = noRow;
        row.topRowBottom = 80;
        CHECK(arrange(noRow, makeUnlock("T", "d"), adv).rect.t < 80);
        CHECK(arrange(row, makeUnlock("T", "d"), adv).rect.t >= 80);
    }
    // ---- untrusted text ----
    {
        CHECK(sanitizeText("Plain title", 100) == "Plain title");
        CHECK(sanitizeText("100% done %s %n %d", 100) == "100% done %s %n %d"); // '%' is just a character (drawn unformatted)
        CHECK(sanitizeText("a\x01\x02" "b\x7f" "c", 100) == "abc");               // control characters dropped
        CHECK(sanitizeText("line one\nline\ttwo\r\n  three", 100) == "line one line two three"); // breaks and tabs: one space
        CHECK(sanitizeText(std::string("nul\0inside", 10), 100) == "nulinside");
        CHECK(sanitizeText("a\xC2\x85" "b", 100) == "ab");                            // C1 control (U+0085)
        CHECK(sanitizeText("a\xE2\x80\xAE" "b\xE2\x80\x8B" "c", 100) == "abc");        // a right-to-left override and a zero-width space
        CHECK(sanitizeText("  \xE2\x80\xA8 x  ", 100) == "x");                           // the ends trimmed
        CHECK(sanitizeText("ok \xE2\x9C\x93 \xC3\xA9", 100) == "ok \xE2\x9C\x93 \xC3\xA9");  // real UTF-8 stays
        CHECK(sanitizeText("a\xFF" "b", 100) == "a\xEF\xBF\xBD" "b");                   // a stray byte
        CHECK(sanitizeText("a\xE2\x82", 100) == "a\xEF\xBF\xBD\xEF\xBF\xBD");          // a truncated sequence
        CHECK(sanitizeText("\xC0\xAF", 100) == "\xEF\xBF\xBD\xEF\xBF\xBD");           // an overlong '/'
        CHECK(sanitizeText("\xED\xA0\x80", 100) == "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD"); // a surrogate
        CHECK(sanitizeText("\xF4\x90\x80\x80", 100).find("\xF4") == std::string::npos);    // past U+10FFFF
        // the cut: on a character boundary, with an ellipsis, never more than the limit
        const std::string longText(500, 'x');
        const std::string cutText = sanitizeText(longText, 50);
        CHECK(cutText.size() <= 50 && cutText.size() >= 40 && cutText.substr(cutText.size() - 3) == "\xE2\x80\xA6");
        std::string mb;
        for (int i = 0; i < 100; ++i)
            mb += "\xC3\xA9"; // 100 x e-acute: 200 bytes
        const std::string mbCut = sanitizeText(mb, 51);
        CHECK(mbCut.size() <= 51 && sanitizeText(mbCut, 100) == mbCut); // still valid UTF-8 after the cut
        CHECK(sanitizeText("", 10).empty() && sanitizeText("\x01\x02", 10).empty());
        // a card
        Card c = makeUnlock((std::string("T\x01") + std::string(300, 'y')).c_str(), "d\xFF%s");
        c.progress = "9999999999999999999999999999999";
        c.fraction = 5.0f;
        c.points = -4;
        c.badgeW = 4000;
        c.badgeH = 4000;
        c.badgeRgba.assign(16, 1);
        sanitizeCard(c);
        CHECK(c.title.size() <= kMaxTitleBytes && c.title.find('\x01') == std::string::npos);
        CHECK(c.description == "d\xEF\xBF\xBD%s");
        CHECK(c.progress.size() <= kMaxProgressBytes && c.fraction == 1.0f && c.points == 0);
        CHECK(c.badgeRgba.empty() && c.badgeW == 0);
        Card ok = makeUnlock("T", "d");
        ok.badgeW = ok.badgeH = 2;
        ok.badgeRgba.assign(16, 7);
        sanitizeCard(ok);
        CHECK(ok.badgeRgba.size() == 16 && ok.badgeW == 2); // a good badge is kept
        Card nan = makeUnlock("T", "d");
        nan.fraction = std::nanf("");
        sanitizeCard(nan);
        CHECK(nan.fraction < 0.0f);
    }
    std::printf("achcards check: %d failures\n", g_fail);
    return g_fail ? 1 : 0;
}
