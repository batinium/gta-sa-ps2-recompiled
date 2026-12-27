// See core/achievements/page.h.
#include "core/achievements/page.h"

#include "core/achievements/game.h"
#include "core/achievements/catalog.h" // the header text and the row rank the launcher's page uses too
#include "platform/platform.h"
#include "platform/second_screen.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "core/achievements/card.h"
#include "ui/gametext.h"
#include "ui/list_scroll.h"
#include "ui/menu_host.h" // returnToTab
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/pad_typer.h"
#include "ui/png_picture.h"
#include "ui/prompts.h"
#include "ui/settings_menu.h"
#include "ui/theme.h"
#include "util/str.h"

#include "imgui.h"
#include "imgui_internal.h" // the text widget's own copies of what was typed (wipeTypedText)

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace ui::achpage
{
    namespace
    {
        namespace tm = ui::touchmenu;
        namespace th = ui::theme;
        namespace ach = core::ach;
        using gametext::tagged; // a text with a name or a count in it: shown in the menu language (ui/gametext.h)
        const char *word(const char *english) { return gametext::tr(english).c_str(); } // for the plain Dear ImGui calls

        enum class View { All, Locked, Unlocked, Account };
        constexpr const char *kViewNames[] = {"all", "locked", "unlocked", "account"};

        std::atomic<bool> g_open{false};
        bool g_fromMenu = false;   // opened from F2's first page
        std::string g_returnTab;   // opened from F5: closing opens that tab again
        View g_view = View::All;
        int g_sel = 0, g_accSel = 0;       // the selected row of the list / of the Account view
        float g_off = 0.0f, g_accOff = 0.0f; // scroll positions (pixels)
        tm::Gesture g_gesture;
        std::string g_message;   // the last thing the page did ("Signing in...", "Signed out")
        double g_messageUntil = 0.0;
        double g_confirmSignOut = 0.0;

        // the control channel's requests, taken by the next frame (its thread is not the main thread)
        std::atomic<int> g_cmdOpen{0}, g_cmdView{0}, g_cmdSel{-1}, g_cmdSignIn{0}, g_cmdDummy{0}, g_cmdShow{-1};
        std::atomic<float> g_cmdScroll{-1.0f};
        std::mutex g_stateMu;
        std::string g_state = "closed";

        // ---- the rows: the snapshot of the set, made safe to draw and put in the page's order --------------------------------------
        struct Row
        {
            uint32_t id = 0;
            std::string title, description, progress, badgeUrl, badgeLockedUrl;
            int points = 0, rank = 1; // rank: 0 almost there, 1 locked, 2 unlocked
            float percent = 0.0f;
            bool unlocked = false, waiting = false;
            int64_t when = 0;
        };
        std::vector<Row> g_rows;
        std::vector<int> g_shown;      // g_rows indexes of the current filter, in order
        double g_rowsAt = -10.0;
        uint32_t g_counts[3] = {0, 0, 0}; // all, locked, unlocked
        ach::Info g_info;

        void rebuildRows()
        {
            const std::vector<ach::AchievementInfo> list = core::achievements::achievementList();
            std::vector<Row> rows;
            rows.reserve(list.size());
            for (const ach::AchievementInfo &a : list)
            {
                if (a.bucket == ach::AchievementInfo::Unsupported || a.bucket == ach::AchievementInfo::Unofficial)
                    continue; // only the core set counts here
                Row r;
                r.id = a.id;
                r.title = achcard::sanitizeText(a.title, achcard::kMaxTitleBytes);
                r.description = achcard::sanitizeText(a.description, achcard::kMaxDescriptionBytes);
                r.progress = achcard::sanitizeText(a.progress, achcard::kMaxProgressBytes);
                r.badgeUrl = a.badgeUrl;
                r.badgeLockedUrl = a.badgeLockedUrl;
                r.points = static_cast<int>(std::min<uint32_t>(a.points, 100000u));
                r.percent = std::clamp(a.percent, 0.0f, 100.0f);
                r.unlocked = a.unlocked;
                r.waiting = a.bucket == ach::AchievementInfo::Unsynced;
                r.when = a.unlockTime;
                r.rank = ach::listRank(a.unlocked, a.bucket == ach::AchievementInfo::AlmostThere);
                rows.push_back(std::move(r));
            }
            std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.rank < b.rank; }); // almost there, locked, unlocked
            g_rows = std::move(rows);
            g_counts[0] = static_cast<uint32_t>(g_rows.size());
            g_counts[1] = g_counts[2] = 0;
            for (const Row &r : g_rows)
                ++g_counts[r.unlocked ? 2 : 1];
        }
        void refilter()
        {
            g_shown.clear();
            for (size_t i = 0; i < g_rows.size(); ++i)
                if (g_view == View::All || (g_view == View::Locked && !g_rows[i].unlocked) || (g_view == View::Unlocked && g_rows[i].unlocked))
                    g_shown.push_back(static_cast<int>(i));
            if (g_sel >= static_cast<int>(g_shown.size()))
                g_sel = std::max(0, static_cast<int>(g_shown.size()) - 1);
        }

        // A sign-in is kept on this device (made here or in the launcher), also while the game still connects with it, is offline or
        // does not support this disc: the page never offers to sign in again then.
        bool accountKept()
        {
            return g_info.state != ach::State::Off && g_info.state != ach::State::SignedOut && g_info.state != ach::State::SignInAgain;
        }

        // ---- text of the header and the state line ---------------------------------------------------------------------------------
        std::string summaryLine()
        {
            if (g_info.achievements == 0)
                return TR_NOOP("Casual mode: unlocks are earned on this game only, never in hardcore.");
            return tagged("{0} of {1} unlocked, {2} of {3} points, casual", // = ach::kHeaderFormat (the extractor needs the literal here)
                          {std::to_string(g_info.unlocked), std::to_string(g_info.achievements), std::to_string(g_info.setPointsUnlocked), std::to_string(g_info.setPoints)});
        }
        std::string stateLine(ImU32 &col)
        {
            const th::Palette &P = th::palette();
            col = P.text;
            const std::string user = achcard::sanitizeText(g_info.user, 40);
            switch (g_info.state)
            {
            case ach::State::Off: col = P.dim; return TR_NOOP("Achievements are off.");
            case ach::State::SignedOut:
                col = P.dim;
                return g_info.message.empty() ? std::string(TR_NOOP("Signed out.")) : tagged("Signed out. {0}", {g_info.message});
            case ach::State::SigningIn: col = P.accent; return TR_NOOP("Signing in...");
            case ach::State::SignedIn: col = P.green; return user.empty() ? std::string(TR_NOOP("Signed in.")) : tagged("Signed in as {0}", {user});
            case ach::State::Offline:
                col = P.gold;
                return g_info.unsynced > 0 ? tagged("Offline, {0} waiting to be sent.", {std::to_string(g_info.unsynced)})
                                           : tagged("Offline: trying again quietly. {0}", {g_info.message});
            case ach::State::Locked:
                col = P.red;
                return tagged("Paused by strict eligibility: {0}. Restart the game to earn achievements.", {achcard::sanitizeText(g_info.lockReason, 80)});
            case ach::State::Unsupported: col = P.gold; return TR_NOOP("Not supported: this version of the game has no achievements.");
            case ach::State::SignInAgain: col = P.gold; return tagged("Sign in again: {0}", {g_info.message.empty() ? std::string(TR_NOOP("your sign-in expired.")) : g_info.message});
            }
            return "";
        }
        // what the one button next to the state line does ("" = none)
        std::string primaryLabel()
        {
            switch (g_info.state)
            {
            case ach::State::Off: return TR_NOOP("Turn on");
            case ach::State::SignedOut:
            case ach::State::SignInAgain: return TR_NOOP("Sign in");
            default: return "";
            }
        }

        // ---- badge pictures: on demand, a few new ones a frame, the least recently used leave ------------------------------------------
        struct Tex
        {
            ImTextureData *td = nullptr;
            bool failed = false;
            uint64_t used = 0;
        };
        std::map<std::string, Tex> g_tex;
        std::vector<ImTextureData *> g_retired;
        uint64_t g_frame = 0;
        int g_texBudget = 0;
        constexpr size_t kMaxTextures = 96;

        void retire(ImTextureData *t)
        {
            t->Status = t->Status == ImTextureStatus_WantCreate ? ImTextureStatus_Destroyed : ImTextureStatus_WantDestroy;
            t->UnusedFrames = 1;
            g_retired.push_back(t);
        }
        void sweepTextures()
        {
            for (size_t i = 0; i < g_retired.size();)
            {
                if (g_retired[i]->Status == ImTextureStatus_Destroyed)
                {
                    ImGui::UnregisterUserTexture(g_retired[i]);
                    IM_DELETE(g_retired[i]);
                    g_retired.erase(g_retired.begin() + static_cast<long>(i));
                }
                else
                    ++i;
            }
        }
        void dropAllTextures()
        {
            for (auto &kv : g_tex)
                if (kv.second.td)
                    retire(kv.second.td);
            g_tex.clear();
        }
        // the picture of `url`, or null (a placeholder is drawn): asks for the download the first time, creates the texture when the bytes are there
        ImTextureData *textureOf(const std::string &url)
        {
            if (url.empty())
                return nullptr;
            Tex &t = g_tex[url];
            t.used = g_frame;
            if (t.td || t.failed || g_texBudget <= 0)
                return t.td;
            const std::string png = core::achievements::badge(url); // starts the download on the first ask; "" until it arrived
            if (png.empty())
                return nullptr;
            --g_texBudget;
            int width = 0, height = 0;
            std::vector<uint8_t> rgba;
            std::string why;
            if (!ui::thumbnailOfPng(std::vector<uint8_t>(png.begin(), png.end()), width, height, rgba, why) || width <= 0 || height <= 0)
            {
                t.failed = true;
                return nullptr;
            }
            ImTextureData *td = IM_NEW(ImTextureData)();
            td->Create(ImTextureFormat_RGBA32, width, height);
            std::memcpy(td->Pixels, rgba.data(), rgba.size());
            ImGui::RegisterUserTexture(td);
            t.td = td;
            if (g_tex.size() > kMaxTextures) // the least recently used one that is not in view goes
            {
                auto oldest = g_tex.end();
                for (auto it = g_tex.begin(); it != g_tex.end(); ++it)
                    if (it->second.used + 2 < g_frame && (oldest == g_tex.end() || it->second.used < oldest->second.used))
                        oldest = it;
                if (oldest != g_tex.end())
                {
                    if (oldest->second.td)
                        retire(oldest->second.td);
                    g_tex.erase(oldest);
                }
            }
            return td;
        }

        // ---- the sign-in box --------------------------------------------------------------------------------------------------------
        constexpr int kUserBuf = 65, kPassBuf = 129;
        struct Form
        {
            bool open = false, show = false, focusUser = false, userActive = false, passActive = false;
            char user[kUserBuf] = {};
            char pass[kPassBuf] = {};
            int field = 0; // pad typing: 0 user, 1 password
            std::string note;
        } g_form;
        ui::padtype::Buttons g_pad;
        ui::padtype::Typer g_typer;

        void wipeBytes(void *p, size_t n)
        {
            volatile unsigned char *v = static_cast<volatile unsigned char *>(p);
            for (size_t i = 0; i < n; ++i)
                v[i] = 0;
        }
        // The text widget keeps its own copy of what it edits (and of the text to go back to): zero those too.
        void wipeTypedText()
        {
            if (!ImGui::GetCurrentContext())
                return;
            ImGuiContext &g = *ImGui::GetCurrentContext();
            ImGuiInputTextState &st = g.InputTextState;
            if (st.TextA.Data)
                wipeBytes(st.TextA.Data, static_cast<size_t>(st.TextA.Size));
            if (st.TextToRevertTo.Data)
                wipeBytes(st.TextToRevertTo.Data, static_cast<size_t>(st.TextToRevertTo.Size));
            if (st.CallbackTextBackup.Data)
                wipeBytes(st.CallbackTextBackup.Data, static_cast<size_t>(st.CallbackTextBackup.Size));
            st.TextLen = 0;
            ImGuiInputTextDeactivatedState &ds = g.InputTextDeactivatedState;
            if (ds.TextA.Data)
                wipeBytes(ds.TextA.Data, static_cast<size_t>(ds.TextA.Size));
            ds.ID = 0;
            ImGuiIO &io = ImGui::GetIO();
            if (io.InputQueueCharacters.Data) // a typed character waits here until the next frame
                wipeBytes(io.InputQueueCharacters.Data, static_cast<size_t>(io.InputQueueCharacters.Capacity) * sizeof(ImWchar));
        }
        void wipePassword()
        {
            wipeBytes(g_form.pass, sizeof g_form.pass);
            wipeTypedText();
        }
        void hideSignInBox()
        {
            if (!g_form.open)
                return;
            ImGui::ClearActiveID();
            wipeBytes(g_form.user, sizeof g_form.user);
            wipePassword();
            g_form.open = g_form.show = g_form.userActive = g_form.passActive = false;
            present::setCaptureHiddenList(nullptr, 1);
            ui::overlay::swallow();
        }
        void showSignInBox()
        {
            if (g_form.open)
                return;
            wipePassword();
            std::snprintf(g_form.user, sizeof g_form.user, "%s", g_info.state == ach::State::SignInAgain ? g_info.user.c_str() : "");
            g_form.open = true;
            g_form.show = false;
            g_form.focusUser = !tm::touchMode();
            g_form.field = 0;
            ui::overlay::swallow();
        }
        void submitSignIn()
        {
            std::string user = g_form.user;
            std::string pass = g_form.pass; // a copy for the one call, wiped by it
            ImGui::ClearActiveID();
            wipeBytes(g_form.pass, sizeof g_form.pass);
            wipeTypedText();
            const bool started = !user.empty() && !pass.empty() && core::achievements::signIn(user, pass);
            wipeBytes(&pass[0], pass.size());
            pass.clear();
            if (started)
            {
                g_message = TR_NOOP("Signing in...");
                g_messageUntil = ImGui::GetTime() + 4.0;
                hideSignInBox();
            }
            else
            {
                g_form.note = user.empty() ? TR_NOOP("Type your RetroAchievements user name.") : TR_NOOP("Type your password.");
            }
        }

        void flash(const std::string &text)
        {
            g_message = text;
            g_messageUntil = ImGui::GetTime() + 4.0;
        }
        void leavePage()
        {
            if (!g_open.load())
                return;
            hideSignInBox();
            g_open = false;
            dropAllTextures();
            ui::overlay::closed();
            if (g_fromMenu)
                ui::resumeSettingsMenu();
            else if (!g_returnTab.empty())
                ui::host::returnToTab(g_returnTab);
            g_fromMenu = false;
            g_returnTab.clear();
            std::lock_guard<std::mutex> l(g_stateMu);
            g_state = "closed";
        }

        // ---- the Account view's rows ---------------------------------------------------------------------------------------------
        struct AccRow
        {
            std::string label, value, help;
            int id = 0;
            bool on = false, toggle = false;
        };
        std::vector<AccRow> accountRows()
        {
            std::vector<AccRow> r;
            const bool on = g_info.state != ach::State::Off;
            r.push_back({TR_NOOP("Achievements"), on ? "On" : "Off", TR_NOOP("Switches RetroAchievements on or off for this game. Off sends nothing at all."), 0, on, true});
            const bool signedIn = accountKept();
            std::string who = signedIn && g_info.user.empty() ? std::string(TR_NOOP("Signing in...")) : signedIn ? achcard::sanitizeText(g_info.user, 40) : std::string(TR_NOOP("Signed out"));
            if (g_info.state == ach::State::SignInAgain)
                who = TR_NOOP("Sign in again");
            r.push_back({signedIn ? TR_NOOP("Sign out") : TR_NOOP("Sign in"), who,
                         signedIn ? TR_NOOP("Signs you out on this device (the launcher too). Press twice.")
                                  : TR_NOOP("Opens a box for your user name and password. The password is sent once and never kept; only a sign-in token is."),
                         1, false, false});
            r.push_back({TR_NOOP("Pop-ups"), achcard::popupsOn() ? "On" : "Off", TR_NOOP("A card when an achievement unlocks, progress moves, you sign in or cheats turn achievements off."), 2, achcard::popupsOn(), true});
            if (achcard::hasSound())
                r.push_back({TR_NOOP("Pop-up sound"), achcard::soundOn() ? "On" : "Off", TR_NOOP("A short sound when an achievement unlocks."), 3, achcard::soundOn(), true});
            const bool strict = core::achievements::strictEligibilitySelected();
            r.push_back({TR_NOOP("Strict local eligibility"), strict ? "On" : "Off",
                         TR_NOOP("Strict eligibility pauses achievements after gameplay changes. Casual eligibility allows them. Changes apply after restarting the game."),
                         4, strict, true});
            return r;
        }
        void activateAccount(int id)
        {
            switch (id)
            {
            case 0: core::achievements::setOn(g_info.state == ach::State::Off); break;
            case 1:
            {
                if (!accountKept())
                    showSignInBox();
                else if (ImGui::GetTime() < g_confirmSignOut)
                {
                    core::achievements::signOut();
                    g_confirmSignOut = 0.0;
                    flash(TR_NOOP("Signed out."));
                }
                else
                {
                    g_confirmSignOut = ImGui::GetTime() + 3.0;
                    flash(TR_NOOP("Press again to sign out."));
                }
                break;
            }
            case 2: settings::set("ui.achievement_popups", achcard::popupsOn() ? 0 : 1); break;
            case 3: settings::set("audio.achievement_sound", achcard::soundOn() ? 0 : 1); break;
            case 4:
                if (core::achievements::setStrictEligibility(!core::achievements::strictEligibilitySelected()))
                    flash(TR_NOOP("Restart the game to apply this choice."));
                else
                    flash(TR_NOOP("Couldn't save the choice."));
                break;
            default: break;
            }
        }

        std::string dateText(int64_t when)
        {
            if (when <= 0)
                return "";
            const std::time_t t = static_cast<std::time_t>(when);
            std::tm tmv{};
#if defined(_WIN32)
            gmtime_s(&tmv, &t);
#else
            gmtime_r(&t, &tmv);
#endif
            char b[32];
            std::strftime(b, sizeof b, "%Y-%m-%d", &tmv);
            return b;
        }

        // ---- drawing helpers ---------------------------------------------------------------------------------------------------------
        void drawBadgeOrMedal(ImDrawList *dl, const Row &r, float x, float y, float s)
        {
            const th::Palette &P = th::palette();
            ImTextureData *td = textureOf(r.unlocked ? r.badgeUrl : (r.badgeLockedUrl.empty() ? r.badgeUrl : r.badgeLockedUrl));
            if (td && td->Status != ImTextureStatus_Destroyed)
            {
                dl->AddImageRounded(td->GetTexRef(), ImVec2(x, y), ImVec2(x + s, y + s), ImVec2(0, 0), ImVec2(1, 1), r.unlocked ? IM_COL32_WHITE : th::rgba(190, 190, 190), s * 0.14f);
                return;
            }
            // the placeholder while the picture comes: a rounded square with a ring (a medal), the colour of the state
            const ImU32 tint = r.unlocked ? P.gold : P.dim;
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + s, y + s), P.header, s * 0.14f);
            dl->AddRect(ImVec2(x, y), ImVec2(x + s, y + s), th::withAlpha(tint, 0.6f), s * 0.14f);
            dl->AddCircle(ImVec2(x + s * 0.5f, y + s * 0.5f), s * 0.26f, th::withAlpha(tint, 0.85f), 0, std::max(1.5f, s * 0.07f));
        }
        void drawBar(ImDrawList *dl, float x0, float y0, float x1, float y1, float frac)
        {
            const th::Palette &P = th::palette();
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), P.track, (y1 - y0) * 0.5f);
            if (frac > 0.0f)
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + (x1 - x0) * std::clamp(frac, 0.0f, 1.0f), y1), P.accent, (y1 - y0) * 0.5f);
        }
        bool filterChip(ImDrawList *dl, tm::Rect r, const std::string &label, bool on, float fs, float slopY = 0.0f)
        {
            const th::Palette &P = th::palette();
            dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), th::withAlpha(P.accent, on ? 0.35f : 0.10f), 4.0f);
            dl->AddRect(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), th::withAlpha(P.accent, on ? 0.9f : 0.4f), 4.0f);
            const std::string t = th::ellipsize(label, fs, r.x1 - r.x0 - 6.0f);
            const float tw = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, t.c_str()).x;
            dl->AddText(th::font(), fs, ImVec2(r.x0 + std::max(3.0f, (r.x1 - r.x0 - tw) * 0.5f), r.y0 + (r.y1 - r.y0 - fs) * 0.5f), on ? P.text : P.dim, t.c_str());
            r.y0 -= slopY, r.y1 += slopY; // a small chip takes the taps just above and under it
            return g_gesture.tapped() && r.contains(g_gesture.downX(), g_gesture.downY());
        }

        // the sign-in box: a window of its own, at the top (an on-screen keyboard covers the bottom of a phone)
        void drawSignInBox(const th::Metrics &M, float fs)
        {
            const th::Palette &P = th::palette();
            const bool touch = tm::touchMode();
            const bool padMode = ui::padtype::padActive();
            g_pad.begin();
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const float availW = M.x1 - M.x0;
            const float pad = std::round(fs * 0.8f);
            const float w = std::min(availW * 0.97f, std::round(fs * (touch ? 40.0f : 44.0f)));
            const float btnH = std::max(fs * 2.0f, touch ? tm::targetSize() : 0.0f);
            const float h = std::round(fs * 12.0f + btnH + (padMode ? fs * 0.0f : 0.0f));
            const float x0 = M.x0 + (availW - w) * 0.5f, y0 = std::max(M.y0 + fs * 0.6f, vp->Pos.y + tm::topInset() + fs * 0.4f);
            bool submit = false, cancel = false;
            if (padMode)
            {
                ImGuiIO &io = ImGui::GetIO();
                const ui::padtype::Out o = g_typer.update(g_pad);
                if (o.add)
                    io.AddInputCharacter(static_cast<unsigned int>(o.add));
                if (o.back)
                {
                    io.AddKeyEvent(ImGuiKey_Backspace, true);
                    io.AddKeyEvent(ImGuiKey_Backspace, false);
                }
                if (g_pad.edge(platform::GAMEPAD_LEFT_SHOULDER) || g_pad.edge(platform::GAMEPAD_RIGHT_SHOULDER))
                    g_form.field = 1 - g_form.field, g_form.focusUser = true;
                if (o.toggle)
                    g_form.show = !g_form.show;
                submit = o.done;
                cancel = o.cancel;
            }
            ImGui::SetNextWindowPos(ImVec2(x0, y0));
            ImGui::SetNextWindowSize(ImVec2(w, h));
            const std::pair<ImGuiStyleVar, ImVec2> vars[] = {{ImGuiStyleVar_WindowPadding, ImVec2(pad, pad)},
                                                              {ImGuiStyleVar_WindowRounding, ImVec2(fs * 0.6f, 0.0f)},
                                                              {ImGuiStyleVar_FramePadding, ImVec2(fs * 0.5f, fs * 0.35f)},
                                                              {ImGuiStyleVar_ItemSpacing, ImVec2(fs * 0.5f, fs * 0.4f)},
                                                              {ImGuiStyleVar_WindowBorderSize, ImVec2(1.0f, 0.0f)}};
            for (const auto &v : vars)
                v.first == ImGuiStyleVar_WindowRounding || v.first == ImGuiStyleVar_WindowBorderSize ? ImGui::PushStyleVar(v.first, v.second.x) : ImGui::PushStyleVar(v.first, v.second);
            const std::pair<ImGuiCol, ImU32> cols[] = {{ImGuiCol_WindowBg, P.panel}, {ImGuiCol_FrameBg, P.control}, {ImGuiCol_Text, P.text},
                                                       {ImGuiCol_Button, P.control}, {ImGuiCol_ButtonHovered, P.controlLine}, {ImGuiCol_Border, P.accent}};
            for (const auto &c : cols)
                ImGui::PushStyleColor(c.first, ImGui::ColorConvertU32ToFloat4(c.second));
            const ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav;
            if (ImGui::Begin("##achsignin", nullptr, wf))
            {
                ImGui::PushFont(th::font(), fs);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(P.accent));
                ImGui::TextUnformatted(word(TR_NOOP("SIGN IN TO RETROACHIEVEMENTS")));
                ImGui::PopStyleColor();
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(P.dim));
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(padMode ? word(TR_NOOP("Pick letters with the pad. L1 / R1: other field. Square: blank. Triangle: show / hide. Start signs in.")) : word(TR_NOOP("Your password is sent once, over HTTPS, and never stored.")));
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                ImGui::TextUnformatted(word(TR_NOOP("User name")));
                ImGui::SetNextItemWidth(-1.0f);
                if ((g_form.focusUser && g_form.field == 0) || (g_form.focusUser && padMode))
                {
                    if (g_form.field == 0)
                        ImGui::SetKeyboardFocusHere();
                    if (g_form.field == 0)
                        g_form.focusUser = false;
                }
                const bool userEnter = ImGui::InputText("##achuser", g_form.user, sizeof g_form.user, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_NoUndoRedo);
                g_form.userActive = ImGui::IsItemActive();
                ImGui::TextUnformatted(word(TR_NOOP("Password")));
                // both words of the button fit, in every language
                const float showW = std::max(fs * 6.0f, std::max(ImGui::CalcTextSize(word(TR_NOOP("Show"))).x, ImGui::CalcTextSize(word(TR_NOOP("Hide"))).x) + fs * 1.2f);
                ImGui::SetNextItemWidth(-(showW + fs * 0.5f));
                if (padMode && g_form.field == 1 && g_form.focusUser)
                {
                    ImGui::SetKeyboardFocusHere();
                    g_form.focusUser = false;
                }
                ImGuiInputTextFlags pf = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_NoUndoRedo;
                if (!g_form.show)
                    pf |= ImGuiInputTextFlags_Password;
                const bool passEnter = ImGui::InputText("##achpass", g_form.pass, sizeof g_form.pass, pf);
                g_form.passActive = ImGui::IsItemActive();
                ImGui::SameLine();
                if (ImGui::Button((std::string(g_form.show ? word(TR_NOOP("Hide")) : word(TR_NOOP("Show"))) + "##achshow").c_str(), ImVec2(showW, 0.0f)))
                    g_form.show = !g_form.show;
                if (!g_form.note.empty())
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(P.gold));
                    ImGui::TextUnformatted(gametext::tr(g_form.note).c_str());
                    ImGui::PopStyleColor();
                }
                if (!padMode)
                {
                    const float bw = std::max(std::max(fs * 7.0f, w * 0.3f), std::max(ImGui::CalcTextSize(word(TR_NOOP("Sign in"))).x, ImGui::CalcTextSize(word(TR_NOOP("Cancel"))).x) + fs * 1.2f);
                    if (ImGui::Button((std::string(word(TR_NOOP("Sign in"))) + "##achgo").c_str(), ImVec2(bw, btnH)))
                        submit = true;
                    ImGui::SameLine();
                    if (ImGui::Button((std::string(word(TR_NOOP("Cancel"))) + "##achcancel").c_str(), ImVec2(bw, btnH)))
                        cancel = true;
                }
                if (userEnter && !submit)
                    g_form.field = 1, g_form.focusUser = true; // Enter in the name goes on to the password
                if (passEnter)
                    submit = true;
                // The box is left out of every capture while the password is in clear text (and, to be safe, while a password is typed at all)
                present::setCaptureHiddenList(g_form.show ? ImGui::GetWindowDrawList() : nullptr, 1);
                ImGui::PopFont();
            }
            ImGui::End();
            ImGui::PopStyleVar(5);
            ImGui::PopStyleColor(6);
            if (padMode)
                ui::padtype::draw(g_typer, ImGui::GetForegroundDrawList(), th::font(), fs, x0 + pad, std::min(M.y1 - pad, y0 + h + fs * 9.0f), w - pad * 2.0f, false);
            const ui::overlay::Keys ok = ui::overlay::keys();
            if (ok.esc || (!padMode && (ok.back || ok.start)))
                cancel = true;
            if (submit)
                submitSignIn();
            else if (cancel)
                hideSignInBox();
        }

        // the page's frame: inside the usable area, no wider than 64 text heights (a phone: all of it), below the touch overlay's top row
        struct Frame
        {
            float x0, x1, y0, y1;
        };
        Frame frameOf(const th::Metrics &M, float fs)
        {
            const float margin = std::max(8.0f, fs * 0.6f);
            const float left = M.x0 + margin, right = M.x1 - margin;
            const float width = tm::touchMode() ? right - left : std::min(right - left, 64.0f * fs);
            const float x0 = (left + right - width) * 0.5f;
            return {x0, x0 + width, std::max(M.y0, ImGui::GetMainViewport()->Pos.y + tm::topInset()) + margin, M.y1 - margin}; // topInset is from the screen's top, the safe area's inset in it
        }
        void publishPageState(const std::string &s)
        {
            std::lock_guard<std::mutex> l(g_stateMu);
            g_state = s;
        }
        int g_drawnRows = 0, g_firstRow = 0, g_lastRow = 0;
    } // namespace

    namespace
    {
        // what the control channel and the overlay registry asked since the last frame
        void takePageRequests()
        {
            const int c = g_cmdOpen.exchange(0);
            if (c == 1 && !g_open.load())
            {
                g_fromMenu = false;
                g_open = true;
            }
            else if (c == 2)
                leavePage();
        }
    } // namespace

    bool pageShown() { return g_open.load(); }
    // dup-ok: true while this page's text box is active; the other typing() asks its own page
    bool typing() { return g_open.load() && g_form.open && (g_form.userActive || g_form.passActive); }
    void showAchievements(bool fromSettingsMenu)
    {
        if (fromSettingsMenu)
            ui::suspendSettingsMenu("game.achievements_page");
        g_fromMenu = fromSettingsMenu;
        g_returnTab.clear();
        g_open = true;
    }
    void showAchievementsFromTab(const std::string &tab)
    {
        g_fromMenu = false;
        g_returnTab = tab;
        g_open = true;
    }
    void hideAchievements() { g_cmdOpen = 2; }

    settings::Spec settingsRow()
    {
        settings::Spec e;
        e.key = "game.achievements_page";
        e.label = TR_NOOP("Achievements");
        e.button = "Open";
        e.type = settings::Type::Action;
        e.help = TR_NOOP("Your RetroAchievements: the list, your progress, sign in or out, and the pop-up settings. Cheats turn achievements off until the game is started again.");
        e.onChange = [](int) { showAchievements(true); };
        return e;
    }

    void install()
    {
        ui::overlay::declare({"achievements", [] { return g_open.load(); }, [] { g_cmdOpen = 1; }, [] { g_cmdOpen = 2; }, nullptr});
        // achpage open|close|state|view all|locked|unlocked|account|sel N|scroll F|signin|cancel|dummy|show 0|1
        ps2control::addCommand("achpage", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "open")
                return g_cmdOpen = 1, reply("ok");
            if (verb == "close")
                return g_cmdOpen = 2, reply("ok");
            if (verb == "view")
            {
                for (int i = 0; i < 4; ++i)
                    if (rest == kViewNames[i])
                        return g_cmdView = i + 1, reply("ok");
                return reply("error usage: achpage view all|locked|unlocked|account");
            }
            if (verb == "sel")
                return g_cmdSel = std::atoi(rest.c_str()), reply("ok");
            if (verb == "scroll")
                return g_cmdScroll = static_cast<float>(std::atof(rest.c_str())), reply("ok");
            if (verb == "signin")
                return g_cmdSignIn = 1, reply("ok");
            if (verb == "cancel")
                return g_cmdSignIn = 2, reply("ok");
            if (verb == "dummy")
                return g_cmdDummy = 1, reply("ok");
            if (verb == "show")
                return g_cmdShow = rest == "1" ? 1 : 0, reply("ok");
            std::lock_guard<std::mutex> l(g_stateMu);
            reply("ok " + g_state);
        });
    }

    void draw()
    {
        takePageRequests();
        static bool wasOpen = false;
        const bool isUp = g_open.load();
        ++g_frame;
        sweepTextures();
        if (isUp && !wasOpen)
        {
            ui::overlay::swallow(); // the press that opened it is not its close
            g_gesture.reset();
            g_off = g_accOff = 0.0f;
            g_sel = g_accSel = 0;
            g_view = View::All;
            g_rowsAt = -10.0;
            core::achievements::refreshShared(); // the launcher may have signed in or out meanwhile
        }
        wasOpen = isUp;
        if (!isUp || ui::pagesCovered())
            return;
        const double now = ImGui::GetTime();
        g_info = core::achievements::currentInfo();
        if (now - g_rowsAt > 0.5)
        {
            g_rowsAt = now;
            rebuildRows();
        }
        if (const int v = g_cmdView.exchange(0))
            g_view = static_cast<View>(v - 1), g_off = 0.0f, g_sel = 0;
        refilter();
        if (const int s = g_cmdSel.exchange(-1); s >= 0)
            g_sel = s;
        if (const int s = g_cmdSignIn.exchange(0))
        {
            if (s == 1)
                showSignInBox();
            else
                hideSignInBox();
        }
        if (g_cmdDummy.exchange(0) && g_form.open)
        {
            std::snprintf(g_form.user, sizeof g_form.user, "SampleName");
            std::snprintf(g_form.pass, sizeof g_form.pass, "xxxxxxxxx"); // a placeholder for a picture, not a credential
        }
        if (const int s = g_cmdShow.exchange(-1); s >= 0)
            g_form.show = s == 1;
        g_texBudget = 3;

        const bool hidden = ps2control::hiddenMode();
        const th::Metrics &M = th::metrics();
        const th::Palette &P = th::palette();
        const bool touchy = tm::touchMode();
        const float fs = M.small, body = M.body;
        const float lineH = th::lineAdvance(fs);
        const Frame fr = frameOf(M, fs);
        const float px0 = fr.x0, px1 = fr.x1, py0 = fr.y0, py1 = fr.y1;
        const float pad = fs * 0.7f;
        const float ix0 = px0 + pad, ix1 = px1 - pad;

        // ---- input (not while the sign-in box has the keyboard) ----
        ui::padnav::Tracker &pt = ui::padnav::tracker();
        const bool pn = ui::padnav::navOn();
        auto inj = [&](int key) { return ps2control::keyPressed(key); };
        auto key = [&](ImGuiKey k, int pk) { return (!hidden && ImGui::IsKeyPressed(k, true)) || inj(pk); };
        const bool formOpen = g_form.open;
        const bool goU = !formOpen && (key(ImGuiKey_UpArrow, platform::KEY_UP) || (pn && pt.repeat(ui::padnav::Up)));
        const bool goD = !formOpen && (key(ImGuiKey_DownArrow, platform::KEY_DOWN) || (pn && pt.repeat(ui::padnav::Down)));
        const bool pgU = !formOpen && (key(ImGuiKey_PageUp, platform::KEY_PAGE_UP) || (pn && pt.repeat(ui::padnav::PagePrev)));
        const bool pgD = !formOpen && (key(ImGuiKey_PageDown, platform::KEY_PAGE_DOWN) || (pn && pt.repeat(ui::padnav::PageNext)));
        const bool tabNext = !formOpen && ((!hidden && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) || inj(platform::KEY_TAB) || (pn && (pt.edge(ui::padnav::Alt) || pt.edge(ui::padnav::TabNext))));
        const bool tabPrev = !formOpen && pn && pt.edge(ui::padnav::TabPrev);
        const bool accept = !formOpen && ((!hidden && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) ||
                                          inj(platform::KEY_ENTER) || (pn && pt.edge(ui::padnav::Accept)));
        if (!formOpen && (ui::overlay::keys().any() || key(ImGuiKey_Backspace, platform::KEY_BACKSPACE)))
        {
            leavePage();
            wasOpen = false;
            return;
        }
        tm::feed(g_gesture, tm::pointer());
        const tm::Pointer ptr = tm::pointer();

        // ---- the window ----
        ImGui::SetNextWindowPos(ImVec2(px0, py0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(px1 - px0, py1 - py0), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(th::withAlpha(P.panel, 0.96f)));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(P.controlLine));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        bool closeAfter = false;
        if (ImGui::Begin("##achpage", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoNav))
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            const bool canTap = !formOpen && g_gesture.tapped();
            float y = py0 + pad;
            // header
            // a phone's page is a few text lines high: one slim header (title and counts, the account under them), small chips,
            // no key hint, the cheat rule on the Account page only, so the list keeps the room
            // The second screen is all the page's: it has the room for full finger targets.
            const bool slim = touchy && !platform::second::inScope();
            const float hs = slim ? fs * 0.85f : fs; // the header's and the chips' text
            const float hsLine = th::lineAdvance(hs);
            const float headH = touchy ? std::max(tm::targetSize() * (slim ? 0.75f : 1.0f), lineH + hsLine) : body * 2.0f;
            tm::Rect backR, closeR;
            if (!formOpen) // the sign-in box covers the header on a phone; these buttons take no tap under it
                tm::headerButtons(px0, py0 + pad * 0.5f, px1, headH, g_fromMenu, P.accent, backR, closeR);
            auto widthOf = [&](float size, const std::string &t) { return th::font()->CalcTextSizeA(size, 1e9f, 0.0f, gametext::trs(t).c_str()).x; };
            const std::string btn = gametext::trs(primaryLabel());
            bool summaryInHead = false, stateInHead = false;
            ImU32 stCol = P.text;
            std::string st = stateLine(stCol);
            if (g_info.droppedUnlocks > 0)
                st += " " + tagged("{0} unlock(s) could not be sent and were dropped.", {std::to_string(g_info.droppedUnlocks)});
            if (touchy)
            {
                const float right = formOpen ? ix1 : tm::headerTextRight(closeR) - fs * 0.4f, ty = py0 + pad * 0.6f;
                const float tw = widthOf(fs, TR_NOOP("ACHIEVEMENTS")) * 1.06f + fs; // the bold's extra width
                th::bold(dl, fs, ix0, ty, P.accent, TR_NOOP("ACHIEVEMENTS"));
                summaryInHead = ix0 + tw + widthOf(hs, summaryLine()) <= right;
                if (summaryInHead)
                    th::text(dl, hs, ix0 + tw, ty + (fs - hs) * 0.8f, right, P.text, summaryLine());
                const bool under = !summaryInHead && ix0 + widthOf(hs, summaryLine()) <= right; // an upright phone: the counts under the title
                if (under)
                    th::text(dl, hs, ix0, ty + lineH, right, P.text, summaryLine());
                stateInHead = summaryInHead && btn.empty() && ix0 + widthOf(hs, st) <= right;
                if (stateInHead)
                    th::text(dl, hs, ix0, ty + lineH, right, stCol, st);
                summaryInHead = summaryInHead || under;
            }
            else
                th::bold(dl, body, ix0, py0 + pad + (headH - body) * 0.5f - pad * 0.5f, P.accent, TR_NOOP("ACHIEVEMENTS"));
            if (canTap && (closeR.contains(g_gesture.downX(), g_gesture.downY()) || backR.contains(g_gesture.downX(), g_gesture.downY())))
                closeAfter = true;
            y += headH;
            // the summary and the state, with the one button
            if (!summaryInHead)
            {
                th::text(dl, hs, ix0, y, ix1, P.text, summaryLine());
                y += hsLine * (touchy ? 1.1f : 1.25f);
            }
            const float btnH = std::max(lineH * 1.5f, touchy ? tm::targetSize() * (slim ? 0.75f : 1.0f) : 0.0f);
            float stRight = ix1;
            if (!btn.empty())
            {
                const float bw = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, btn.c_str()).x + fs * 2.0f;
                const tm::Rect br{ix1 - bw, y - 1.0f, ix1, y - 1.0f + btnH};
                dl->AddRectFilled(ImVec2(br.x0, br.y0), ImVec2(br.x1, br.y1), th::withAlpha(P.accent, 0.3f), 4.0f);
                dl->AddRect(ImVec2(br.x0, br.y0), ImVec2(br.x1, br.y1), th::withAlpha(P.accent, 0.8f), 4.0f);
                dl->AddText(th::font(), fs, ImVec2(br.x0 + fs, br.y0 + (btnH - fs) * 0.5f), P.text, btn.c_str());
                stRight = br.x0 - fs * 0.5f;
                if (canTap && br.contains(g_gesture.downX(), g_gesture.downY()))
                    activateAccount(g_info.state == ach::State::Off ? 0 : 1);
                if (accept && !formOpen && g_view != View::Account)
                    activateAccount(g_info.state == ach::State::Off ? 0 : 1);
            }
            // the state may need two lines (a cheat's reason): wrap into the room left
            if (!stateInHead)
            {
                const float stH = th::wrapped(dl, hs, ix0, y, stRight, y + hsLine * 2.4f, stCol, st);
                y += std::max(touchy && btn.empty() ? 0.0f : btnH, stH) + fs * 0.25f;
            }
            const bool locked = g_info.state == ach::State::Locked;
            std::string ruleLine;
            if (ImGui::GetTime() < g_messageUntil && !g_message.empty())
                ruleLine = g_message;
            else if (g_info.state != ach::State::Off && !locked && (!touchy || g_view == View::Account))
                ruleLine = TR_NOOP("RetroAchievements runs in casual mode. Strict local eligibility is optional.");
            if (!ruleLine.empty())
            {
                th::text(dl, std::min(hs, fs * 0.92f), ix0, y, ix1, P.dim, ruleLine);
                y += touchy ? hsLine : lineH;
            }
            y += fs * 0.2f;
            // the chips: All, Locked, Unlocked, Account
            const float chipsH = touchy ? std::max(hsLine * 1.3f, tm::targetSize() * (slim ? 0.55f : 1.0f)) : lineH * 1.3f;
            {
                const float gap = fs * 0.4f;
                const float all = (ix1 - ix0 - gap * 3.0f) / 4.0f, cw = slim ? std::min(all, fs * 9.0f) : all;
                for (int i = 0; i < 4; ++i)
                {
                    const tm::Rect cr{ix0 + (cw + gap) * static_cast<float>(i), y, ix0 + (cw + gap) * static_cast<float>(i) + cw, y + chipsH};
                    const std::string label = i == 3 ? std::string(TR_NOOP("Account"))
                                                     : tagged(i == 0 ? "All {0}" : i == 1 ? "Locked {0}" : "Unlocked {0}", {std::to_string(g_counts[i])});
                    if (filterChip(dl, cr, label, static_cast<int>(g_view) == i, hs, touchy ? fs * 0.35f : 0.0f) && !formOpen)
                        g_view = static_cast<View>(i), g_off = 0.0f, g_sel = 0;
                }
            }
            y += chipsH + fs * 0.4f;
            if (tabNext || tabPrev)
            {
                g_view = static_cast<View>((static_cast<int>(g_view) + (tabPrev ? 3 : 1)) % 4);
                g_off = 0.0f;
                g_sel = 0;
                g_confirmSignOut = 0.0;
                refilter();
            }
            const float footH = touchy ? 0.0f : lineH * 1.5f;
            tm::Rect area{ix0, y, ix1, py1 - pad - footH};
            g_drawnRows = 0;
            if (g_view == View::Account)
            {
                const std::vector<AccRow> rows = accountRows();
                const float rowH = std::max(lineH * 2.6f, touchy ? tm::targetSize() * 1.25f : 0.0f);
                if (goU)
                    g_accSel = std::max(0, g_accSel - 1);
                if (goD)
                    g_accSel = std::min(static_cast<int>(rows.size()) - 1, g_accSel + 1);
                g_accSel = std::clamp(g_accSel, 0, static_cast<int>(rows.size()) - 1);
                for (size_t i = 0; i < rows.size(); ++i)
                {
                    const float ry = area.y0 + rowH * static_cast<float>(i);
                    const tm::Rect rr{ix0, ry, ix1, ry + rowH - 2.0f};
                    if (static_cast<int>(i) == g_accSel)
                        th::selected(dl, rr.x0, rr.y0, rr.x1, rr.y1);
                    const AccRow &r = rows[i];
                    th::text(dl, body, rr.x0 + fs * 0.6f, ry + (rowH - body) * 0.5f, rr.x0 + (rr.x1 - rr.x0) * 0.55f, P.text, r.label);
                    const ImU32 vc = r.toggle ? (r.on ? P.green : P.dim) : P.text;
                    th::text(dl, body, rr.x0 + (rr.x1 - rr.x0) * 0.55f, ry + (rowH - body) * 0.5f, rr.x1 - fs * 0.6f, vc, r.value);
                    if (canTap && rr.contains(g_gesture.downX(), g_gesture.downY()))
                    {
                        g_accSel = static_cast<int>(i);
                        activateAccount(r.id);
                    }
                }
                if (accept)
                    activateAccount(rows[static_cast<size_t>(g_accSel)].id);
                th::wrapped(dl, fs * 0.92f, ix0, area.y0 + rowH * static_cast<float>(rows.size()) + fs * 0.4f, ix1, area.y1, P.dim, rows[static_cast<size_t>(g_accSel)].help);
            }
            else
            {
                const float rowH = std::max(lineH * 3.5f, touchy ? tm::targetSize() * 1.5f : 0.0f);
                ui::list::Layout layout;
                layout.uniform(static_cast<int>(g_shown.size()), rowH);
                ui::list::ListView view(area, layout, g_off);
                if (const float s = g_cmdScroll.exchange(-1.0f); s >= 0.0f)
                    view.setOffset(s * view.maxOffset());
                if (goU && g_sel > 0)
                    --g_sel, view.ensureVisible(g_sel);
                if (goD && g_sel + 1 < static_cast<int>(g_shown.size()))
                    ++g_sel, view.ensureVisible(g_sel);
                const int page = std::max(1, static_cast<int>(view.viewH() / rowH) - 1);
                if (pgU)
                    g_sel = std::max(0, g_sel - page), view.ensureVisible(g_sel);
                if (pgD)
                    g_sel = std::min(std::max(0, static_cast<int>(g_shown.size()) - 1), g_sel + page), view.ensureVisible(g_sel);
                if (!formOpen)
                {
                    if (!touchy || !view.dragBar(g_gesture, fs * 2.2f))
                        view.drag(g_gesture);
                    view.wheel(ptr.wheel, rowH, ptr.x, ptr.y);
                }
                view.clamp();
                if (g_shown.empty())
                {
                    const char *none = g_view == View::Unlocked ? TR_NOOP("Nothing is unlocked yet.") : g_info.achievements == 0 ? TR_NOOP("No achievements to show: sign in and start a supported game.") : TR_NOOP("Nothing here.");
                    th::text(dl, body, area.x0 + fs, area.y0 + fs, area.x1, P.dim, none);
                }
                int first = 0, last = -1;
                view.visible(first, last);
                g_firstRow = first;
                g_lastRow = last;
                dl->PushClipRect(ImVec2(area.x0, area.y0), ImVec2(area.x1, area.y1), true);
                const float badgeS = rowH - fs * 0.6f;
                for (int i = first; i <= last && i < static_cast<int>(g_shown.size()); ++i)
                {
                    const Row &r = g_rows[static_cast<size_t>(g_shown[static_cast<size_t>(i)])];
                    const float ry = view.itemTop(i);
                    ++g_drawnRows;
                    if (i == g_sel)
                        th::selected(dl, area.x0, ry, area.x1 - fs * 0.8f, ry + rowH - 2.0f);
                    else if (i % 2)
                        dl->AddRectFilled(ImVec2(area.x0, ry), ImVec2(area.x1 - fs * 0.8f, ry + rowH - 2.0f), th::withAlpha(P.header, 0.35f), 3.0f);
                    drawBadgeOrMedal(dl, r, area.x0 + fs * 0.3f, ry + (rowH - badgeS) * 0.5f, badgeS);
                    const float tx = area.x0 + fs * 0.3f + badgeS + fs * 0.7f, tr = area.x1 - fs * 1.0f;
                    const std::string pts = std::to_string(r.points);
                    const float ptw = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, pts.c_str()).x;
                    th::text(dl, body, tx, ry + fs * 0.25f, tr - ptw - fs * 1.0f, r.unlocked ? P.text : P.dim, r.title);
                    dl->AddText(th::font(), fs, ImVec2(tr - ptw, ry + fs * 0.35f), P.gold, pts.c_str());
                    th::text(dl, fs * 0.92f, tx, ry + fs * 0.25f + lineH * 1.15f, tr, P.dim, r.description);
                    const float ly = ry + fs * 0.25f + lineH * 2.25f;
                    if (!r.unlocked && r.percent > 0.0f)
                    {
                        const float bx1 = std::min(tr, tx + fs * 11.0f);
                        drawBar(dl, tx, ly + fs * 0.25f, bx1, ly + fs * 0.65f, r.percent / 100.0f);
                        th::text(dl, fs * 0.85f, bx1 + fs * 0.5f, ly, tr, P.dim, r.progress);
                    }
                    else if (r.unlocked)
                    {
                        const std::string d = dateText(r.when);
                        th::text(dl, fs * 0.85f, tx, ly, tr, r.waiting ? P.gold : P.green,
                                 r.waiting ? std::string(TR_NOOP("Unlocked, waiting to be sent")) : (d.empty() ? std::string(TR_NOOP("Unlocked")) : tagged("Unlocked {0}", {d})));
                    }
                    if (canTap && view.view().contains(g_gesture.downX(), g_gesture.downY()) && view.itemAt(g_gesture.downX(), g_gesture.downY()) == i)
                        g_sel = i;
                }
                dl->PopClipRect();
                if (view.scrolls())
                {
                    float a = 0, b = 0, c = 0;
                    view.thumb(a, b, c);
                    th::scrollbar(dl, area.x1 - fs * (touchy ? 0.1f : 0.3f), area.y0, area.y1, a, b, c, touchy ? fs * 0.5f : 0.0f);
                }
            }
            // footer: the keys
            const std::string hints = touchy ? std::string() : TR_NOOP("Up / Down: scroll   Tab (L1 / R1): filter   Enter (A): sign in or change   Esc (B): close");
            th::text(dl, fs * 0.9f, ix0, py1 - pad - footH + fs * 0.4f, ix1, P.dim, hints);
            char sb[256];
            std::snprintf(sb, sizeof sb, "open=1 view=%s state=%s user=%s total=%zu shown=%zu kept=%d sel=%d drawn=%d first=%d last=%d textures=%zu form=%d show=%d passlen=%zu items=%u/%u/%u unsynced=%u dropped=%u",
                          kViewNames[static_cast<int>(g_view)], ach::accountStateName(g_info.state), g_info.user.c_str(), g_rows.size(), g_shown.size(), accountKept() ? 1 : 0, g_sel, g_drawnRows, g_firstRow, g_lastRow,
                          g_tex.size(), g_form.open ? 1 : 0, g_form.show ? 1 : 0, std::strlen(g_form.pass), g_counts[0], g_counts[1], g_counts[2], g_info.unsynced, g_info.droppedUnlocks);
            publishPageState(sb);
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
        if (g_form.open)
            drawSignInBox(M, fs);
        if (closeAfter)
        {
            leavePage();
            wasOpen = false;
        }
    }
}
