// [sa] See ask_card.h.
#include "ui/ask_card.h"

#include "core/input/prompt_device.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/settings_menu.h"
#include "ui/theme.h"
#include "util/clock.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cstdio>
#include <mutex>
#include <optional>

namespace ui::askcard
{
    namespace
    {
        constexpr uint16_t kYes = 0x0020u, kNo = 0x0080u; // the report's D-pad right / left
        constexpr double kFade = 0.25, kHold = 0.8, kBigFor = 30.0; // a held pad button; a card that stays, before it shrinks

        std::mutex g_mutex;
        std::optional<Ask> g_incoming;        // under g_mutex
        std::optional<std::string> g_newText; // under g_mutex: for the card that is up
        std::atomic<uint32_t> g_owner{0};     // of the card that is up
        std::atomic<bool> g_news{false}, g_up{false}, g_hide{false}, g_leads{false};
        std::atomic<int> g_padAnswer{0};      // 1 yes, 2 no, from the game thread
        std::atomic<int> g_askKey{0};         // the card's own yes key (Ask::key) while a question is up, for takesKey()
        std::atomic<bool> g_question{false};  // a card with buttons is up and not waiting behind a menu: it owns Y, N, Enter, Backspace

        // main thread
        Ask g_ask;
        double g_left = 0.0, g_last = 0.0;    // seconds it still shows
        struct Box
        {
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            bool has(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
        } g_box[2];                           // yes, no
        uint64_t g_finger = 0;
        int g_fingerOn = -1;                  // the button g_finger went down on

        Host g_host;
        bool menuOver() { return ui::settingsMenuBlocksInput() || (g_host.menuOpen && g_host.menuOpen()) || ps2control::gameInputBlocked(); }
        bool fadeOver() { return g_host.pictureCovered && g_host.pictureCovered(); }

        // The keys of a question's answers. Y and Enter are yes, N and Backspace no (Esc is the pause menu's, and stays it); the
        // quick load key (Ask::key) is yes as well. A card that only leads somewhere keeps just its one key.
        // [shared] KEYLAYOUT: Y and N by their letter, the keys that type them in the player's layout (German QWERTZ: the
        // key at US "Z" is Y); the US keys when no layout is known
        int yesLetter()
        {
            const int k = platform::keyTyping(U'y');
            return k ? k : platform::KEY_Y;
        }
        int noLetter()
        {
            const int k = platform::keyTyping(U'n');
            return k ? k : platform::KEY_N;
        }
        bool isYesKey(int k) { return k == yesLetter() || k == platform::KEY_ENTER || k == platform::KEY_KP_ENTER; }
        bool isNoKey(int k) { return k == noLetter() || k == platform::KEY_BACKSPACE; }

        void takeAnswer(bool yes, bool late = false)
        {
            g_up = false;
            g_question = false;
            g_askKey = 0;
            g_left = 0.0;
            const auto then = yes ? std::move(g_ask.onYes) : late ? nullptr : std::move(g_ask.onNo);
            g_ask.onYes = g_ask.onNo = nullptr;
            std::fprintf(stderr, "[askcard] %s\n", yes ? "yes" : late ? "no (time is up)" : "no");
            if (then)
                then();
        }

        void answerBox(ImDrawList *dl, const Box &b, const std::string &label, const std::string &cap, float fs, float alpha, bool main)
        {
            const theme::Palette &P = theme::palette();
            ImFont *font = ImGui::GetFont();
            const float r = theme::snap(fs * 0.35f), small = theme::snap(fs * 0.82f);
            dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), theme::withAlpha(main ? P.accent : P.control, alpha), r);
            dl->AddRect(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), theme::withAlpha(P.controlLine, alpha), r);
            const ImVec2 ls = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label.c_str()), cs = font->CalcTextSizeA(small, FLT_MAX, 0.0f, cap.c_str());
            const float gap = cap.empty() ? 0.0f : fs * 0.6f, all = ls.x + gap + (cap.empty() ? 0.0f : cs.x), mid = (b.y0 + b.y1) * 0.5f;
            const ImU32 ink = main ? P.onAccent : P.text;
            float x = (b.x0 + b.x1 - all) * 0.5f;
            dl->AddText(font, fs, ImVec2(x, mid - ls.y * 0.5f), theme::withAlpha(ink, alpha), label.c_str());
            if (!cap.empty())
                dl->AddText(font, small, ImVec2(x + ls.x + gap, mid - cs.y * 0.5f), theme::withAlpha(ink, alpha * 0.7f), cap.c_str());
        }
    }

    void showCard(Ask ask)
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_incoming = std::move(ask);
        g_hide = false;
        g_news = true;
    }
    void showLead(std::string title, const char *text, const char *textPad, const char *textTouch, std::function<void()> onYes)
    {
        Ask ask;
        ask.title = std::move(title);
        ask.text = text, ask.textPad = textPad, ask.textTouch = textTouch;
        ask.key = yesLetter(), ask.leads = ask.stays = true, ask.seconds = 3600.0;
        ask.onYes = std::move(onYes);
        showCard(std::move(ask));
    }
    void hideCard(uint32_t owner)
    {
        std::lock_guard<std::mutex> l(g_mutex);
        if (g_incoming && g_incoming->owner == owner)
        {
            g_incoming.reset();
            g_news = false;
        }
        if (g_owner == owner)
            g_hide = true;
    }
    bool cardUp() { return g_up || g_news; }
    uint32_t cardOwner()
    {
        std::lock_guard<std::mutex> l(g_mutex);
        return g_incoming ? g_incoming->owner : g_up && !g_hide ? g_owner.load() : kNoCard;
    }
    bool cardLeads()
    {
        std::lock_guard<std::mutex> l(g_mutex);
        return g_incoming ? g_incoming->leads : g_up && g_leads;
    }
    void tellCard(uint32_t owner, const std::string &text)
    {
        std::lock_guard<std::mutex> l(g_mutex);
        if (g_incoming && g_incoming->owner == owner)
            g_incoming->text = text;
        else if (g_up && g_owner == owner)
            g_newText = text;
    }
    bool takesKey(int key)
    {
        return key > 0 && g_up && g_question && (isYesKey(key) || isNoKey(key) || key == g_askKey); // a lead leaves every key to the game
    }
    bool answerYes()
    {
        if (!g_up || g_leads || g_left <= 0.0 || g_owner)
            return false;
        takeAnswer(!isNoKey(g_askKey)); // a quick load key that was bound to N or Backspace answers no, as those keys do
        return true;
    }

    void takePad(uint16_t &btns)
    {
        static uint16_t before = 0, mine = 0; // pressed at the last poll; taken from the game until let go
        const uint16_t now = static_cast<uint16_t>(~btns) & (kYes | kNo);
        static double since = 0.0; // a lead's button, pressed while it was up
        if (!g_up || !g_leads || menuOver() || !(now & kYes))
            since = 0.0;
        else if (!(before & kYes))
            since = sa_clock::nowSeconds();
        else if (since > 0.0 && sa_clock::nowSeconds() - since >= kHold)
            since = 0.0, g_padAnswer = 1;
        if (g_up && !g_leads && !menuOver())
        {
            const uint16_t fresh = static_cast<uint16_t>(now & ~before);
            mine |= fresh;
            if (fresh)
                g_padAnswer = fresh & kYes ? 1 : 2;
        }
        mine &= now;
        before = now;
        btns |= mine;
    }

    bool cardFinger(const touch::Finger &f)
    {
        if (f.phase == touch::Phase::Down)
        {
            if (!g_up || g_fingerOn >= 0)
                return false;
            for (int i = 0; i < 2; ++i)
                if (g_box[i].has(f.x, f.y))
                    return g_finger = f.id, g_fingerOn = i, true;
            return false;
        }
        if (g_fingerOn < 0 || f.id != g_finger)
            return false;
        if (f.phase == touch::Phase::Move)
            return true;
        const int on = std::exchange(g_fingerOn, -1);
        if (f.phase == touch::Phase::Up && g_up && g_box[on].has(f.x, f.y))
            takeAnswer(on == 0);
        return true;
    }

    void install(Host host)
    {
        g_host = host;
        touch::setCardFinger(&cardFinger);
        ps2control::addCommand("askcard", [](const std::string &args, ps2control::Reply reply) {
            if (args == "demo")
            {
                Ask a;
                a.title = "Mission failed", a.text = "Go back to before it and try again?", a.yes = "Try again", a.no = "No";
                a.key = settings::value("controls.quickload_key"); // as the real one has it
                showCard(a);
                return reply("ok");
            }
            const ImVec2 s = ImGui::GetMainViewport()->Size;
            char buf[200];
            const auto mid = [&](int i, bool y) { return y ? (g_box[i].y0 + g_box[i].y1) * 0.5f / std::max(1.0f, s.y) : (g_box[i].x0 + g_box[i].x1) * 0.5f / std::max(1.0f, s.x); };
            std::snprintf(buf, sizeof buf, "ok up=%d leads=%d left=%.1f yes=%.4f,%.4f no=%.4f,%.4f", g_up ? 1 : 0, g_leads ? 1 : 0, g_left, mid(0, false), mid(0, true), mid(1, false), mid(1, true));
            reply(buf);
        });
    }

    void draw()
    {
        const double t = sa_clock::nowSeconds();
        if (g_hide.exchange(false)) // before the next one comes: it was the old one's
            g_up = false;
        if (g_news.exchange(false))
        {
            std::lock_guard<std::mutex> l(g_mutex);
            if (g_incoming)
            {
                g_ask = std::move(*g_incoming);
                g_incoming.reset();
                g_newText.reset();
                g_owner = g_ask.owner;
                g_left = g_ask.seconds, g_last = t;
                g_padAnswer = 0;
                g_leads = g_ask.leads;
                g_askKey = g_ask.key;
                g_up = true;
            }
        }
        if (!g_up)
            return;
        if (g_ask.owner)
            if (std::lock_guard<std::mutex> l(g_mutex); g_newText)
                g_ask.text = std::move(*g_newText), g_newText.reset();
        const double passed = t - std::exchange(g_last, t);
        if (menuOver() || fadeOver()) // a menu or a fade: it waits, and takes nothing
        {
            g_box[0] = g_box[1] = {};
            g_padAnswer = 0;
            g_question = false;
            return;
        }
        g_question = !g_ask.leads;
        if ((g_left -= passed) <= 0.0)
            return takeAnswer(false, true);
        if (const int pad = g_padAnswer.exchange(0))
            return takeAnswer(pad == 1);
        const auto pressed = [](int k) { return k > 0 && (platform::keyPressed(k) || ps2control::keyPressed(k)); };
        if (g_ask.leads && pressed(g_ask.key))
            return takeAnswer(true);
        if (!g_ask.leads) // a question: Y, Enter and its own key (the quick load key) say yes, N and Backspace no
        {
            bool yes = !isNoKey(g_ask.key) && pressed(g_ask.key), no = false;
            for (int k : {yesLetter(), int(platform::KEY_ENTER), int(platform::KEY_KP_ENTER)})
                yes = yes || pressed(k);
            for (int k : {noLetter(), int(platform::KEY_BACKSPACE)})
                no = no || pressed(k);
            if (yes || no) // (both in one frame: yes)
                return takeAnswer(yes);
        }

        const theme::Metrics &m = theme::metrics();
        const theme::Palette &P = theme::palette();
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        ImFont *font = ImGui::GetFont();
        const bool small_ = g_ask.stays && g_ask.seconds - g_left > kBigFor;
        const float fs = theme::bodySize() * (small_ ? 0.85f : 1.0f), big = small_ ? fs : theme::bodySize(1.2f), pad = fs * (small_ ? 0.5f : 0.9f), gap = fs * 0.5f;
        const core::prompts::Device d = core::prompts::active();
        const bool onPad = d == core::prompts::Device::PlayStation || d == core::prompts::Device::Xbox || d == core::prompts::Device::Nintendo;
        const bool onTouch = d == core::prompts::Device::Touch || (m.touchDevice && d == core::prompts::Device::Keyboard);
        const std::string title = gametext::tr(g_ask.title);
        const std::string text = g_ask.owner    ? g_ask.text // (put together already)
                                 : !g_ask.leads ? gametext::tr(g_ask.text)
                                 : onTouch    ? gametext::tr(g_ask.textTouch)
                                 : onPad      ? gametext::trf(g_ask.textPad.c_str(), {core::prompts::name(core::prompts::Button::Right, d)})
                                              : gametext::trf(g_ask.text.c_str(), {platform::keyName(g_ask.key)});
        const std::string yes = gametext::tr(g_ask.yes), no = gametext::tr(g_ask.no);
        const auto nameless = [](std::string s) { return s == "?" ? std::string() : s; }; // a key with no name in the table: no caption
        const bool keys = d == core::prompts::Device::Keyboard && !m.touchDevice;
        const std::string yesCap = nameless(onPad ? core::prompts::name(core::prompts::Button::Right, d) : keys ? platform::keyName(yesLetter()) : "");
        const std::string noCap = nameless(onPad ? core::prompts::name(core::prompts::Button::Left, d) : keys ? platform::keyName(noLetter()) : "");
        const auto width = [&](float size, const std::string &s) { return s.empty() ? 0.0f : font->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str()).x; };
        const float bh = std::max(fs * 2.0f, m.touchDevice ? m.mm * 8.5f : 0.0f); // a finger's size on a phone
        const float bw = std::max({width(fs, yes) + width(fs, yesCap) + fs * 2.2f, width(fs, no) + width(fs, noCap) + fs * 2.2f, fs * 7.0f});
        const float room = std::max(fs * 10.0f, (m.x1 - m.x0) * 0.9f), most = g_ask.owner ? std::min(room, fs * 32.0f) : room; // names and a title: several short lines
        const float w = std::min(most, std::max({g_ask.leads ? 0.0f : bw * 2.0f + gap, width(fs, text), width(big, title)}) + pad * 2.0f), inner = w - pad * 2.0f;
        const float wrap = inner + 1.0f; // the longest line fits exactly: rounding must not break it
        const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, wrap, text.c_str());
        const float h = pad + big * 1.25f + (small_ ? 0.0f : ts.y) + (g_ask.leads ? 0.0f : fs * 0.8f + bh) + pad;
        const float x0 = theme::snap((m.x0 + m.x1 - w) * 0.5f), from = theme::snap(m.y0 + (m.y1 - m.y0) * (!g_ask.leads ? 0.2f : onTouch ? 0.09f : 0.03f));
        const float y0 = g_ask.leads && g_host.below ? g_host.below(x0, x0 + w, from, h) : from, x1 = x0 + w, y1 = y0 + h;
        const float a = static_cast<float>(std::clamp(std::min(g_left, g_ask.seconds - g_left) / kFade, 0.0, 1.0)), r = theme::snap(fs * 0.5f);

        dl->AddRectFilled(ImVec2(x0, y0 + fs * 0.12f), ImVec2(x1, y1 + fs * 0.2f), theme::rgba(0, 0, 0, 0.3f * a), r);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), theme::withAlpha(P.panel, 0.95f * a), r);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), theme::withAlpha(P.edge, a), r, 0, std::max(1.0f, m.px));
        theme::bold(dl, big, x0 + pad, y0 + pad, theme::withAlpha(P.textSel, a), title.c_str());
        if (!small_)
            dl->AddText(font, fs, ImVec2(x0 + pad, y0 + pad + big * 1.25f), theme::withAlpha(P.text, a), text.c_str(), nullptr, wrap);
        const float by = y1 - pad - bh, half = (inner - gap) * 0.5f;
        const ImVec2 at = ImGui::GetMainViewport()->Pos;
        const Box places[2] = {g_ask.leads ? Box{x0, y0, x1, y1} : Box{x0 + pad, by, x0 + pad + half, by + bh}, g_ask.leads ? Box{} : Box{x1 - pad - half, by, x1 - pad, by + bh}};
        if (!g_ask.leads)
        {
            answerBox(dl, places[0], yes, yesCap, fs, a, true);
            answerBox(dl, places[1], no, noCap, fs, a, false);
        }
        for (int i = 0; i < 2; ++i) // as a finger's position comes: from the window's corner
            g_box[i] = {places[i].x0 - at.x, places[i].y0 - at.y, places[i].x1 - at.x, places[i].y1 - at.y};
        // the time left
        const float line = std::max(2.0f * m.px, fs * 0.14f), left = static_cast<float>(std::clamp(g_left / g_ask.seconds, 0.0, 1.0));
        if (!g_ask.stays)
            dl->AddRectFilled(ImVec2(x0 + r, y1 - line), ImVec2(x0 + r + (w - r * 2.0f) * left, y1), theme::withAlpha(P.accent, a));

        // a mouse that is a pointer, not the camera; and a touchscreen without the touch controls, which clicks
        if (!platform::mouseCaptured() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            for (int i = 0; i < 2; ++i)
                if (const ImVec2 p = ImGui::GetMousePos(); places[i].has(p.x, p.y))
                    return takeAnswer(i == 0);
    }
}
