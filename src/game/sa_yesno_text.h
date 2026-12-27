// [sa] Which pad button a game text names for "yes" and which for "no" (sa_yesno.h). Pure text work, no game memory: the font
// hooks (sa_glyphs.cpp) and tests/yesno use it.
//
// San Andreas asks its questions in help texts: "~>~ YES or ~<~ NO", "Press ~<~ to answer NO or ~>~ for YES", "To reply
// negatively press ~<~~n~To reply positively press ~>~", "~X~ Buy~N~~T~ Back", "Press ~K~ to buy this property.". A button
// token takes the first real word after it (up to the next button or line break: "to", "for", "answer", "reply" ... are
// skipped), or, when nothing follows it there, the last word before it ("negatively press ~<~"). A yes word (yes, agree,
// positively, buy, confirm, accept) makes it the yes button, a no word (no, disagree, negatively, back, quit, exit, cancel,
// decline) the no button. A text is a question when it has a yes button; "no" alone ("~t~ EXIT") is none.
#pragma once

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

namespace gtasa::yesno
{
    struct Question
    {
        char yes = 0, no = 0; // the token letters ('>', 'x', 'K' ...), 0: none
        bool any() const { return yes != 0; }
    };

    // The game's button token letters (CFont's token parser: x o q t u d < > k m a j v c, either case).
    inline bool isButtonToken(char c)
    {
        return c != 0 && std::strchr("xXoOqQtTuUdD<>kKmMaAjJvVcC", c) != nullptr;
    }

    namespace detail
    {
        enum class Word { None, Yes, No };
        inline Word wordKind(const std::string &w)
        {
            static const char *const yes[] = {"yes", "agree", "positively", "positive", "buy", "confirm", "accept"};
            static const char *const no[] = {"no", "disagree", "negatively", "negative", "back", "quit", "exit", "cancel", "decline"};
            for (const char *y : yes)
                if (w == y)
                    return Word::Yes;
            for (const char *n : no)
                if (w == n)
                    return Word::No;
            return Word::None;
        }
        inline bool filler(const std::string &w)
        {
            static const char *const f[] = {"to", "for", "a", "an", "the", "answer", "reply", "respond", "press", "use", "then"};
            for (const char *x : f)
                if (w == x)
                    return true;
            return false;
        }
        inline std::vector<std::string> words(const std::string &s)
        {
            std::vector<std::string> out;
            std::string w;
            for (char c : s)
            {
                if (std::isalpha(static_cast<unsigned char>(c)))
                    w += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                else if (!w.empty())
                    out.push_back(w), w.clear();
            }
            if (!w.empty())
                out.push_back(w);
            return out;
        }
        // the first word that is not a filler, from the front or from the back
        inline Word firstWord(const std::string &s, bool fromBack)
        {
            std::vector<std::string> ws = words(s);
            if (fromBack)
                ws.assign(ws.rbegin(), ws.rend());
            for (const std::string &w : ws)
                if (!filler(w))
                    return wordKind(w);
            return Word::None;
        }
    }

    inline Question parseQuestion(const char *text)
    {
        Question q;
        if (!text || !std::strchr(text, '~'))
            return q;
        // the text as pieces: a button token, a line break, or plain text (other tokens, colours and the like, are dropped)
        struct Piece
        {
            char button = 0; // a button token
            bool brk = false;
            std::string text;
        };
        std::vector<Piece> ps;
        std::string cur;
        auto flush = [&] {
            if (!cur.empty())
                ps.push_back({0, false, cur}), cur.clear();
        };
        for (const char *p = text; *p; ++p)
        {
            if (*p == '~')
            {
                const char *end = std::strchr(p + 1, '~');
                if (!end)
                    break;
                if (end == p + 2 && isButtonToken(p[1]))
                    flush(), ps.push_back({p[1], false, {}});
                else if (end == p + 2 && (p[1] == 'n' || p[1] == 'N'))
                    flush(), ps.push_back({0, true, {}});
                else
                    cur += ' ';
                p = end;
                continue;
            }
            cur += *p;
        }
        flush();
        for (size_t i = 0; i < ps.size(); ++i)
        {
            if (!ps[i].button)
                continue;
            std::string after, before;
            for (size_t j = i + 1; j < ps.size() && !ps[j].button && !ps[j].brk; ++j)
                after += ps[j].text;
            for (size_t j = i; j-- > 0 && !ps[j].button && !ps[j].brk;)
                before = ps[j].text + before;
            detail::Word w = detail::firstWord(after, false);
            if (w == detail::Word::None && detail::words(after).empty())
                w = detail::firstWord(before, true);
            const char b = ps[i].button;
            if (w == detail::Word::Yes && !q.yes)
                q.yes = b;
            else if (w == detail::Word::No && !q.no)
                q.no = b;
        }
        if (q.no && std::tolower(static_cast<unsigned char>(q.no)) == std::tolower(static_cast<unsigned char>(q.yes)))
            q.no = 0;
        if (!q.yes)
            q.no = 0;
        return q;
    }
}
