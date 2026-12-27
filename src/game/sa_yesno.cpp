// [sa] Y and N answer the game's yes / no questions. See sa_yesno.h.
#include "game/sa_yesno.h"
#include "game/sa_yesno_text.h"

#include "game/sa_addr.h"
#include "game/sa_controls.h"
#include "game/sa_guest.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/ask_card.h"
#include "util/clock.h"
#include "util/env.h"

#include <atomic>
#include <string>
#include <cstdio>
#include <cstring>

namespace gtasa::yesno
{
    namespace
    {
        using namespace ::gtasa::addr::byfile::menumouse; // the front end's screen table, row, page
        constexpr uint16_t PAD_CROSS = 0x4000u;
        constexpr int64_t kSeenMs = 250; // a question drawn this long ago is still up

        const bool g_on = sa_env::defaultOn("SA_YESNO_KEYS");

        // the last question text drawn (font hooks) and when
        std::atomic<uint32_t> g_textAnswer{0}; // yes mask | no mask << 16
        std::atomic<int64_t> g_textMs{-100000};

        // what Y and N do now (pad poll): the pad masks they press (0: nothing)
        std::atomic<uint16_t> g_yesMask{0}, g_noMask{0};
        std::atomic<bool> g_heldY{false}, g_heldN{false}; // pressed while a question was up: ours until let go
        uint16_t g_heldMask[2] = {0, 0};

        // the front end: the row a key chose, held for a moment, and the Cross press
        int g_menuRow = -1, g_menuScreen = -1;
        int64_t g_menuUntil = 0, g_crossUntil = 0;

        uint16_t maskOf(char token)
        {
            switch (token)
            {
            case 'x': case 'X': return 0x4000u; // Cross
            case 'o': case 'O': return 0x2000u; // Circle
            case 'q': case 'Q': return 0x8000u; // Square
            case 't': case 'T': return 0x1000u; // Triangle
            case 'u': case 'U': return 0x0010u;
            case 'd': case 'D': return 0x0040u;
            case '<': return 0x0080u;
            case '>': return 0x0020u;
            case 'k': case 'K': return 0x0400u; // L1
            case 'm': case 'M': return 0x0100u; // L2
            case 'a': case 'A': return 0x0002u; // L3
            case 'j': case 'J': return 0x0800u; // R1
            case 'v': case 'V': return 0x0200u; // R2
            case 'c': case 'C': return 0x0004u; // R3
            default: return 0;
            }
        }

        bool usable() { return g_on && !controls::legacyKeymap(); }

        // The front end's question page: the rows of its Yes and No answers (-1: none). The text keys of the rows (SLUS_209.46's
        // screen table): FEM_YES / FEM_NO, the safehouse's GMSAVE (Save Game) / FESZ_CA (Cancel), FEM_OK beside a Cancel.
        bool menuQuestion(const uint8_t *ram, int &yesRow, int &noRow)
        {
            yesRow = noRow = -1;
            const int screen = static_cast<int8_t>(ram[kScreen]);
            if (screen < 0 || screen > 0x30)
                return false;
            const uint32_t base = kScreens + static_cast<uint32_t>(screen) * kScreenSize;
            for (uint32_t i = 0; i < kItemMax; ++i)
            {
                const uint32_t it = base + kItemsAt + i * kItemSize;
                if (!sa_guest::inRam(it, kItemSize) || ram[it] == 0u)
                    break;
                char key[9] = {};
                std::memcpy(key, ram + it + 1, 8);
                if (yesRow < 0 && (!std::strcmp(key, "FEM_YES") || !std::strcmp(key, "GMSAVE") || !std::strcmp(key, "FEM_OK")))
                    yesRow = static_cast<int>(i);
                else if (noRow < 0 && (!std::strcmp(key, "FEM_NO") || !std::strcmp(key, "FESZ_CA")))
                    noRow = static_cast<int>(i);
            }
            return yesRow >= 0 && noRow >= 0;
        }

        std::atomic<uint32_t> g_answers[2] = {{0}, {0}}; // yes, no: answers given (the `yesno` command)

        // [sa] TALKKEYS: no other setting has the key (a player who bound Y or N to something keeps that alone)
        bool boundElsewhere(int k)
        {
            for (const settings::Spec &s : settings::all())
                if (s.type == settings::Type::Key && settings::value(s.key) == k)
                    return true;
            return false;
        }
        const bool g_talk = sa_env::defaultOn("SA_TALK_KEYS");

        bool keyFree(int k) { return !trainer::menuTakesKey(k) && !ui::askcard::takesKey(k) && ps2control::keyDown(k); }
    }

    void noteDrawnText(const char *text)
    {
        if (!g_on || !text)
            return;
        const Question q = parseQuestion(text);
        if (!q.any())
            return;
        g_textAnswer.store(static_cast<uint32_t>(maskOf(q.yes)) | static_cast<uint32_t>(maskOf(q.no)) << 16, std::memory_order_relaxed);
        g_textMs.store(sa_clock::nowMs(), std::memory_order_relaxed);
    }

    bool namesKeys() { return usable() && controls::context() != controls::Context::Menu; }

    void apply(uint8_t *ram, uint16_t &btns, bool menu, bool blocked)
    {
        const int64_t now = sa_clock::nowMs();
        uint16_t yes = 0, no = 0;
        int yesRow = -1, noRow = -1;
        const bool frontEnd = menu && ram && ram[kMenuOn] != 0u;
        if (usable() && !blocked && ram)
        {
            if (frontEnd)
            {
                const bool entered = ram[kEntered] != 0u || ram[kStart] != 0u;
                if (entered && menuQuestion(ram, yesRow, noRow))
                    yes = no = PAD_CROSS;
            }
            else if (!menu && now - g_textMs.load(std::memory_order_relaxed) <= kSeenMs)
            {
                const uint32_t a = g_textAnswer.load(std::memory_order_relaxed);
                yes = static_cast<uint16_t>(a & 0xFFFFu), no = static_cast<uint16_t>(a >> 16);
            }
        }
        g_yesMask.store(yes, std::memory_order_relaxed);
        g_noMask.store(no, std::memory_order_relaxed);

        // the keys: a press while a question is up is the question's until the key is let go
        const bool keys[2] = {!blocked && keyFree(platform::KEY_Y), !blocked && keyFree(platform::KEY_N)};
        std::atomic<bool> *held[2] = {&g_heldY, &g_heldN};
        const uint16_t masks[2] = {yes, no};
        const int rows[2] = {yesRow, noRow};
        for (int i = 0; i < 2; ++i)
        {
            if (!keys[i])
            {
                held[i]->store(false, std::memory_order_relaxed);
                g_heldMask[i] = 0;
                continue;
            }
            if (held[i]->load(std::memory_order_relaxed))
            {
                if (!frontEnd && g_heldMask[i])
                    btns = static_cast<uint16_t>(btns & ~g_heldMask[i]); // the help text's answer: held as long as the key
                continue;
            }
            if (!masks[i]) // no question: the key is the game's
            {
                // [sa] TALKKEYS: on foot the D-pad's right and left, the answers to people who talk to CJ, as on the PC
                if (g_talk && usable() && !menu && controls::context() == controls::Context::OnFoot && !boundElsewhere(i == 0 ? platform::KEY_Y : platform::KEY_N))
                    btns = static_cast<uint16_t>(btns & ~maskOf(i == 0 ? '>' : '<'));
                continue;
            }
            held[i]->store(true, std::memory_order_relaxed);
            if (frontEnd)
            {
                g_menuRow = rows[i];
                g_menuScreen = static_cast<int8_t>(ram[kScreen]);
                g_menuUntil = now + 300;
                g_crossUntil = now + 80;
                g_heldMask[i] = 0;
                sa_guest::wr32(kRow, static_cast<uint32_t>(g_menuRow));
            }
            else
            {
                g_heldMask[i] = masks[i];
                btns = static_cast<uint16_t>(btns & ~masks[i]);
            }
            g_answers[i].fetch_add(1, std::memory_order_relaxed);
            std::fprintf(stderr, "[sa-yesno] %s %s\n", i == 0 ? "yes" : "no", frontEnd ? "(menu row)" : "(help text)");
        }

        // the front end: the row stays chosen while Cross is pressed and let go (the game reads the pad once a frame), on that page only
        if (g_menuRow >= 0)
        {
            if (!frontEnd || now >= g_menuUntil || static_cast<int8_t>(ram[kScreen]) != g_menuScreen)
                g_menuRow = -1;
            else
            {
                sa_guest::wr32(kRow, static_cast<uint32_t>(g_menuRow));
                if (now < g_crossUntil)
                    btns = static_cast<uint16_t>(btns & ~PAD_CROSS);
            }
        }
    }

    bool positiveReplyAvailable()
    {
        return usable() && g_talk && !boundElsewhere(platform::KEY_Y);
    }

    bool answersKey(int key)
    {
        if (key == platform::KEY_Y)
            return g_heldY.load(std::memory_order_relaxed) || g_yesMask.load(std::memory_order_relaxed) != 0;
        if (key == platform::KEY_N)
            return g_heldN.load(std::memory_order_relaxed) || g_noMask.load(std::memory_order_relaxed) != 0;
        return false;
    }

    void install()
    {
        // yesno -> ok on=<0|1> yes=<pad mask> no=<pad mask> seen=<ms since a question text was drawn> answers=<yes>,<no>
        ps2control::addCommand("yesno", [](const std::string &, ps2control::Reply reply) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "ok on=%d yes=%04x no=%04x seen=%lld answers=%u,%u", usable() ? 1 : 0, g_yesMask.load(), g_noMask.load(),
                          static_cast<long long>(sa_clock::nowMs() - g_textMs.load()), g_answers[0].load(), g_answers[1].load());
            reply(buf);
        });
    }
}
