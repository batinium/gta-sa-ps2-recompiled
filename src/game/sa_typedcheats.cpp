// [sa] TYPEDCHEATS (sa_typedcheats.h)
#include "game/sa_typedcheats.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_modscript.h" // typedForGame
#include "game/sa_trainer.h"
#include "game/sa_typedcheats_core.h"
#include "platform/key_name.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/settings_menu.h"
#include "util/clock.h"
#include "util/settings_rows.h"

#include "imgui.h"

#include <cstring>
#include <mutex>
#include <string>
#include <utility>

namespace gtasa::typedcheats
{
    namespace
    {
        namespace a = ::gtasa::addr;

        std::mutex g_mutex; // the letters: typed on the main thread, asked for by the pad poll
        Typed g_typed;
        int64_t g_lastMs = 0; // the last letter's time
        uint32_t g_fired = 0; // `cheatword`
        int g_last = -1;

        // The letter or digit printed on the key (French AZERTY: US "Q" is an A); a key with another script on it counts as the US one.
        char letterOf(int key)
        {
            if (!platform::keyFollowsLayout(key))
                return 0;
            const auto plain = [](const char *n) { return n[0] && !n[1] && ((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= '0' && n[0] <= '9')) ? n[0] : char{0}; };
            const char c = plain(platform::keyName(key, true));
            return c ? c : plain(platform::keyId(key));
        }

        // No menu, page or text box of ours, not the pause menu. A key belongs to what was on the screen before it: the game may have opened or
        // closed its map at an M before this frame hears the M. So the M that opens it counts, the M that closes it does not.
        bool gameTakesWords()
        {
            static bool played = false;
            const bool before = std::exchange(played, sa_guest::rd8(a::kMenuActive) == 0);
            return before && trainer::playerReady() && !ui::settingsMenuBlocksInput() && !trainer::panelOpen() && !ImGui::GetIO().WantTextInput;
        }

        // The game compares the hash of its last buttons with a table, and on a match does everything a cheat does. For that one call the
        // cheat's place in the table holds the hash of six letters no button writes. In a cutscene the game takes no cheats.
        void run(int slot, ps2control::Reply reply = nullptr)
        {
            const bool sent = trainer::postGuest([slot, reply, kept = uint32_t{0}](uint32_t, uint32_t, int stage) mutable {
                trainer::GuestStep s;
                const uint32_t place = a::kCheatHashes + 4u * static_cast<uint32_t>(slot);
                if (stage == 0)
                {
                    constexpr uint32_t kSixAs = 0x55E32181u;
                    kept = sa_guest::rd32(place);
                    std::memcpy(trainer::guestRam() + a::kCheatButtons, "AAAAA", 6);
                    sa_guest::wr32(place, kSixAs);
                    s.done = false;
                    s.addr = a::kFnAddToCheatString;
                    s.a[0] = 'A';
                    return s;
                }
                sa_guest::wr32(place, kept);
                const bool ran = sa_guest::rd8(a::kCheatButtons) == 0; // the game empties it after a match
                trainer::guestRam()[a::kCheatButtons] = 0;
                if (!ran)
                    s.msg = "error the game took no cheat now (cutscene)";
                if (reply)
                    reply(s.msg);
                return s;
            }, true);
            if (!sent && reply)
                reply("error busy");
        }
    }

    bool takesMapKey(int key, bool down)
    {
        static bool was = false, taken = false;
        if (down && !was)
        {
            const char c = settings::value("game.typed_cheats") != 0 ? letterOf(key) : char{0};
            std::lock_guard<std::mutex> lock(g_mutex);
            taken = c && g_typed.wants(c, sa_clock::nowMs() - g_lastMs);
        }
        was = down;
        return down && taken;
    }

    void frame()
    {
        const bool listens = gameTakesWords(); // every frame: it remembers the last one
        if (!listens || settings::value("game.typed_cheats") == 0)
            return;
        std::string down;
        for (int k = 0; k < platform::KEY_COUNT; ++k)
            if (platform::keyFollowsLayout(k) && ps2control::keyPressed(k) && modscript::typedForGame(k))
                if (const char c = letterOf(k))
                    down.push_back(c);
        while (!down.empty())
        {
            int slot = -1;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                const size_t i = g_typed.nextOf(down);
                slot = g_typed.push(down[i]);
                down.erase(i, 1);
                g_lastMs = sa_clock::nowMs();
                if (slot >= 0)
                    ++g_fired, g_last = slot;
            }
            if (slot >= 0)
                run(slot);
        }
    }

    void registerSettings()
    {
        settings::Rows{"Game", "Cheats"}.toggle("game.typed_cheats", "Typed cheat codes",
                                                "Type the PC game's cheat words while you play, like HESOYAM. Needs a keyboard.", 1, "SA_TYPED_CHEATS");
    }

    void install()
    {
        // cheatword -> ok typed=<letters> fired=<n> last=<slot>; cheatword run SLOT: that cheat of the game's table
        ps2control::addCommand("cheatword", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("run ", 0) == 0)
            {
                const int slot = std::atoi(args.c_str() + 4);
                return slot >= 0 && slot < 90 ? run(slot, reply) : reply("error usage: cheatword [run 0..89]");
            }
            std::lock_guard<std::mutex> lock(g_mutex);
            reply("ok typed=" + g_typed.text() + " fired=" + std::to_string(g_fired) + " last=" + std::to_string(g_last));
        });
    }
}
