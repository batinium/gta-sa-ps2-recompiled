// [sa] See sa_net_create.h.
#include "game/sa_net_create.h"

#include "game/sa_camview.h"
#include "game/sa_net.h"
#include "game/sa_net_create_core.h"
#include "game/sa_net_fight.h"
#include "game/sa_net_freeroam.h"
#include "game/sa_net_watch.h"
#include "game/sa_net_world.h"
#include "game/sa_trainer.h"
#include "game/sa_wardrobe.h"
#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/menu_touch.h"
#include "ui/pad_nav.h"
#include "ui/row_page.h"
#include "ui/settings_menu.h"
#include "ui/theme.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/strfmt.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <mutex>

namespace gtasa::net::create
{
    namespace
    {
        using namespace world;
        namespace w = ::gtasa::trainer::wardrobe;
        namespace s = ::gtasa::addr::looks;
        using sa_str::fmt;
        using ui::rowpage::Row;
        static_assert(static_cast<int>(kParts) == w::kBodyParts);

        enum : uint16_t { kFreezeChar = 0x04D7, kShowHud = 0x0826, kShowRadar = 0x0581, kCameraBehind = 0x0373, kSightClear = 0x06BD, kClearHelp = 0x03E6, kStandStill = 0x05BA, kClearTasks = 0x0687 };
        enum : int { kIdTurn = 100, kIdFat, kIdMuscle }; // Row::id; a body part is its number + 1

        ui::rowpage::Page g_page("create your CJ", "createcj", TR_NOOP("CREATE YOUR CJ"));
        bool g_on = false;

        // ---- between the page (main thread) and the game ----
        enum class Want { Nothing, Open, OpenFirst, Keep, Undo };
        std::atomic<Want> g_want{Want::Nothing};
        std::atomic<bool> g_up{false}, g_first{false}, g_showPage{false}; // up: CJ stands still and is looked at
        std::atomic<int> g_focus{0};                                      // what is being picked, a Row::id
        std::atomic<float> g_free{0.0f}, g_turnBy{0.0f};                  // where across the picture he goes; radians he is to be turned
        std::atomic<float> g_fat{-1.0f}, g_muscle{-1.0f};                 // the page's wish, -1: none
        std::mutex g_mu;
        Look g_look{};           // what was picked. Under g_mu
        Look g_dress{};          // `createcj wear`: put on without the screen. Under g_mu
        bool g_dresses = false;  // under g_mu
        std::string g_why;       // why it does not open: for the control command

        // ---- the game's side (game thread) ----
        uint32_t g_ped = 0;
        int32_t g_handle = 0;
        uint8_t g_proofs = 0;
        float g_at[3] = {}, g_base = 0, g_turn = 0;     // his place, the way he looks at the camera, how far he was turned
        int g_gun = 0;                                   // what he had in his hand
        std::array<uint32_t, s::kDescWords> g_was{};     // his clothes and body, as the game holds them
        float g_wasFat = 0, g_wasMuscle = 0;
        Look g_sent{};                                   // what the game was told
        int g_shownFor = 0;
        double g_focusAt = 0, g_last = 0, g_askedAt = 0; // asked for by hand, 0: not
        float g_faces = 0, g_left = 0;                   // the way he was made to look last; radians he has still to turn
        float g_healthPart = 1;                          // of his full health when it opened
        std::atomic<bool> g_waits{false}; // a new world: it opens when CJ stands there
        double g_waitUntil = 0;
        int g_asked = 0, g_clear = 0; // the directions looked into, the ones with nothing in the way (bits)
        struct Eye
        {
            bool have = false;
            float height = 0, away = 3, across = 0;
            double last = 0;
        };
        Eye g_eye;

        constexpr int kDirections = 12;
        constexpr float kStep = 2.0f * 3.14159265f / kDirections, kLookFrom = 3.6f;

        uint32_t cjNow() { return trainer::playerReady() ? rd32(a::kPlayersPed) : 0; }
        uint32_t descOf(uint32_t ped)
        {
            const uint32_t data = ped ? rd32(ped + s::kPedPlayerData) : 0, desc = sa_guest::inRam(data, 8) ? rd32(data + s::kDataClothes) : 0;
            return sa_guest::inRam(desc, s::kDescWords * 4u) ? desc : 0;
        }

        // why it cannot be now; an English text, "" when it can
        const char *whyNoCreating(uint32_t ped)
        {
            if (!ped || trainer::pictureCovered() || !descOf(ped) || !(rdf(ped + n::kPedHealth) > 0.0f))
                return TR_NOOP("Not now.");
            if (fight::fighting() || watch::ghosting() || watch::away() || sa_guest::onMission())
                return TR_NOOP("Not during a race, a fight or a job.");
            if (rd32(ped + n::kPedFlags) & n::kPedInVehicle)
                return TR_NOOP("Get out of the vehicle first.");
            if (!(rd32(ped + n::kPedFlags) & n::kPedOnGround))
                return TR_NOOP("Stand on the ground first.");
            if (rd32(a::kCurrArea))
                return TR_NOOP("Go outside first.");
            if (sa_guest::rd16(ped + a::kEntModelIndex) != 0)
                return TR_NOOP("You are not CJ. Choose him under F5 > Player > Skin first.");
            if (const uint32_t wanted = rd32(rd32(ped + s::kPedPlayerData)); sa_guest::inRam(wanted, s::kWantedStars + 4u) && rd32(wanted + s::kWantedStars) > 0)
                return TR_NOOP("Not while the police are after you.");
            if (!w::pieceListRead())
                return TR_NOOP("The game's price list was not found");
            return "";
        }

        void askSight()
        {
            g_asked = g_clear = 0;
            for (int k = 0; k < kDirections; ++k)
            {
                const float h = rdf(g_ped + n::kPedHeading) + kStep * static_cast<float>(k);
                script::call(kSightClear, {f(g_at[0]), f(g_at[1]), f(g_at[2] + 0.3f), f(g_at[0] - std::sin(h) * kLookFrom), f(g_at[1] + std::cos(h) * kLookFrom), f(g_at[2] + 0.4f), i(1), i(1), i(0), i(1), i(0)},
                             [k](const script::Result &r) {
                                 ++g_asked;
                                 if (r.ok && r.cond != 0)
                                     g_clear |= 1 << k;
                             });
            }
        }
        // the direction nearest to where he looks with nothing in the way of the camera, and to both sides of it
        float clearHeading()
        {
            const auto clear = [](int k) { return (g_clear >> ((k + kDirections) % kDirections) & 1) != 0; };
            const float h = rdf(g_ped + n::kPedHeading);
            for (const bool sides : {true, false})
                for (int far = 0; far <= kDirections / 2; ++far)
                    for (const int k : {far, -far})
                        if (clear(k) && (!sides || (clear(k - 1) && clear(k + 1))))
                            return h + kStep * static_cast<float>(k);
            return h;
        }

        void begin(uint32_t ped, bool first)
        {
            g_ped = ped, g_handle = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped);
            entityPosition(ped, g_at);
            const uint32_t desc = descOf(ped);
            for (uint32_t k = 0; k < s::kDescWords; ++k)
                g_was[k] = rd32(desc + 4u * k);
            g_wasFat = rdf(s::kStatFat), g_wasMuscle = rdf(s::kStatMuscle);
            {
                std::lock_guard<std::mutex> lock(g_mu);
                for (int p = 0; p < kParts; ++p)
                    g_look[static_cast<size_t>(p)] = w::pieceWorn(p);
                g_sent = g_look;
            }
            g_proofs = sa_guest::rd8(ped + a::kPhysProofs) & a::kPhysProofsAll;
            const uint32_t slot = sa_guest::rd8(ped + n::kPedWeaponSlot);
            g_gun = slot < n::kWeaponSlots ? static_cast<int>(rd32(ped + n::kPedWeapons + slot * n::kWeaponStride)) : 0;
            if (g_gun)
                run(kSetWeapon, {i(g_handle), i(0)});
            run(kFreezeChar, {i(g_handle), i(1)});
            run(kStandStill, {i(g_handle), i(3600000)}); // without a task the game keeps a standing player within 65 degrees of the camera's line: his back is never seen
            run(kShowHud, {i(0)});
            run(kShowRadar, {i(0)});
            trainer::setShield(true);
            g_healthPart = std::clamp(rdf(ped + n::kPedHealth) / std::max(1.0f, rdf(ped + n::kPedMaxHealth)), 0.01f, 1.0f);
            g_base = g_faces = rdf(ped + n::kPedHeading), g_turn = 0, g_eye = {}, g_focus = 0, g_shownFor = 0, g_turnBy = 0.0f, g_fat = g_muscle = -1.0f;
            g_focusAt = g_last = sa_clock::nowMsF();
            askSight();
            g_first = first, g_up = true, g_showPage = true;
            std::fprintf(stderr, "[createcj] open%s\n", first ? ": a new free roam" : "");
        }

        void wearShown(int part)
        {
            std::lock_guard<std::mutex> lock(g_mu);
            const Look want = shownFor(g_look, part, w::plainPiece(Torso));
            for (int p = 0; p < kParts; ++p)
                if (const auto k = static_cast<size_t>(p); want[k] != g_sent[k] && want[k] != kUnknown)
                    w::putPieceOn(p, want[k]), g_sent[k] = want[k];
        }
        // The shops note what was bought: only that hangs in the wardrobe at home. Hair and tattoos do not.
        void noteBought()
        {
            std::lock_guard<std::mutex> lock(g_mu);
            for (int p = 0; p < kParts; ++p)
                if (const uint32_t key = p == Haircut || tattoo(p) ? 0u : static_cast<uint32_t>(w::pieceKey(p, g_look[static_cast<size_t>(p)])))
                    for (uint32_t k = 0; k < s::kShopItems; ++k)
                        if (rd32(s::kShopKeys + 4u * k) == key)
                            sa_guest::wr8(s::kShopBought + k, 1);
        }
        // `there`: the person who was dressed is still the player's
        void endCreating(bool keep, bool there, const char *how)
        {
            g_up = false;
            const bool fights = fight::fighting();
            if (!fights)
                trainer::setShield(false);
            run(kShowHud, {i(1)});
            run(kShowRadar, {i(1)});
            run(kClearHelp, {});
            std::fprintf(stderr, "[createcj] closed: %s\n", how);
            if (!there)
                return;
            if (!fights) // the shield fills it up: this is no first aid
                wrf(g_ped + n::kPedHealth, std::fmin(rdf(g_ped + n::kPedHealth), g_healthPart * rdf(g_ped + n::kPedMaxHealth)));
            if (keep)
                wearShown(-1), noteBought();
            else
            {
                const uint32_t desc = descOf(g_ped);
                for (uint32_t k = 0; desc && k < s::kDescWords; ++k)
                    sa_guest::wr32(desc + 4u * k, g_was[k]);
                wrf(s::kStatFat, g_wasFat), wrf(s::kStatMuscle, g_wasMuscle);
                w::buildAgain();
            }
            run(kClearTasks, {i(g_handle)});
            run(kFreezeChar, {i(g_handle), i(0)});
            if (g_gun)
                run(kSetWeapon, {i(g_handle), i(g_gun)});
            sa_guest::wr8(g_ped + a::kPhysProofs, static_cast<uint8_t>((sa_guest::rd8(g_ped + a::kPhysProofs) & ~a::kPhysProofsAll) | g_proofs));
            run(kSetHeading, {i(g_handle), f((g_base - std::atan(g_free * camview::readView().tanH) + g_turn) * 57.29578f)});
            run(kCameraBehind, {});
        }

        // the view for what is picked: the height over his middle, how far away, how far he turns
        struct View
        {
            float height, away, turn;
        };
        View viewOf(int focus)
        {
            constexpr float kSide = 1.35f, kBack = 3.14159265f;
            const int part = focus >= 1 && focus <= kParts ? focus - 1 : -1;
            switch (part)
            {
            case Torso: return {0.25f, 1.9f, 0};
            case Haircut: case Glasses: case Hat: return {0.68f, 1.15f, 0};
            case Necklace: return {0.45f, 1.2f, 0};
            case Legs: return {-0.35f, 2.1f, 0};
            case Shoes: return {-0.75f, 1.5f, 0.4f};
            case Watch: return {0.05f, 1.6f, -kSide * 0.6f};
            case 4: case 5: return {0.25f, 1.5f, -kSide}; // the left arm
            case 6: case 7: return {0.25f, 1.5f, kSide};
            case 8: return {0.3f, 1.6f, kBack};
            case 9: case 10: return {0.35f, 1.4f, 0};
            case 11: return {0.1f, 1.4f, 0};
            case 12: return {0.05f, 1.5f, kBack};
            default: return {0.0f, 2.9f, 0};
            }
        }

        // the page's wish for his fat and muscle; true: it is another body now
        bool takeBody()
        {
            bool body = false;
            for (const auto &[wish, stat] : {std::pair{&g_fat, s::kStatFat}, std::pair{&g_muscle, s::kStatMuscle}})
                if (const float to = wish->exchange(-1.0f); to >= 0.0f)
                    wrf(stat, std::fmin(to, kBodyMost)), body = true;
            return body;
        }
        // `createcj wear`, with the screen closed: he plays on in it
        void dressAsTold()
        {
            {
                std::lock_guard<std::mutex> lock(g_mu);
                if (!g_dresses)
                    return;
                g_dresses = false;
                for (int p = 0; p < kParts; ++p)
                    if (const int piece = g_dress[static_cast<size_t>(p)]; piece != kUnknown && piece != w::pieceWorn(p))
                        w::putPieceOn(p, piece);
            }
            if (takeBody())
                w::buildAgain();
        }

        void frame()
        {
            const uint32_t ped = cjNow();
            const double now = sa_clock::nowMsF();
            Want want = g_want.exchange(Want::Nothing);
            if (g_waits && ped && want == Want::Nothing && !*whyNoCreating(ped))
                g_waits = false, want = Want::OpenFirst;
            else if (g_waits && now > g_waitUntil)
                g_waits = false; // F2 has it
            if (!g_up)
            {
                if (ped)
                    dressAsTold();
                if (want != Want::Open && want != Want::OpenFirst)
                    return;
                const char *no = whyNoCreating(ped);
                if (!g_askedAt)
                    g_askedAt = now;
                const May may = *no ? May::No : mayLookAway(want == Want::OpenFirst, canBeHurt(), sinceHurt(), hitUnderWay(), now - g_askedAt);
                if (may == May::Wait)
                    return g_want = want, void();
                g_askedAt = 0;
                if (may == May::No && !*no)
                    no = TR_NOOP("You and another player have just hurt each other. Try again in 10 seconds.");
                {
                    std::lock_guard<std::mutex> lock(g_mu);
                    g_why = no;
                }
                if (*no)
                    return trainer::showToast(ui::gametext::trs(no));
                return begin(ped, want == Want::OpenFirst);
            }
            float pos[3] = {};
            if (ped)
                entityPosition(ped, pos);
            if (!ped || ped != g_ped || pedOf(g_handle) != ped || !(rdf(ped + n::kPedHealth) > 0.0f))
                return endCreating(true, ped && ped == g_ped, "another world");
            if (want == Want::Undo && w::building())
                return g_want = Want::Undo, void(); // the last piece is still on its way to him
            if (want == Want::Undo)
                return endCreating(false, true, "as before");
            if (want == Want::Keep)
                return endCreating(true, true, "kept");
            if (fight::fighting() || watch::ghosting() || rd32(ped + n::kPedFlags) & n::kPedInVehicle || rd32(a::kCurrArea) || metresApart(pos, g_at) > 3.0f)
                return endCreating(true, true, "something else began");

            const float still[3] = {};
            sa_guest::wr8(ped + a::kPhysProofs, static_cast<uint8_t>(sa_guest::rd8(ped + a::kPhysProofs) | a::kPhysProofsAll));
            writeVec(ped + n::kMoveSpeed, still);
            if (g_asked == kDirections)
                g_base = clearHeading(), g_asked = 0;

            // what is picked now; the clothes in the way come off when it stays picked for a moment
            const int focus = g_focus;
            if (focus != g_shownFor)
            {
                if (viewOf(focus).turn != viewOf(g_shownFor).turn || focus == 0)
                    g_turn = 0;
                g_shownFor = focus, g_focusAt = now;
            }
            wearShown(now - g_focusAt > 350.0 && focus >= 1 && focus <= kParts ? focus - 1 : -1);
            if (takeBody())
                w::buildAgain();

            g_turn = sa_net::Interpolator::wrapAngle(g_turn + g_turnBy.exchange(0.0f));
            run(kClearHelp, {}); // the game tells of every change of his body
            // the camera stands beside the line to him, so that he is beside the page: he looks at it, not past it
            const float across = std::atan(g_free * camview::readView().tanH);
            const float heading = sa_net::Interpolator::wrapAngle(g_base - across + viewOf(focus).turn + g_turn);
            const float left = sa_net::Interpolator::wrapAngle(heading - g_faces);
            const float part = 1.0f - std::exp(-static_cast<float>(std::clamp(now - g_last, 0.0, 200.0)) * 0.009f);
            g_last = now;
            g_faces = std::fabs(left) < 0.03f ? heading : sa_net::Interpolator::wrapAngle(g_faces + left * part); // round in a third of a second, not in a jump
            g_left = sa_net::Interpolator::wrapAngle(heading - rdf(ped + n::kPedHeading));
            if (std::fabs(sa_net::Interpolator::wrapAngle(g_faces - rdf(ped + n::kPedHeading))) > 0.005f)
            {
                turnPerson(ped, g_faces);
                run(kSetHeading, {i(g_handle), f(g_faces * 57.29578f)});
            }
        }

        // ---- the page (main thread) ----
        int g_list = -1; // the part whose whole list is shown
        void openPart(int part) { g_list = part; }

        void choosePiece(int part, int piece)
        {
            std::lock_guard<std::mutex> lock(g_mu);
            pickPiece(g_look, part, piece);
        }
        int pieceOf(int part)
        {
            std::lock_guard<std::mutex> lock(g_mu);
            return g_look[static_cast<size_t>(part)];
        }
        Row pieceRow(int part)
        {
            Row r{Row::Choice, w::bodyPartLabel(part), w::pieceLabel(part, pieceOf(part)), TR_NOOP("Left / Right, or < and >: the next one. Enter, or a tap on its name: the whole list."), [part] { openPart(part); }, [part](int d) {
                      choosePiece(part, nextPiece(pieceOf(part), d, w::piecesFor(part), w::plainPiece(part) < 0));
                  }};
            r.id = part + 1;
            return r;
        }
        Row bodyRow(const char *label, int id, uint32_t stat, std::atomic<float> &wish, const char *help)
        {
            const float asked = wish.load(), now = asked >= 0.0f ? asked : rdf(stat);
            const auto turn = [&wish, now](int d) { wish = bodyStep(now, d); };
            Row r{Row::Choice, label, fmt<16>("%d %%", percentOf(now)), help, [turn] { turn(1); }, turn};
            r.id = id;
            return r;
        }
        void closeCreate(bool keep)
        {
            g_want = keep ? Want::Keep : Want::Undo;
            g_page.leaveToGame();
        }

        ui::rowpage::Content createContent(bool opened)
        {
            if (opened)
                g_list = -1;
            ui::rowpage::Content c;
            c.aside = true;
            c.headColour = ui::theme::palette().dim;
            c.state = fmt<64>("first=%d building=%d ", g_first.load() ? 1 : 0, w::building() ? 1 : 0);
            if (g_list >= 0)
            {
                const int part = g_list, now = pieceOf(part);
                c.view = part + 1, c.title = w::bodyPartLabel(part), c.back = [] { g_list = -1; };
                c.head = ui::gametext::trs(TR_NOOP("Enter, or a tap, puts it on. Back returns to CJ."));
                c.start = now - (w::plainPiece(part) < 0 ? kNothing : 0);
                for (int k = w::plainPiece(part) < 0 ? kNothing : 0; k < w::piecesFor(part); ++k)
                {
                    c.rows.push_back({Row::Action, w::pieceLabel(part, k), k == now ? TR_NOOP("wearing") : "", "", [part, k] { choosePiece(part, k); }, {}});
                    c.rows.back().id = part + 1;
                }
                if (c.rows.empty())
                    c.rows.push_back({Row::Info, TR_NOOP("Nothing"), "", "", {}, {}});
                return c;
            }
            const bool first = g_first;
            c.head = ui::gametext::trs(first ? TR_NOOP("Your free roam begins with him. Nothing here costs money, and your story save has its own CJ.") : TR_NOOP("The others play on and see you stand here. Nobody can hurt you meanwhile."));
            const auto heading = [&c](const char *t) { c.rows.push_back({Row::Heading, t, "", "", {}, {}}); };
            c.rows.push_back({Row::Action, first ? TR_NOOP("Start") : TR_NOOP("Done"), "", TR_NOOP("Goes on with CJ as he is now. He is in your save the next time you save."), [] { closeCreate(true); }, {}});
            c.rows.push_back({Row::Action, first ? TR_NOOP("Skip") : TR_NOOP("Undo everything"), "", first ? TR_NOOP("Starts with CJ as the game has him. This screen stays in the menu: F2 > Create your CJ.") : TR_NOOP("CJ is as he was before you opened this."),
                              [] { closeCreate(false); }, {}});
            const auto turn = [](int d) { g_turnBy = g_turnBy + static_cast<float>(d) * 0.5236f; };
            c.rows.push_back({Row::Choice, TR_NOOP("Turn CJ"), "", TR_NOOP("Left / Right. Or drag beside the list, or hold L2 / R2."), [turn] { turn(1); }, turn});
            c.rows.back().id = kIdTurn;
            heading(TR_NOOP("Hair and clothes"));
            for (const int p : {Haircut, Torso, Legs, Shoes, Hat, Glasses, Necklace, Watch, Costume})
                c.rows.push_back(pieceRow(p));
            heading(TR_NOOP("CJ's body"));
            c.rows.push_back(bodyRow(TR_NOOP("Fat"), kIdFat, s::kStatFat, g_fat, TR_NOOP("As from eating. Too much makes CJ slow. Sport takes it off again.")));
            c.rows.push_back(bodyRow(TR_NOOP("Muscle"), kIdMuscle, s::kStatMuscle, g_muscle, TR_NOOP("As from the gym. It makes CJ's blows harder.")));
            heading(TR_NOOP("Tattoos"));
            for (int p = FirstTattoo; p <= LastTattoo; ++p)
                c.rows.push_back(pieceRow(p));
            return c;
        }

        // CJ turns with a drag (finger or mouse) that began beside the page, and while L2 / R2 is held
        void turnByHand()
        {
            static bool dragging = false, was = false;
            static float x = 0;
            const ui::touchmenu::Pointer p = ui::touchmenu::pointer();
            if (p.down && !was)
                dragging = !g_page.covers(p.x, p.y), x = p.x;
            if (p.down && dragging && ImGui::GetMainViewport()->Size.y > 0.0f)
                g_turnBy = g_turnBy + (p.x - x) * 4.0f / ImGui::GetMainViewport()->Size.y;
            x = p.x, was = p.down;
            const ui::padnav::Tracker &pad = ui::padnav::tracker();
            if (const int d = pad.down(ui::padnav::PageNext) - pad.down(ui::padnav::PagePrev))
                g_turnBy = g_turnBy + static_cast<float>(d) * 2.4f * std::fmin(ImGui::GetIO().DeltaTime, 0.1f);
        }
    }

    namespace
    {
        // "P0,P1,...,P17 [FAT MUSCLE]", as `info` gives look=, fat= and muscle=; "" when it was taken
        const char *wearByNumbers(const std::string &text)
        {
            if (g_up)
                return "the screen is open";
            if (!w::pieceListRead())
                return "no price list yet";
            Look look{};
            float body[2] = {-1.0f, -1.0f};
            const char *at = text.c_str();
            for (int p = 0; p < kParts; ++p)
            {
                char *end = nullptr;
                const long piece = std::strtol(at, &end, 10);
                if (end == at || (p + 1 < kParts && *end != ','))
                    return "18 numbers with commas, please";
                if (!mayWear(static_cast<int>(std::clamp(piece, -1000L, 100000L)), w::piecesFor(p), w::plainPiece(p) < 0))
                    return "no such piece";
                look[static_cast<size_t>(p)] = static_cast<int>(piece);
                at = p + 1 < kParts ? end + 1 : end;
            }
            if (const int n = std::sscanf(at, "%f %f", &body[0], &body[1]); n > 0 && (n != 2 || !(body[0] >= 0.0f && body[0] <= kBodyMost && body[1] >= 0.0f && body[1] <= kBodyMost)))
                return "fat and muscle: 0 to 1000 each";
            std::lock_guard<std::mutex> lock(g_mu);
            g_dress = look, g_dresses = true, g_fat = body[0], g_muscle = body[1];
            return "";
        }
    }

    bool offered() { return g_on; }
    bool creating() { return g_up || g_waits || g_want.load() == Want::Open || g_want.load() == Want::OpenFirst; }
    bool createShown() { return g_page.shown(); }
    void newWorld()
    {
        if (g_on)
            g_waits = true, g_waitUntil = sa_clock::nowMsF() + 30000.0;
    }
    void openCreate()
    {
        ui::closeSettingsMenu();
        g_want = Want::Open;
    }
    void drawCreate()
    {
        if (!g_on)
            return;
        static bool shown = false;
        if (g_showPage.exchange(false))
            g_page.show(false);
        g_page.draw(&createContent);
        const bool now = g_page.shown();
        if (now && !g_up) // the game's side ended it, or the control channel opened the page alone
        {
            if (shown)
                g_page.leaveToGame();
            else if (g_page.leaveToGame(), g_want == Want::Nothing)
                g_want = Want::Open;
        }
        else if (now)
            g_focus = g_page.pickedId(), g_free = g_page.freeMiddle(), turnByHand();
        else if (shown && g_want == Want::Nothing) // Esc, B, the X: what was picked stays
            g_want = Want::Keep;
        shown = g_page.shown();
    }

    bool createCamera(float src[3], float front[3], float up[3])
    {
        const uint32_t ped = g_up ? cjNow() : 0;
        if (!ped || ped != g_ped)
            return false;
        const View v = viewOf(g_focus);
        const double now = sa_clock::nowMsF();
        const float k = g_eye.have ? 1.0f - std::exp(-static_cast<float>(std::clamp(now - g_eye.last, 0.0, 100.0)) * 0.006f) : 1.0f;
        g_eye.have = true, g_eye.last = now;
        g_eye.height += (v.height - g_eye.height) * k, g_eye.away += (v.away - g_eye.away) * k, g_eye.across += (g_free - g_eye.across) * k;
        float at[3];
        entityPosition(ped, at);
        const float to[3] = {-std::sin(g_base), std::cos(g_base), 0.0f};                          // from him to the camera
        const float right[3] = {-to[1], to[0], 0.0f};                                             // of the picture
        const float aside = g_eye.away * g_eye.across * camview::readView().tanH;                 // the camera goes left of him: he stands right
        const float rise = 0.06f * g_eye.away;
        for (int k2 = 0; k2 < 3; ++k2)
        {
            src[k2] = at[k2] + to[k2] * g_eye.away - right[k2] * aside;
            front[k2] = -to[k2];
        }
        src[2] += g_eye.height + rise;
        const float down = rise / g_eye.away, len = std::sqrt(1.0f + down * down);
        front[0] /= len, front[1] /= len, front[2] = -down / len;
        up[0] = right[1] * front[2] - right[2] * front[1];
        up[1] = right[2] * front[0] - right[0] * front[2];
        up[2] = right[0] * front[1] - right[1] * front[0];
        return true;
    }

    void install()
    {
        g_on = freeroam::freeroamChosen() && !sa_env::off("SA_NET_CREATECJ") && trainer::guestAvailable();
        if (!g_on)
            return;
        trainer::addFrameCallback(frame);
        g_page.install([](const std::string &verb, const std::string &rest, const std::function<void(const std::string &)> &reply) {
            if (verb == "turn")
                return g_turnBy = static_cast<float>(std::atof(rest.c_str())) * 0.0174533f, reply("ok"), true;
            if (verb == "wear")
            {
                const char *no = wearByNumbers(rest);
                return reply(*no ? std::string("err ") + no : "ok"), true;
            }
            if (verb != "info")
                return false;
            std::string t = fmt<128>("ok up=%d waits=%d first=%d building=%d focus=%d fat=%.0f muscle=%.0f left=%.2f", g_up.load() ? 1 : 0, g_waits.load() ? 1 : 0, g_first.load() ? 1 : 0, w::building() ? 1 : 0, g_focus.load(),
                                     rdf(s::kStatFat), rdf(s::kStatMuscle), g_left);
            std::lock_guard<std::mutex> lock(g_mu);
            for (int p = 0; p < kParts; ++p)
                t += fmt<32>("%s%d", p ? "," : " look=", g_look[static_cast<size_t>(p)]);
            for (int p = 0; p < kParts; ++p)
                t += fmt<32>("%s%d", p ? "," : " worn=", w::pieceListRead() ? w::pieceWorn(p) : kUnknown);
            return reply(t + " why=" + g_why), true;
        });
    }
}
