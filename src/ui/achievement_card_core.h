// [sa] Achievement pop-ups, the plain C++ half (no Dear ImGui, no game, no RetroAchievements code; checked on a computer by
// tests/achcards via tools/achcards_check.py). What a card says (Card), the queue that shows them one after another
// (Queue), how its text wraps and cuts (wrapLines), how big it is (layoutCard) and where it sits clear of the game's HUD,
// the touch controls and the toasts (place). The drawing is San Andreas' core/achievements/card.h; docs/UX_MENUS.md "Achievement pop-ups".
//
// Units: pixels of the Dear ImGui screen. `fs` is the body text size of the menus (ui::theme::metrics().body, already times
// the Menu size setting), so every size here scales with the same setting as the menus and the toasts.
#pragma once

#include "ui/rect.h" // Rect, overlaps: San Andreas' HUD boxes (game/sa_hudplace.h) are the same type

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ui::achcard
{
    enum class Kind
    {
        Unlocked,   // "Achievement unlocked": badge, title, description, points
        Progress,   // a counter moved ("3 / 10"): small and short; a newer one replaces an older one
        SignedIn,   // signed in: "12 of 261 unlocked"
        Locked,     // cheats used: achievements are off until the game is restarted
        Connection, // the connection to the server was lost / is back (`ok`)
    };

    struct Card
    {
        Kind kind = Kind::Unlocked;
        std::string title, description;
        int points = 0;                 // Unlocked: shown at the right when > 0
        std::vector<uint8_t> badgeRgba; // badgeW x badgeH RGBA8, or empty: a drawn placeholder
        int badgeW = 0, badgeH = 0;
        std::string progress;           // Progress: "3 / 10", shown at the right
        float fraction = -1.0f;         // Progress: 0..1 for the bar, < 0 none
        bool ok = true;                 // Connection: true = back, false = lost (the colour of the stripe)
        int unlocked = -1, total = 0;   // SignedIn: the two numbers of the description
        std::string head;               // the heading when it is not cardHeading()'s (another menu language)
        std::string pointsWord = "points"; // the word under the points
    };

    // ---- untrusted text (an achievement's title / description, a user name, a counter: all come from a website) ----
    // `text` made safe to draw: invalid UTF-8 (a stray or truncated byte, an overlong form, a surrogate, past U+10FFFF) becomes U+FFFD
    // for each bad byte; control characters (C0, DEL, C1, NUL) and the line / paragraph separators and the invisible direction and
    // zero-width marks (U+200B..200F, 202A..202E, 2066..2069, FEFF, 061C) are dropped, tabs and line breaks become one space; runs of
    // spaces collapse, the ends are trimmed. At most `maxBytes` of UTF-8: a longer text is cut on a character boundary and ends with an
    // ellipsis (U+2026). A '%' stays a '%' (the cards draw text unformatted). The result never holds a NUL.
    std::string sanitizeText(const std::string &text, size_t maxBytes);
    // The limits of each card text (bytes), applied by sanitizeCard() (and so by push()).
    constexpr size_t kMaxTitleBytes = 160, kMaxDescriptionBytes = 400, kMaxProgressBytes = 24;
    // The card's texts through sanitizeText with the limits above; the badge is kept only when its size and data agree (and are at most 256 x 256).
    void sanitizeCard(Card &card);

    // The exact text of the locked card (the achievements core and this layer agree on one string).
    inline const char *lockedText() { return "Strict eligibility paused achievements for this session"; }
    // Ready cards for the kinds the achievements core does not fill itself.
    Card lockedCard();
    Card signedInCard(const std::string &user, int unlocked, int total);
    Card connectionCard(bool back);
    // The small heading above the title ("Achievement unlocked").
    const char *cardHeading(Kind kind);

    using Rect = ::ui::Rect; // l, t, r, b; w(), h(), valid(); overlaps(a, b)
    using ::ui::overlaps;

    // ---- text ----
    // The width of `s` set at `size` (one line); the drawing side measures with the font, the tests with a fixed advance.
    using Measure = std::function<float(float size, const std::string &s)>;
    // `text` wrapped to `maxW` in at most `maxLines` lines at `size`: breaks at spaces (a word wider than a line is cut by
    // characters, never inside a UTF-8 sequence); what does not fit ends the last line with an ellipsis (U+2026, `cut` true). Empty text: none.
    std::vector<std::string> wrapLines(const std::string &text, float size, float maxW, int maxLines, const Measure &measure, bool &cut);

    // ---- the queue ----
    // One card at a time, one after another, never dropped. A long queue shows each card for less time (and slides faster).
    // A Progress card replaces an older Progress card (waiting, or the one on show: it keeps its place and its hold starts again).
    class Queue
    {
    public:
        void push(Card card);
        // `visible` false (a full-screen menu, a loading screen or a fade hides the picture): time stands still, no card starts.
        void advance(float dt, bool visible);
        // Drops every card, the one on show too. started() does NOT go back to 0: the drawing layer keys the layout and the place it
        // worked out for a card by started(), so a counter that restarted (a new Queue after `achcard clear`, or after the setting was
        // switched off and on) made the next card look like the one already placed and it kept that card's place.
        void reset();
        bool empty() const { return !m_active && m_pending.empty(); }
        size_t pending() const { return m_pending.size(); }
        uint64_t started() const { return m_started; } // cards begun so far (a replaced Progress card does not count): the card on show is number `started()`
        struct View
        {
            const Card *card = nullptr; // nullptr: nothing on show now
            float slide = 0.0f;         // 0 off screen .. 1 in place
            float alpha = 0.0f;         // 0 .. 1
            float age = 0.0f, life = 0.0f;
        };
        View view() const;
        // The time a card of `kind` is on show, and the slide-in / slide-out times, when `waiting` cards are behind it.
        struct Timing
        {
            float life = 5.0f, in = 0.35f, out = 0.5f;
        };
        static Timing timingFor(Kind kind, size_t waiting);

    private:
        void start();
        std::vector<Card> m_pending; // front = next (a vector: the queue is short and a Progress card removes from the middle)
        Card m_card;
        bool m_active = false;
        float m_age = 0.0f, m_gap = 0.0f;
        uint64_t m_started = 0;
        Timing m_timing;
    };

    // ---- size ----
    struct Layout
    {
        float w = 0.0f, h = 0.0f;
        float pad = 0.0f;
        float badge = 0.0f;           // the badge's side (0: none)
        float headSize = 0.0f, titleSize = 0.0f, descSize = 0.0f;
        float textX = 0.0f, textW = 0.0f; // the text column, from the card's left edge
        float ptsW = 0.0f;            // the points column at the right (0: none)
        float lineH[3] = {};          // heading / title / description line height
        std::string head;
        std::vector<std::string> titleLines, descLines;
        bool cut = false;             // a title or description was cut
        bool progress = false;        // the small card with the bar
        float barH = 0.0f;
    };
    // The card's size when drawn with body size `fs` in at most `availW` pixels across.
    Layout layoutCard(const Card &card, float fs, float availW, const Measure &measure);

    // ---- place ----
    // What the card keeps clear of. `pic` is the game's picture on the screen, `safe` the safe area (notches), `blockers`
    // the touch controls, the toasts and the like (screen pixels). `hud`: the game's own HUD, from the game.
    struct Env
    {
        Rect screen, safe, pic;
        float topRowBottom = 0.0f; // the touch controls' top row ends here (0: not shown)
        float fs = 16.0f;
        // The game's HUD as rectangles in the picture's 640 x 448 units (they follow the picture), filled by the game (San Andreas:
        // hudplace::cardZones, the cluster, radar, help box, mission timers and subtitles); empty: nothing of the HUD to keep clear of.
        std::vector<Rect> hud;
        std::vector<Rect> blockers;
    };
    // Where a card of w x h goes. In a band of the screen outside the game's picture when there is room (a portrait phone: under
    // the picture), else inside the picture's top, in the first place clear of the HUD zones and `blockers` (the top, then under
    // each HUD zone). False: no clear place for this size. `rule`: 1 outside the picture, 2 at the top, 3 under a zone.
    bool tryPlace(const Env &env, float w, float h, Rect &out, int *rule = nullptr, bool topOnly = false);
    // The card laid out and placed: at the top (rules 1, 2) at the full width, then narrower (text wraps more); only then under a HUD
    // zone (rule 3), full width first; at last the top centre, over the HUD, when nothing is clear (tiny windows). `topOnly` of
    // tryPlace: rules 1 and 2 only.
    struct Placed
    {
        Layout layout;
        Rect rect;
        int rule = 0; // tryPlace's; 4 a narrow card at the top, 5 nothing clear
    };
    Placed arrange(const Env &env, const Card &card, const Measure &measure);
    // The card's rect for a given slide (the card comes in from the top: its rect moves up by (1 - slide) of its height + margin).
    float slideOffset(float slide, float h, float margin);
    float ease(float t); // ease-out cubic of t in 0..1
}
