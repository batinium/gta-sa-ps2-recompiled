// [sa] TYPEDCHEATS: the cheat words of the PC game and which of the game's own cheats each one is; the letters typed so far. Plain C++ (no
// game): tests/typed_cheats/typed_cheats_check.cpp. The words are public; the numbers are places in the PS2 program's cheat table
// (addr::kCheatTable), matched by what the cheats do. Most cheats have a short word and a long one. Places 34 (cars drive on water) and
// 59 have no word on the PC.
#pragma once

#include "util/str.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace gtasa::typedcheats
{
    struct Word
    {
        const char *word;
        int slot;
    };
    inline constexpr Word kWords[] = {
        {"LXGIWYL", 0}, {"THUGSARMOURY", 0}, {"KJKSZPJ", 1}, {"PROFESSIONALSKIT", 1}, {"UZUMYMW", 2}, {"NUTTERSTOYS", 2}, {"HESOYAM", 3},
        {"INEEDSOMEHELP", 3}, {"OSRBLHH", 4}, {"TURNUPTHEHEAT", 4}, {"ASNAEB", 5}, {"TURNDOWNTHEHEAT", 5}, {"AFZLLQLL", 6}, {"PLEASANTLYWARM", 6},
        {"ICIKPYH", 7}, {"TOODAMNHOT", 7}, {"ALNSFMZO", 8}, {"DULLDULLDAY", 8}, {"AUIFRVQS", 9}, {"STAYINANDWATCHTV", 9}, {"CFVFGMJ", 10},
        {"CANTSEEWHEREIMGOING", 10}, {"YSOHNUL", 11}, {"TIMEJUSTFLIESBY", 11}, {"PPGWJHT", 12}, {"SPEEDITUP", 12}, {"LIYOAAY", 13},
        {"SLOWITDOWN", 13}, {"AJLOJYQY", 14}, {"ROUGHNEIGHBOURHOOD", 14}, {"BAGOWPG", 15}, {"STOPPICKINGONME", 15}, {"FOOOXFT", 16},
        {"SURROUNDEDBYNUTTERS", 16}, {"AIWPRTON", 17}, {"TIMETOKICKASS", 17}, {"CQZIJMB", 18}, {"OLDSPEEDDEMON", 18}, {"JQNTDMH", 19},
        {"PDNEJOH", 20}, {"NOTFORPUBLICROADS", 20}, {"VROCKPOKEY", 20}, {"VPJTQWV", 21}, {"JUSTTRYANDSTOPME", 21}, {"AQTBCODX", 22}, {"WHERESTHEFUNERAL", 22},
        {"KRIJEBR", 23}, {"CELEBRITYSTATUS", 23}, {"UBHYZHQ", 24}, {"TRUEGRIME", 24}, {"RZHSUEW", 25}, {"18HOLES", 25}, {"CPKTNWT", 26},
        {"ALLCARSGOBOOM", 26}, {"XICWMD", 27}, {"WHEELSONLYPLEASE", 27}, {"PGGOMOY", 28}, {"STICKLIKEGLUE", 28}, {"SZCMAWO", 29},
        {"GOODBYECRUELWORLD", 29}, {"ZEIIVG", 30}, {"DONTTRYANDSTOPME", 30}, {"YLTEICZ", 31}, {"ALLDRIVERSARECRIMINALS", 31}, {"LLQPFBN", 32},
        {"PINKISTHENEWCOOL", 32}, {"IOWDLAC", 33}, {"SOLONGASITSBLACK", 33}, {"AFSNMSMW", 35}, {"FLYINGFISH", 35}, {"BTCDBCB", 36},
        {"WHOATEALLTHEPIES", 36}, {"JYSDSOD", 37}, {"BUFFMEUP", 37}, {"KVGYZQK", 38}, {"LEANANDMEAN", 38}, {"ASBHGRB", 39}, {"BLUESUEDESHOES", 39},
        {"BGLUAWML", 40}, {"ATTACKOFTHEVILLAGEPEOPLE", 40}, {"CIKGCGX", 41}, {"LIFESABEACH", 41}, {"MROEMZH", 42}, {"ONLYHOMIESALLOWED", 42},
        {"BIFBUZZ", 43}, {"BETTERSTAYINDOORS", 43}, {"AFPHULTL", 44}, {"NINJATOWN", 44}, {"BEKKNQV", 45}, {"LOVECONQUERSALL", 45}, {"BGKGTJH", 46},
        {"EVERYONEISPOOR", 46}, {"GUSNHDE", 47}, {"EVERYONEISRICH", 47}, {"RIPAZHA", 48}, {"CHITTYCHITTYBANGBANG", 48}, {"JHJOECW", 49},
        {"CJPHONEHOME", 49}, {"JUMPJET", 50}, {"KGGGDKP", 51}, {"IWANTTOHOVER", 51}, {"JCNRUAD", 52}, {"TOUCHMYCARYOUDIE", 52}, {"COXEFGU", 53},
        {"SPEEDFREAK", 53}, {"BSXSGGC", 54}, {"BUBBLECARS", 54}, {"XJVSNAJ", 55}, {"NIGHTPROWLER", 55}, {"OFVIAC", 56}, {"DONTBRINGONTHENIGHT", 56},
        {"MGHXYRM", 57}, {"SCOTTISHSUMMER", 57}, {"CWJXUOC", 58}, {"SANDINMYEARS", 58}, {"LFGMHAL", 60}, {"KANGAROO", 60}, {"BAGUVIX", 61},
        {"NOONECANHURTME", 61}, {"CVWKXAM", 62}, {"MANFROMATLANTIS", 62}, {"AIYPWZQP", 63}, {"LETSGOBASEJUMPING", 63}, {"YECGAA", 64},
        {"ROCKETMAN", 64}, {"AEZAKMI", 65}, {"IDOASIPLEASE", 65}, {"LJSPQK", 66}, {"BRINGITON", 66}, {"IAVENJQ", 67}, {"STINGLIKEABEE", 67},
        {"AEDUWNV", 68}, {"IAMNEVERHUNGRY", 68}, {"IOJUFZN", 69}, {"STATEOFEMERGENCY", 69}, {"PRIEBJ", 70}, {"CRAZYTOWN", 70}, {"MUNASEF", 71},
        {"TAKEACHILLPILL", 71}, {"WANRLTW", 72}, {"FULLCLIP", 72}, {"OUIQDMW", 73}, {"IWANNADRIVEBY", 73}, {"THGLOJ", 74}, {"GHOSTTOWN", 74},
        {"FVTMNBZ", 75}, {"HICKSVILLE", 75}, {"SJMAHPE", 76}, {"WANNABEINMYGANG", 76}, {"BMTPWHR", 77}, {"NOONECANSTOPUS", 77},
        {"ZSOXFSQ", 78}, {"ROCKETMAYHEM", 78},
        {"OGXSDAG", 79}, {"WORSHIPME", 79}, {"EHIBXQS", 80}, {"HELLOLADIES", 80}, {"VKYPQCF", 81}, {"ICANGOALLNIGHT", 81}, {"NCSGDAG", 82},
        {"PROFESSIONALKILLER", 82}, {"VQIMAHA", 83}, {"NATURALTALENT", 83}, {"OHDUDE", 84}, {"AKJJYGLC", 85}, {"FOURWHEELFUN", 85}, {"AMOMHRER", 86},
        {"HITTHEROADJACK", 86}, {"EEGCYXT", 87}, {"ITSALLBULL", 87}, {"URKQSRK", 88}, {"FLYINGTOSTUNT", 88}, {"AGBDLCID", 89}, {"MONSTERMASH", 89},
    };

    class Typed
    {
    public:
        // One letter or digit (upper case). Returns the cheat whose word it ends, else -1.
        int push(char c)
        {
            m_text.push_back(c);
            if (m_text.size() > kKeep)
                m_text.erase(0, m_text.size() - kKeep);
            for (const Word &w : kWords)
                if (sa_util::endsWith(m_text, w.word))
                    return w.slot;
            return -1;
        }

        // Keys that went down in one picture have no order of their own: the one that carries on a word first.
        size_t nextOf(std::string_view keys) const
        {
            size_t best = 0, most = 0;
            for (size_t i = 0; i < keys.size(); ++i)
                if (const size_t n = begun(m_text + keys[i]); n > most)
                    most = n, best = i;
            return best;
        }

        // The key `c`, pressed now, is a letter of a word being typed, of which at least kSure letters are there: its other job (the map)
        // waits. `idleMs`: since the last letter. The letter may have been counted already (typed and asked by two threads).
        bool wants(char c, int64_t idleMs) const
        {
            return idleMs < 3000 && (begun(m_text + c) >= kSure || (idleMs < 300 && !m_text.empty() && m_text.back() == c && begun(m_text) >= kSure));
        }

        const std::string &text() const { return m_text; }

    private:
        static constexpr size_t kKeep = 24, kSure = 3;

        // how many letters at the end of `t` begin a word
        static size_t begun(std::string_view t)
        {
            for (size_t n = t.size(); n > 0; --n)
                for (const Word &w : kWords)
                    if (std::string_view(w.word).substr(0, n) == t.substr(t.size() - n))
                        return n;
            return 0;
        }

        std::string m_text;
    };
}
