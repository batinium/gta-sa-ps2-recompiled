// [sa] The mod manager page ("MOD BAY", the Card view row of F5 > Mods). See sa_modmgr.h and docs/MODS.md.
//
// A card grid in the family of the F5 "Field Kit" menu (slate panel, pill switches, key hints) with its own accent (teal): each mod
// is a card with a picture (its preview.png, a registered thumbnail provider's picture, or a placeholder icon for its category),
// name, author / version, a status badge (what the loader really did) and an on / off switch. The right column shows the selected
// mod's details: what it replaces (file names resolved to vehicle / weapon names), files with format and size, conflicts (who wins),
// warnings. Everything is drawn on the foreground draw list; while the page is open the game gets no input.
//
//   Arrows / D-pad  move over the cards          Enter / Space / A   switch the mod on or off
//   [ and ]  / L1 R1  load earlier / later       Tab, 1-6            What it does | Replaces | Files | Conflicts | Why | Read me
//   T / Y     next category (Shift+T back)       /                   search (type, Enter ends)
// Each row: name, category (+ more kinds), author, a one-line description, the verdict chip, status marks (CONFLICT n, WINS n,
// RESTART, NEEDS x) and a state colour down its left edge. SA_MODMGR_NEWUI=0 draws the earlier screen.
//   R / X     rescan the folder                  O                   open the mods folder
//   I         install from a path (zip 7z rar exe folder; Ctrl/Cmd+V pastes)    PgUp / PgDn scroll details
//   Esc / B / Back   close                      Mouse: click a card, switch, chip or tab; wheel scrolls
// Pad only: R3 (stick click) opens a "more actions" list (edit info, script access, search, mods folder, install all, type a path,
// restart). Text (search, a path, Edit info) goes through a letter picker: Left / Right pick, Up / Down change the set, Cross adds,
// Circle erases, Square adds a blank, Start is done, Select cancels (L1 / R1 change the field in Edit info).
// Touch (ui/menu_touch.h, like the mouse): a drag scrolls the cards or the details, a tap selects a card, only the card's
// switch turns the mod on / off, the header's X closes. The Mods tab's Card view row opens the page.
// Drops on the window (a folder or archive) are installed whether the page is open or not (sa_modmgr.cpp).
#include "game/sa_modmgr.h"
#include "game/sa_mod_results.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_modmgr_archive.h"
#include "game/sa_modmgr_catalog.h"
#include "game/sa_modmgr_detail.h"
#include "game/sa_modmgr_group.h"
#include "game/sa_modkeys.h"
#include "game/sa_modkeymap.h"
#include "game/sa_menu_tabs.h"
#include "core/mods/mod_meta.h"
#include "game/sa_modmgr_view.h"
#include "game/sa_mods.h"
#include "game/sa_cleo.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/list_scroll.h"
#include "ui/theme.h"
#include "ui/key_repeat.h" // the key tracker's edges and auto-repeat
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_typer.h"
#include "ui/text_form.h"
#include "ui/prompts.h"       // [sa] button prompts that follow the device in use
#include "ui/prompts_menus.h"
#include "ui/settings_menu.h"
#include "ui/unified_nav.h"
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back

#include "imgui.h"
#include "imgui_internal.h" // RegisterUserTexture: pictures for the cards

#include <algorithm>
#include <cctype>
#include <fstream>
#include <chrono>
#include <cmath>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace gtasa::modmgr
{
    void pushMessage(const std::string &m);
    std::vector<std::string> recentMessages();
    void pumpDrops();
    bool installsRunning();

    namespace
    {
        using Disc = mods::ModDisc;
        using FS = Disc::FileStatus;

        bool g_open = false;
        int g_closeWait = 0;
        bool g_pendingOpen = false;
        int g_sel = 0, g_tab = 0;
        float g_gridOff = 0.0f, g_detailOff = 0.0f; // how far the card grid and the detail lines are scrolled, in pixels (ui/list_scroll.h)
        int g_cat = -1; // -1 = all; with the new screen a meta::Category index (the launcher's categories), else the loader's own Category
        bool g_chipFollow = false; // the category strip scrolls to the active chip (a key / the pad changed it)
        // [sa] SA_MODMGR_NEWUI=0: the earlier Mod Bay (the loader's own categories as chips, no description line, no status tags)
        using view::newUi;
        // what the player should see per row besides the verdict chip: conflicts, a pending restart, a missing dependency
        view::RowStats g_rowStat; // by folder: files each mod wins / loses against other mods (sa_modmgr_view.h; the restart notes live there too)
        ui::touchmenu::Gesture g_gesture; // taps / drags of a finger or the mouse
        bool g_follow = true;             // the grid follows the selection (keys); false after a drag scrolled it
        bool g_detail = false;            // one pane: the page of the selected mod is open (a phone, a narrow window)
        float g_chipOff = 0.0f;           // the filter chips' strip, scrolled sideways
        uint64_t g_dataRev = 1;           // bumped when the cards / reports are rebuilt (the detail cache)
        std::string g_search;
        bool g_searching = false, g_prompting = false, g_promptOne = false;
        std::string g_promptText;
        std::vector<Disc::ModReport> g_mods;
        std::vector<Card> g_cards;
        std::vector<int> g_view; // after the filters: an index into g_cards, or -(pack + 1) for a pack's group row
        std::vector<group::Entry> g_entries; // the same list as group entries (matching parts, open / closed)
        std::vector<group::Pack> g_packs;    // mods of one install (pack= in mod.ini): one group row each (sa_modmgr_group.h)
        std::vector<std::string> g_names;    // what each card is called in the list (a pack's part: group::packPartName)
        const std::string &cardName(const Card &c) { return g_names[static_cast<size_t>(&c - g_cards.data())]; }
        std::vector<Disc::Conflict> g_conflicts;
        bool g_restart = false;
        uint64_t g_gen = 0, g_resultsRev = 0;
        std::string g_lastSelected;
        bool g_disabledByEnv = false;

        // ---- keys: this frame's state, edges, auto-repeat; physical, injected and gamepad ----
        struct Keys : ui::KeyRepeat // now / prev / nextRepeat / t, edge, repeat (ui/key_repeat.h)
        {
            bool maskPad = false; // [sa] the pad's letter picker has the buttons: they do not move / confirm / go back meanwhile
            void begin()
            {
                t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
                for (int k = 0; k < 512; ++k)
                {
                    prev[k] = now[k];
                    now[k] = platform::keyDown(k) || ps2control::keyDown(k);
                }
                if (platform::gamepadConnected() && !maskPad)
                {
                    auto pad = [&](platform::GamepadButton b, int key) { now[key] = now[key] || platform::gamepadButton(b); };
                    pad(platform::GAMEPAD_DPAD_UP, platform::KEY_UP);
                    pad(platform::GAMEPAD_DPAD_DOWN, platform::KEY_DOWN);
                    pad(platform::GAMEPAD_DPAD_LEFT, platform::KEY_LEFT);
                    pad(platform::GAMEPAD_DPAD_RIGHT, platform::KEY_RIGHT);
                    pad(platform::GAMEPAD_SOUTH, platform::KEY_ENTER);
                    pad(platform::GAMEPAD_EAST, platform::KEY_BACKSPACE);
                    pad(platform::GAMEPAD_WEST, platform::KEY_R);
                    pad(platform::GAMEPAD_NORTH, platform::KEY_T);
                    pad(platform::GAMEPAD_LEFT_SHOULDER, platform::KEY_LEFT_BRACKET);
                    pad(platform::GAMEPAD_RIGHT_SHOULDER, platform::KEY_RIGHT_BRACKET);
                    pad(platform::GAMEPAD_BACK, platform::KEY_ESCAPE);
                }
                for (int k = 0; k < 512; ++k)
                    if (now[k] && !prev[k])
                        nextRepeat[k] = t + 0.38;
            }
        } g_keys;

        ui::padtype::Buttons g_pad; // [sa] the pad's own buttons (R3 list, the letter picker): raw edges, with auto-repeat

        ui::padtype::Typer g_typer; // the pad has no keyboard: the letter picker (ui/pad_typer.h)
        bool g_more = false; // the R3 "more actions" list is open (pad)
        int g_moreSel = 0;

        // A pad is in use and has no keyboard: the Mod Bay's typing goes through the letter picker.
        bool padTyping() { return ui::padtype::padActive(); }

        using ui::theme::rgba; // r, g, b and a clamped to 0..1 as an ImU32 (ui/theme.h; was a file-local rgba())
        // [uipolish] the shared palette (ui/theme.h): sunset orange for the selection, as every overlay menu
        // (read when the page is drawn, not at static-initialisation time: the palette is another file's global)
        ImU32 kTeal = 0, kInk = 0, kText = 0, kDim = 0, kAmber = 0, kRed = 0, kGreen = 0, kLine = 0, kBlue = 0;
        void initColors()
        {
            const ui::theme::Palette &p = ui::theme::palette();
            kTeal = p.accent, kInk = p.onAccent, kText = p.text, kDim = p.dim, kAmber = p.gold, kRed = p.red, kGreen = p.green, kLine = p.controlLine;
            kBlue = rgba(110, 160, 235);
        }
        ImU32 accentA(float a) { return ui::theme::withAlpha(ui::theme::palette().accent, a); }

        char keyChar(int k, bool shift)
        {
            if (k >= platform::KEY_A && k <= platform::KEY_Z)
                return static_cast<char>((shift ? 'A' : 'a') + (k - platform::KEY_A));
            if (k >= platform::KEY_ZERO && k <= platform::KEY_NINE)
                return static_cast<char>('0' + (k - platform::KEY_ZERO));
            switch (k)
            {
            case platform::KEY_SPACE: return ' ';
            case platform::KEY_MINUS: return shift ? '_' : '-';
            case platform::KEY_PERIOD: return '.';
            case platform::KEY_COMMA: return ',';
            case platform::KEY_SLASH: return '/';
            case platform::KEY_BACKSLASH: return '\\';
            case platform::KEY_SEMICOLON: return shift ? ':' : ';';
            case platform::KEY_APOSTROPHE: return '\'';
            case platform::KEY_GRAVE: return shift ? '~' : '`';
            case platform::KEY_EQUAL: return '=';
            }
            return 0;
        }

        // ---- pictures ----
        struct Pic
        {
            ImTextureData *tex = nullptr;
            std::string source; // preview path or "provider"
            unsigned gen = 0;
            bool tried = false;
        };
        std::map<std::string, Pic> g_pics;
        int g_picBudget = 0; // loads per frame

        ImTextureData *makeTexture(const Thumbnail &t)
        {
            ImTextureData *td = IM_NEW(ImTextureData)();
            td->Create(ImTextureFormat_RGBA32, t.width, t.height);
            std::memcpy(td->Pixels, t.rgba.data(), static_cast<size_t>(t.width) * t.height * 4);
            ImGui::RegisterUserTexture(td);
            return td;
        }
        ImTextureData *pictureFor(const Card &c, const Disc::ModReport &m)
        {
            Pic &p = g_pics[c.folder];
            const unsigned gen = thumbnailGeneration(c.folder);
            const std::string src = c.preview.empty() ? "provider" : c.preview;
            if (p.tried && p.source == src && p.gen == gen)
                return p.tex;
            if (g_picBudget <= 0)
                return p.tex;
            --g_picBudget;
            p.tried = true;
            p.source = src;
            p.gen = gen;
            Thumbnail t;
            std::string why;
            bool ok = false;
            if (!c.preview.empty())
            {
                ok = decodePng(c.preview, t, why);
                if (!ok)
                    pushMessage(c.name + ": preview not used (" + why + ")");
            }
            if (!ok)
                ok = askThumbnailProvider(c, m, t);
            p.tex = ok ? makeTexture(t) : nullptr; // an old texture is left to the renderer (small)
            return p.tex;
        }

        // ---- data ----
        int categoryCount(meta::Category k)
        {
            int n = 0;
            for (const Card &c : g_cards)
                n += view::inCategory(c, static_cast<int>(k)) ? 1 : 0;
            return n;
        }
        std::string entryKey(const group::Entry &e)
        {
            return e.header() ? "pack:" + g_packs[static_cast<size_t>(e.pack)].key : g_cards[static_cast<size_t>(e.card)].folder;
        }
        void rebuildView()
        {
            std::string keep = g_entries.empty() || g_sel < 0 || g_sel >= static_cast<int>(g_entries.size()) ? g_lastSelected : entryKey(g_entries[static_cast<size_t>(g_sel)]);
            std::string low;
            for (char ch : g_search)
                low += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            // the filters work on the mods; a pack shows when any part matches (a search opens every pack that has a hit)
            const auto match = [&](const Card &c) {
                if (g_cat >= 0 && (newUi() ? !view::inCategory(c, g_cat) : static_cast<int>(c.category) != g_cat))
                    return false;
                return low.empty() || c.searchText.find(low) != std::string::npos;
            };
            g_entries = group::groupLayout(g_cards, g_packs, match, group::isPackOpen, !low.empty());
            g_view.clear();
            for (const group::Entry &e : g_entries)
                g_view.push_back(e.header() ? -(e.pack + 1) : e.card);
            g_sel = 0;
            bool found = false;
            for (size_t i = 0; i < g_entries.size(); ++i)
                if (entryKey(g_entries[i]) == keep)
                    g_sel = static_cast<int>(i), found = true;
            if (!found) // a part of a pack that was closed: its group row
                for (size_t i = 0; i < g_entries.size(); ++i)
                    if (g_entries[i].header())
                        for (const std::string &f : g_packs[static_cast<size_t>(g_entries[i].pack)].folders)
                            if (f == keep)
                                g_sel = static_cast<int>(i);
            g_detailOff = 0.0f;
        }
        void refresh()
        {
            if (Disc *m = mods::current())
            {
                g_mods = m->reports();
                g_conflicts = m->conflicts();
                g_restart = m->restartNeeded();
                g_gen = m->generation();
                g_resultsRev = results::revision();
            }
            else
            {
                g_mods.clear();
                g_conflicts.clear();
            }
            ++g_dataRev;
            g_cards.clear();
            for (const Disc::ModReport &r : g_mods)
                g_cards.push_back(makeCard(r));
            g_packs = group::packs(g_cards);
            g_names.clear();
            for (size_t i = 0; i < g_cards.size(); ++i)
            {
                const int p = group::packOf(g_packs, static_cast<int>(i));
                g_names.push_back(p < 0 ? g_cards[i].name : group::packPartName(g_cards[i], g_packs[static_cast<size_t>(p)]));
            }
            g_rowStat = view::rowStats(g_conflicts);
            if (!g_restart)
                view::clearRestartNotes();
            if (newUi() && g_cat >= 0 && categoryCount(static_cast<meta::Category>(g_cat)) == 0)
                g_cat = -1; // its last mod was removed
            rebuildView();
        }
        const Card *current()
        {
            if (g_view.empty() || g_sel < 0 || g_sel >= static_cast<int>(g_view.size()) || g_view[static_cast<size_t>(g_sel)] < 0)
                return nullptr;
            return &g_cards[static_cast<size_t>(g_view[static_cast<size_t>(g_sel)])];
        }
        const group::Entry *currentEntry() // the selected group row, or null (a mod is selected)
        {
            if (g_view.empty() || g_sel < 0 || g_sel >= static_cast<int>(g_view.size()) || g_view[static_cast<size_t>(g_sel)] >= 0)
                return nullptr;
            return &g_entries[static_cast<size_t>(g_sel)];
        }
        const group::Pack *currentPack()
        {
            const group::Entry *e = currentEntry();
            return e ? &g_packs[static_cast<size_t>(e->pack)] : nullptr;
        }
        const Disc::ModReport *currentMod()
        {
            const Card *c = current();
            if (!c)
                return nullptr;
            for (const Disc::ModReport &m : g_mods)
                if (m.name == c->folder)
                    return &m;
            return nullptr;
        }
        void select(int i)
        {
            if (g_view.empty())
                return;
            g_sel = std::clamp(i, 0, static_cast<int>(g_view.size()) - 1);
            g_follow = true;
            g_detailOff = 0.0f;
            if (g_sel >= 0 && g_sel < static_cast<int>(g_entries.size()))
                g_lastSelected = entryKey(g_entries[static_cast<size_t>(g_sel)]);
        }

        ImU32 badgeColor(Badge b)
        {
            switch (b)
            {
            case Badge::Loaded: return kGreen;
            case Badge::LoadedWithSkips: return kAmber;
            case Badge::NeedsDrawer: return kBlue;
            case Badge::Planned: return rgba(170, 140, 230);
            case Badge::Unsupported: return kRed;
            case Badge::Overridden: return kAmber;
            case Badge::Nothing: return kRed;
            case Badge::Off: return ui::theme::palette().faint;
            case Badge::Permission: return kAmber;
            case Badge::Neutral: return kDim;
            }
            return kDim;
        }
        bool pcOnlyFile(const Disc::FileReport &f)
        {
            return f.status == FS::Unsupported && (f.ext == ".asi" || f.ext == ".dll" || f.ext == ".exe" || f.ext == ".cleo" || f.rel.rfind("cleo/", 0) == 0 || f.rel.rfind("CLEO/", 0) == 0 || f.detail.find("CLEO folder") != std::string::npos);
        }
        const char *statusTag(FS s)
        {
            switch (s)
            {
            case FS::Loaded: return "LOADED";
            case FS::Merged: return "MERGED";
            case FS::Overridden: return "OVERRIDDEN";
            case FS::Duplicate: return "DUPLICATE";
            case FS::Script: return "SCRIPT";
            case FS::PcFormat: return "PC FORMAT";
            case FS::Unsupported: return "UNSUPPORTED";
            case FS::Unmatched: return "UNMATCHED";
            case FS::Skipped: return "SKIPPED";
            case FS::Disabled: return "OFF";
            case FS::Planned: return "PLANNED";
            }
            return "";
        }
        ImU32 statusColor(const Disc::FileReport &f)
        {
            if (pcOnlyFile(f))
                return kDim;
            switch (f.status)
            {
            case FS::Loaded: return kGreen;
            case FS::Merged: return f.detail.find("misfit") != std::string::npos ? kAmber : kTeal;
            case FS::Script: return kTeal;
            case FS::Overridden: return kAmber;
            case FS::Duplicate: return kDim;
            case FS::PcFormat: return f.detail.find("loaded by") != std::string::npos ? kGreen : kBlue;
            case FS::Unsupported: return kRed;
            case FS::Skipped: return kRed;
            case FS::Unmatched: return kDim;
            case FS::Disabled: return ui::theme::palette().faint;
            case FS::Planned: return rgba(170, 140, 230);
            }
            return kDim;
        }
        std::string sizeText(uint64_t b)
        {
            char buf[32];
            if (b >= (1u << 20))
                std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(b) / (1 << 20));
            else if (b >= 1024)
                std::snprintf(buf, sizeof buf, "%.0f KB", static_cast<double>(b) / 1024);
            else
                std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(b));
            return buf;
        }

        struct Line
        {
            std::string tag, text, right;
            ImU32 color = 0;
            bool sub = false;
        };
        // [sa] "What it does": what the mod changes, by kind, with the game asset each thing replaces, who else changes it, its keys and
        // whether it needs a restart (sa_modmgr_detail.h; the same model as F5 > Mods > the mod's page)
        detail::ModDetail doesDetail(const Disc::ModReport &m)
        {
            return detail::buildDetail(m, g_conflicts, [](const std::string &leaf, detail::Named &o) {
                Thing t;
                if (!resolveModelFile(leaf, t))
                    return false;
                o = {t.kind, t.name, t.id};
                return true;
            });
        }
        void doesLines(std::vector<Line> &out, const Card &c, const Disc::ModReport &m)
        {
            const detail::ModDetail d = doesDetail(m);
            out.push_back({"CHANGES", d.summary.empty() ? "nothing it can change here (see Why)" : d.summary, "", d.summary.empty() ? kDim : kTeal, false});
            if (d.notUsed)
                out.push_back({"", std::to_string(d.notUsed) + " thing(s) the loader left out (the Why tab says why)", "", kAmber, true});
            for (const detail::Group &g : d.groups)
            {
                out.push_back({"", std::string(detail::kindLabel(g.kind)) + "  (" + std::to_string(g.items.size()) + ")", "", g.kind == detail::Kind::PcPlugin ? kDim : kTeal, false});
                size_t shown = 0;
                for (const detail::Item &it : g.items)
                {
                    if (++shown > 80)
                    {
                        out.push_back({"", "and " + std::to_string(g.items.size() - 80) + " more (the Files tab lists every file)", "", kDim, true});
                        break;
                    }
                    const char *tag = it.state == detail::State::Applied ? (it.wins ? "WINS" : "IN USE") : it.state == detail::State::Loses ? "LOSES" : it.state == detail::State::Off ? "OFF" : "NOT USED";
                    const ImU32 col = it.state == detail::State::Applied ? kGreen : it.state == detail::State::Loses ? kAmber : it.state == detail::State::Off ? kDim : kRed;
                    out.push_back({tag, detail::itemLineText(it), "", col, false});
                    if (const std::string more = detail::itemMoreText(it); !more.empty())
                        out.push_back({"", more, "", kDim, true});
                }
            }
            out.push_back({"CONFLICTS", d.conflicts.empty() ? "none: no other mod changes the same files" : "wins " + std::to_string(d.wins) + ", loses " + std::to_string(d.loses) + " (the Conflicts tab lists them)", "", d.loses ? kAmber : kDim, false});
            std::string keys;
            for (const modkeys::KeyUse &k : modkeys::keyUses())
                if (k.mod == m.name)
                    keys += (keys.empty() ? "" : ", ") + std::string(platform::keyName(k.key)) + (k.exact ? "" : "?");
            if (!keys.empty())
                out.push_back({"KEYS", keys + "   (? = found in the file, not seen in use)", "", kText, false});
            bool data = false;
            for (const Disc::FileReport &f : m.entries)
                if (f.restart && (f.status == FS::Loaded || f.status == FS::Merged))
                    data = true;
            out.push_back({"RESTART", data ? "needs a restart for files the game cannot read again while playing (map and list files, new model ids); the rest applies at once" : "no restart needed", "", data ? kAmber : kDim, false});
            (void)c;
        }
        std::vector<Line> detailLines(const Card &c, const Disc::ModReport &m)
        {
            std::vector<Line> out;
            if (g_tab == 0)
                doesLines(out, c, m);
            else if (g_tab == 1)
            {
                if (c.replaces.empty())
                    out.push_back({"", "no file of this mod matches the game", "", kDim, false});
                for (const Replace &r : c.replaces)
                {
                    Disc::FileReport tmp;
                    tmp.status = r.status;
                    out.push_back({statusTag(r.status), r.text, "", statusColor(tmp), false});
                }
            }
            else if (g_tab == 2)
            {
                if (m.entries.empty())
                    out.push_back({"", "no files in this mod folder", "", kDim, false});
                for (const Disc::FileReport &f : m.entries)
                {
                    std::string fmt = f.ext.empty() ? "" : f.ext.substr(1);
                    if (f.status == FS::PcFormat)
                        fmt += " PC";
                    else if ((f.ext == ".dff" || f.ext == ".txd") && (f.status == FS::Loaded || f.status == FS::Overridden))
                        fmt += " PS2";
                    out.push_back({pcOnlyFile(f) ? "PC ONLY" : statusTag(f.status), f.rel + (f.target.empty() ? "" : "  >  " + f.target), fmt + "  " + sizeText(f.bytes), statusColor(f), false});
                    if (pcOnlyFile(f))
                        out.push_back({"", "PC code (cannot run on this PS2 version) or CLEO script data (not installed by the loader).", "", kDim, true});
                    else if (!f.detail.empty() && f.status != FS::Loaded)
                        out.push_back({"", f.detail, "", kDim, true});
                }
            }
            else if (g_tab == 3)
            {
                bool any = false;
                for (const Disc::Conflict &cf : g_conflicts)
                {
                    const bool mine = cf.winner == m.name || std::find(cf.losers.begin(), cf.losers.end(), m.name) != cf.losers.end();
                    if (!mine)
                        continue;
                    any = true;
                    out.push_back({cf.merged ? "MERGE" : "REPLACE", cf.target, cf.winner == m.name ? "wins" : "loses", cf.winner == m.name ? kGreen : kAmber, false});
                    std::string losers;
                    for (const std::string &l : cf.losers)
                        losers += (losers.empty() ? "" : ", ") + l;
                    out.push_back({"", cf.winner + " wins over " + losers + (cf.note.empty() ? "" : "  (" + cf.note + ")"), "", kDim, true});
                }
                if (!any)
                    out.push_back({"", "no conflicts: no other mod touches these files", "", kDim, false});
            }
            else if (g_tab == 5)
            {
                if (c.readme.empty())
                    out.push_back({"", "no readme in this mod's folder", "", kDim, false});
                else
                {
                    std::istringstream in(c.readme);
                    std::string ln;
                    bool lastBlank = true;
                    int count = 0;
                    while (std::getline(in, ln) && count < 4000)
                    {
                        const bool blank = ln.find_first_not_of(' ') == std::string::npos;
                        if (blank && lastBlank)
                            continue;
                        lastBlank = blank;
                        out.push_back({"", blank ? std::string(" ") : ln, "", kText, false});
                        ++count;
                    }
                }
            }
            else
            {
                { // [sa] verdict: why the chip says what it says (sa_modmgr_verdict.h)
                    out.push_back({"VERDICT", c.verdict.chip + ": " + c.verdict.headline, "", badgeColor(c.badge), false});
                    for (const Why &w : c.verdict.why)
                    {
                        const bool applied = w.group == WhyGroup::Applied, ok = w.group == WhyGroup::NeedsOk, soft = w.harmless || w.group == WhyGroup::Note;
                        out.push_back({applied ? "APPLIED" : ok ? "NEEDS OK" : w.group == WhyGroup::LeftOut ? "LEFT OUT" : w.group == WhyGroup::NotSupported ? "NOT RUN" : "NOTE",
                                       w.text, "", applied ? kGreen : ok ? kAmber : soft ? kDim : w.group == WhyGroup::NotSupported ? kRed : kAmber, false});
                        if (!whyExamples(w).empty())
                            out.push_back({"", whyExamples(w), "", kDim, true});
                    }
                }
                std::vector<std::pair<std::string, int>> groups;
                int pcOnlyCount = 0;
                std::vector<std::pair<ImU32, std::string>> tags;
                for (const Disc::FileReport &f : m.entries)
                {
                    const bool misfit = f.detail.find("misfit") != std::string::npos;
                    if (pcOnlyFile(f))
                    {
                        ++pcOnlyCount;
                        continue;
                    }
                    if (f.status != FS::Unsupported && f.status != FS::Skipped && f.status != FS::Unmatched && f.status != FS::PcFormat && f.status != FS::Planned && !misfit)
                        continue;
                    if (f.status == FS::PcFormat && f.detail.find("loaded by") != std::string::npos)
                        continue;
                    std::string detail = f.detail;
                    if (f.status == FS::PcFormat)
                        detail = f.ext == ".txd" ? "PC-format texture dictionary: needs the host drawer" : "PC-format model: needs the host drawer";
                    const std::string key = std::string(statusTag(f.status)) + "|" + detail;
                    auto it = std::find_if(groups.begin(), groups.end(), [&](const auto &g) { return g.first == key; });
                    if (it == groups.end())
                    {
                        groups.push_back({key, 1});
                        tags.push_back({statusColor(f), f.rel});
                    }
                    else
                        ++it->second;
                }
                if (m.wholeImg) // [sa] a PC copy of a whole disc archive: off until the player says so
                    out.push_back({"ARCHIVE", m.wholeImgOn ? "this mod's whole game archive is used (W leaves it out)" : "this mod has a whole game archive that is not used. Press W (or Use whole archive) to use it: its models and textures replace the disc's", "", m.wholeImgOn ? kDim : kAmber, false});
                for (const std::string &need : m.missing) // [sa] declared dependencies (mod.ini requires=)
                    out.push_back({"NEEDS", "needs the mod \"" + need + "\" (not installed, or switched off)", "", kAmber, false});
                bool data = false; // [sa] only files the game reads once at start count: not scripts, not a CLEO folder's .dat / .ini
                for (const Disc::FileReport &f : m.entries)
                    if (f.restart && (f.status == Disc::FileStatus::Loaded || f.status == Disc::FileStatus::Merged))
                        data = true;
                out.push_back({"APPLIES", data ? "restart needed for files the game cannot read again while playing (map and list files, new model ids). Handling, weapon and ped data, models, textures, sounds and scripts apply at once" : "live: no restart needed", "", kDim, false});
                if (m.hasScripts && !m.scriptAccess)
                    out.push_back({"SCRIPT ACCESS", "off: you took it away. A gives it back", "", kAmber, false});
                if (!m.updateUrl.empty())
                    out.push_back({"UPDATE", "update page: " + m.updateUrl + " (the game downloads nothing)", "", kDim, false});
                if (!m.enabled)
                    out.push_back({"OFF", m.reason.empty() ? "this mod is off" : m.reason, "", kDim, false});
                if (g_restart && data)
                    out.push_back({"RESTART", "data files changed since start: restart to use them", "", kAmber, false});
                for (size_t i = 0; i < groups.size(); ++i)
                {
                    const size_t bar = groups[i].first.find('|');
                    out.push_back({groups[i].first.substr(0, bar), std::to_string(groups[i].second) + " file(s), e.g. " + tags[i].second, "", tags[i].first, false});
                    out.push_back({"", groups[i].first.substr(bar + 1), "", kDim, true});
                }
                if (pcOnlyCount)
                    out.push_back({"INFO", std::to_string(pcOnlyCount) + " PC code / CLEO data file(s) not installed. PC plug-ins (.asi / .dll / .exe) cannot run on this PS2 version.", "", kDim, false});
                if (out.empty())
                    out.push_back({"", "no warnings", "", kDim, false});
            }
            (void)c;
            return out;
        }

        void openFolder()
        {
            Disc *m = mods::current();
            if (!m)
                return;
            const std::string p = sa_util::u8(m->root());
            std::error_code ec;
            fs::create_directories(m->root(), ec);
            if (ps2control::hiddenMode())
            {
                pushMessage("Mods folder (not opened in a hidden run): " + p);
                return;
            }
#if defined(__ANDROID__) || defined(SA_IOS) // [ios] no other program to open it with: its path (the Files app shows it)
            pushMessage("Mods folder: " + p);
#else
            std::string q;
            for (char c : p)
                q += c == '\'' ? std::string("'\\''") : std::string(1, c);
#if defined(_WIN32)
            const std::string cmd = "explorer \"" + p + "\"";
#elif defined(__APPLE__)
            const std::string cmd = "open '" + q + "' &";
#else
            const std::string cmd = "xdg-open '" + q + "' >/dev/null 2>&1 &";
#endif
            pushMessage(std::system(cmd.c_str()) != 0 ? "Could not open the folder: " + p : "Opened " + p);
#endif
        }
        void doReload()
        {
            if (Disc *m = mods::current())
            {
                const std::string r = m->reload();
                pushMessage(r.rfind("ok", 0) == 0 ? "Rescanned the mods folder (" + r.substr(3) + ")" : r);
                refresh();
            }
        }
        // [sa] "Install all": installs everything waiting in the mods inbox (the mods folder / mods/_install, see sa_modmgr.h)
        void installAll()
        {
            if (inboxItems().empty())
            {
                pushMessage("Nothing waiting. Put the mod (.zip .7z .rar, or an Install Creator .exe) in " + inboxPath() + ", then " + ui::prompts::keyOrWord(ui::prompts::device(), "press I", "tap Install", "open the R3 list and choose Install all") + ".");
                return;
            }
            installInbox(true);
        }
        // [sa] Allow / Revoke: the selected mod's script-global access (modmanager.ini [allow]); the scripts restart at once
        void toggleAllow()
        {
            Disc *m = mods::current();
            const Disc::ModReport *r = currentMod();
            if (!m || !r || !r->hasScripts)
            {
                pushMessage("This mod has no scripts.");
                return;
            }
            const bool on = r->scriptAccess;
            const std::string name = r->name;
            if (!m->setScriptAccess(name, !on))
                return;
            g_lastSelected = name;
            m->reload();
            cleo::requestReload();
            pushMessage(name + (on ? ": script access revoked" : ": script access allowed, scripts restarted"));
            refresh();
        }
        // [sa] "Use whole archive": the selected mod's copy of a whole disc archive (a PC gta3.img) on or off (mod.ini img_full)
        void toggleWholeImg()
        {
            Disc *m = mods::current();
            const Disc::ModReport *r = currentMod();
            if (!m || !r || !r->wholeImg)
                return;
            const std::string name = r->name;
            const bool on = !r->wholeImgOn;
            const std::filesystem::path ini = r->dir / "mod.ini";
            std::string text;
            {
                std::ifstream in(ini);
                std::string line;
                while (std::getline(in, line))
                {
                    const size_t eq = line.find('=');
                    std::string key = eq == std::string::npos ? std::string() : line.substr(0, eq);
                    key.erase(std::remove_if(key.begin(), key.end(), [](unsigned char c) { return std::isspace(c); }), key.end());
                    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (key != "img_full")
                        text += line + "\n";
                }
            }
            text += on ? "img_full=1\n" : "img_full=0\n";
            if (!(std::ofstream(ini, std::ios::trunc) << text))
            {
                pushMessage("Can't write this mod's mod.ini.");
                return;
            }
            g_lastSelected = name;
            m->reload();
            pushMessage(name + (on ? ": whole archive in use. Restart the game to apply all of it." : ": whole archive left out. Restart the game to apply it."));
            refresh();
        }
        // a group row: Enter / a tap opens or closes it; its switch turns every part on (or all off when they are all on)
        void openSelected(int dir = 0) // dir: 0 toggles, +1 opens, -1 closes
        {
            const group::Pack *p = currentPack();
            if (!p)
                return;
            const std::string key = p->key;
            group::setPackOpen(key, dir == 0 ? !group::isPackOpen(key) : dir > 0);
            g_lastSelected = "pack:" + key;
            rebuildView();
            g_follow = true;
        }
        void flipPack()
        {
            const group::Pack *p = currentPack();
            if (!p)
                return;
            const bool target = group::flipTarget(*p);
            const std::string name = p->name, key = p->key;
            g_lastSelected = "pack:" + key;
            pushMessage(name + ": " + switchWholePack(key, target));
            refresh();
        }
        void toggleSelected()
        {
            if (currentPack()) // the footer's switch chip on a group row: every part
                return flipPack();
            Disc *m = mods::current();
            const Card *c = current();
            if (!m || !c)
                return;
            const std::string name = c->folder;
            const bool on = c->enabled;
            const bool hadData = m->modNeedsRestart(name); // [sa] a data mod switched OFF needs the restart too (its entries go "off" at the rescan)
            if (!m->setEnabled(name, !on))
                return;
            g_lastSelected = name;
            m->reload();
            const bool restart = m->restartNeeded() && (hadData || m->modNeedsRestart(name));
            if (restart)
            {
                noteRestartChange();
                view::noteRestart(name);
            }
            // [sa] data files are read once at start: say so where the switch was used (also on touch, no footer hint there)
            pushMessage(name + (on ? " switched off" : " switched on") + (restart ? ": data files apply at the next start" : ""));
            refresh();
        }
        void moveSelected(int dir)
        {
            Disc *m = mods::current();
            const Card *c = current();
            if (!m || !c)
                return;
            const std::string name = c->folder;
            if (!m->movePriority(name, dir))
            {
                pushMessage(name + (dir > 0 ? " already loads last" : " already loads first"));
                return;
            }
            g_lastSelected = name;
            m->reload();
            refresh();
            pushMessage(name + (dir > 0 ? ": loads later now (wins over the one below)" : ": loads earlier now"));
        }
        // [sa] "also touches" (view::touches): a category chip matches the mods that only touch the kind, too
        void toggleTouches()
        {
            view::setTouches(!view::touches());
            if (g_cat >= 0 && categoryCount(static_cast<meta::Category>(g_cat)) == 0)
                g_cat = -1;
            g_gridOff = 0.0f;
            rebuildView();
            pushMessage(view::touches() ? "Categories now include mods that only touch them." : "Each mod is listed under its main category only.");
        }
        void cycleCategory(int dir)
        {
            if (newUi())
            {
                g_cat = view::stepCategory(g_cards, g_cat, dir); // All, then the categories that exist, in the launcher's order
            }
            else
            {
                g_cat += dir;
                if (g_cat >= kCategoryCount)
                    g_cat = -1;
                if (g_cat < -1)
                    g_cat = kCategoryCount - 1;
            }
            g_chipFollow = true;
            g_gridOff = 0.0f;
            rebuildView();
        }

        // ---- placeholder icons, one per category ----
        void drawPlaceholder(ImDrawList *dl, ImVec2 a, ImVec2 b, Category cat, bool planned, float fs)
        {
            ImU32 tint;
            switch (cat)
            {
            case Category::Vehicle: tint = rgba(72, 160, 200); break;
            case Category::Weapon: tint = rgba(220, 120, 90); break;
            case Category::Script: tint = rgba(120, 210, 140); break;
            case Category::Data: tint = rgba(230, 190, 90); break;
            case Category::Texture: tint = rgba(190, 130, 220); break;
            case Category::Animation: tint = rgba(240, 150, 190); break;
            default: tint = rgba(150, 160, 175); break;
            }
            dl->AddRectFilledMultiColor(a, b, ui::theme::palette().control, ui::theme::palette().control, ui::theme::hex(0x120E16), ui::theme::hex(0x120E16));
            const float cx = (a.x + b.x) * 0.5f, cy = (a.y + b.y) * 0.5f, u = std::min(b.x - a.x, (b.y - a.y) * 1.7f) * 0.085f;
            const float th = std::max(2.0f, fs * 0.16f);
            switch (cat)
            {
            case Category::Vehicle:
                dl->AddRectFilled(ImVec2(cx - 3.2f * u, cy - 0.2f * u), ImVec2(cx + 3.2f * u, cy + 1.2f * u), tint, u * 0.4f);
                dl->AddRectFilled(ImVec2(cx - 1.7f * u, cy - 1.5f * u), ImVec2(cx + 1.4f * u, cy - 0.1f * u), tint, u * 0.5f);
                dl->AddCircleFilled(ImVec2(cx - 1.8f * u, cy + 1.3f * u), 0.7f * u, ui::theme::hex(0x120E16));
                dl->AddCircle(ImVec2(cx - 1.8f * u, cy + 1.3f * u), 0.7f * u, tint, 0, th);
                dl->AddCircleFilled(ImVec2(cx + 1.8f * u, cy + 1.3f * u), 0.7f * u, ui::theme::hex(0x120E16));
                dl->AddCircle(ImVec2(cx + 1.8f * u, cy + 1.3f * u), 0.7f * u, tint, 0, th);
                break;
            case Category::Weapon:
                dl->AddRectFilled(ImVec2(cx - 3.0f * u, cy - 1.0f * u), ImVec2(cx + 2.6f * u, cy + 0.2f * u), tint, u * 0.2f);
                dl->AddRectFilled(ImVec2(cx - 0.4f * u, cy + 0.1f * u), ImVec2(cx + 0.8f * u, cy + 2.0f * u), tint, u * 0.2f);
                dl->AddRectFilled(ImVec2(cx - 3.4f * u, cy - 0.7f * u), ImVec2(cx - 2.9f * u, cy - 0.3f * u), tint);
                break;
            case Category::Script:
                dl->AddText(ImGui::GetFont(), u * 3.0f, ImVec2(cx - 1.9f * u, cy - 1.7f * u), tint, "</>");
                break;
            case Category::Data:
                for (int i = 0; i < 4; ++i)
                    dl->AddRectFilled(ImVec2(cx - 3.0f * u, cy - 1.8f * u + i * 1.0f * u), ImVec2(cx + (i % 2 ? 1.5f : 3.0f) * u, cy - 1.3f * u + i * 1.0f * u), tint, u * 0.15f);
                break;
            case Category::Texture:
                for (int y = 0; y < 3; ++y)
                    for (int x = 0; x < 4; ++x)
                        dl->AddRectFilled(ImVec2(cx - 2.0f * u + x * u, cy - 1.5f * u + y * u), ImVec2(cx - 1.0f * u + x * u, cy - 0.5f * u + y * u),
                                          (x + y) % 2 ? tint : rgba(70, 60, 90));
                break;
            case Category::Animation:
                dl->AddCircle(ImVec2(cx, cy - 1.6f * u), 0.5f * u, tint, 0, th);
                dl->AddLine(ImVec2(cx, cy - 1.1f * u), ImVec2(cx, cy + 0.7f * u), tint, th);
                dl->AddLine(ImVec2(cx - 1.2f * u, cy - 0.5f * u), ImVec2(cx + 1.3f * u, cy - 0.9f * u), tint, th);
                dl->AddLine(ImVec2(cx, cy + 0.7f * u), ImVec2(cx - 1.0f * u, cy + 2.0f * u), tint, th);
                dl->AddLine(ImVec2(cx, cy + 0.7f * u), ImVec2(cx + 1.2f * u, cy + 1.9f * u), tint, th);
                break;
            default:
                dl->AddRect(ImVec2(cx - 1.8f * u, cy - 1.6f * u), ImVec2(cx + 1.8f * u, cy + 1.6f * u), tint, u * 0.2f, 0, th);
                dl->AddLine(ImVec2(cx - 1.8f * u, cy - 0.6f * u), ImVec2(cx + 1.8f * u, cy - 0.6f * u), tint, th);
                break;
            }
            if (planned)
                dl->AddText(ImGui::GetFont(), fs * 0.7f, ImVec2(a.x + fs * 0.4f, b.y - fs * 1.2f), rgba(170, 140, 230), "planned category");
        }

        void drawPicture(ImDrawList *dl, ImVec2 a, ImVec2 b, const Card &c, float fs, float alpha)
        {
            const Disc::ModReport *mr = nullptr;
            for (const Disc::ModReport &m : g_mods)
                if (m.name == c.folder)
                    mr = &m;
            ImTextureData *tex = mr ? pictureFor(c, *mr) : nullptr;
            if (tex)
            {
                // cover the frame, keeping the picture's shape
                const float fw = b.x - a.x, fh = b.y - a.y, ar = static_cast<float>(tex->Width) / tex->Height, far = fw / fh;
                ImVec2 uv0(0, 0), uv1(1, 1);
                if (ar > far)
                    uv0.x = (1.0f - far / ar) * 0.5f, uv1.x = 1.0f - uv0.x;
                else
                    uv0.y = (1.0f - ar / far) * 0.5f, uv1.y = 1.0f - uv0.y;
                dl->AddImage(tex->GetTexRef(), a, b, uv0, uv1, rgba(255, 255, 255, alpha));
            }
            else
                drawPlaceholder(dl, a, b, c.category, c.planned, fs);
        }

        // ---- wrapped text, badges, chips (a phone shows whole sentences: nothing is cut to one line) ----
        // a modal panel over the page (x0, y0, w, h dimmed): the panel at (px, py, pw, ph), its teal frame and title (titleX in)
        void modalPanel(ImDrawList *dl, ImFont *font, float fs, float x0, float y0, float w, float h, float px, float py, float pw, float ph, float titleX,
                        const char *title)
        {
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), rgba(0, 0, 0, 0.55f), fs * 0.5f);
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), ui::theme::palette().header, fs * 0.5f);
            dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), kTeal, fs * 0.5f, 0, 2.0f);
            dl->AddText(font, fs * 1.0f, ImVec2(px + titleX, py + fs * 0.6f), kTeal, title);
        }
        float wrapH(ImFont *f, float size, float wrapW, const std::string &t)
        {
            return t.empty() ? 0.0f : f->CalcTextSizeA(size, FLT_MAX, wrapW, t.c_str()).y;
        }
        float drawWrap(ImDrawList *dl, ImFont *f, float size, float x, float y, float wrapW, ImU32 c, const std::string &t)
        {
            if (t.empty())
                return 0.0f;
            dl->AddText(f, size, ImVec2(x, y), c, t.c_str(), nullptr, wrapW);
            return wrapH(f, size, wrapW, t);
        }
        struct BadgeBox
        {
            float w = 0.0f, h = 0.0f, tw = 0.0f; // the pill; tw: the text's wrap width
        };
        // A status pill that never overflows: when the text is wider than `maxW` it wraps inside the pill.
        BadgeBox badgeBox(ImFont *f, float size, float maxW, const std::string &t)
        {
            BadgeBox b;
            const float px = size * 0.55f, py = size * 0.28f;
            const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str());
            if (ts.x + 2.0f * px <= maxW)
            {
                b.w = ts.x + 2.0f * px;
                b.h = ts.y + 2.0f * py;
                b.tw = ts.x + 2.0f;
                return b;
            }
            b.w = std::max(maxW, size * 6.0f);
            b.tw = b.w - 2.0f * px;
            b.h = wrapH(f, size, b.tw, t) + 2.0f * py;
            return b;
        }
        void drawBadge(ImDrawList *dl, ImFont *f, float size, float x, float y, const BadgeBox &b, const std::string &t, ImU32 color)
        {
            const float round = std::min(b.h * 0.5f, size * 0.9f);
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + b.w, y + b.h), rgba(14, 10, 18, 0.88f), round);
            dl->AddRect(ImVec2(x, y), ImVec2(x + b.w, y + b.h), color, round, 0, 1.2f);
            dl->AddText(f, size, ImVec2(x + size * 0.55f, y + size * 0.28f), color, t.c_str(), nullptr, b.tw);
        }
        // Chips laid out left to right, a new line when the next one does not fit.
        struct ChipBox
        {
            float x = 0, y = 0, w = 0, h = 0;
        };
        float flowChips(ImFont *f, float size, float padX, float chH, float gap, float x0, float maxX, const std::vector<std::string> &labels, std::vector<ChipBox> &out)
        {
            out.clear();
            float cx = x0, cy = 0.0f;
            for (const std::string &l : labels)
            {
                const float cw = f->CalcTextSizeA(size, FLT_MAX, 0.0f, l.c_str()).x + padX * 2.0f;
                if (cx > x0 && cx + cw > maxX)
                    cx = x0, cy += chH + gap;
                out.push_back({cx, cy, std::min(cw, maxX - x0), chH});
                cx += cw + gap;
            }
            return labels.empty() ? 0.0f : cy + chH;
        }

        // [sa] text cut to one line with "..." (never a half letter); the full text is in the mod's page
        std::string fitText(ImFont *f, float size, float maxW, const std::string &t)
        {
            if (t.empty() || maxW <= 0.0f)
                return std::string();
            const float full = f->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str()).x;
            if (full <= maxW)
                return t;
            auto cutLast = [](std::string &x) {
                size_t e = x.size();
                while (e > 0 && (static_cast<unsigned char>(x[e - 1]) & 0xC0) == 0x80)
                    --e; // a UTF-8 continuation byte belongs to the sequence before it
                if (e > 0)
                    --e;
                x.resize(e);
            };
            std::string s = t;
            const size_t guess = std::max<size_t>(1, static_cast<size_t>(static_cast<float>(t.size()) * maxW / full));
            while (s.size() > guess)
                cutLast(s);
            while (!s.empty())
            {
                const std::string cand = s + "...";
                if (f->CalcTextSizeA(size, FLT_MAX, 0.0f, cand.c_str()).x <= maxW)
                    return cand;
                cutLast(s);
            }
            return std::string();
        }
        using view::oneLine;      // a description on one line (sa_modmgr_view.h)
        using view::categoryLine; // the ONE primary category ("Vehicles"); the other kinds are small "+Scripts" marks
        // the grey line under a mod's name: category, author, version (the earlier screen: author, version, else the loader's kind)
        std::string rowLine2(const Card &c)
        {
            const std::string av = c.author.empty() ? std::string() : c.author + (c.version.empty() ? "" : "  v" + c.version);
            if (!newUi())
                return (c.author.empty() ? c.subtitle : av) + (c.pack.empty() ? "" : "   pack");
            return categoryLine(c) + (av.empty() ? "" : "  -  " + av) + (c.pack.empty() ? "" : "   pack");
        }
        // status marks next to the verdict chip: conflicts, a pending restart, a missing requirement
        struct Tag
        {
            std::string text;
            ImU32 color;
        };
        ImU32 toneColor(view::Tone t)
        {
            switch (t)
            {
            case view::Tone::Dim: return ui::theme::palette().faint;
            case view::Tone::Teal: return kTeal;
            case view::Tone::Green: return kGreen;
            case view::Tone::Amber: return kAmber;
            case view::Tone::Red: return kRed;
            case view::Tone::Blue: return kBlue;
            case view::Tone::Purple: return rgba(170, 140, 230);
            }
            return kDim;
        }
        std::vector<Tag> rowTags(const Card &c)
        {
            std::vector<Tag> v;
            const Disc::ModReport *rep = nullptr;
            for (const Disc::ModReport &m : g_mods)
                if (m.name == c.folder)
                {
                    rep = &m;
                    break;
                }
            for (const view::Mark &m : view::marks(c, g_rowStat, rep))
                v.push_back({m.text, toneColor(m.tone)});
            return v;
        }
        // The tags in a row, a new line when one does not fit; returns the height (draws only with `dl`).
        float tagsFlow(ImDrawList *dl, ImFont *f, float size, float x, float y, float maxW, const std::vector<Tag> &tags)
        {
            float cx = 0.0f, cy = 0.0f, lineH = 0.0f;
            for (const Tag &t : tags)
            {
                const BadgeBox b = badgeBox(f, size, maxW, t.text);
                if (cx > 0.0f && cx + b.w > maxW)
                    cx = 0.0f, cy += lineH + size * 0.3f, lineH = 0.0f;
                if (dl)
                    drawBadge(dl, f, size, x + cx, y + cy, b, t.text, t.color);
                cx += b.w + size * 0.4f;
                lineH = std::max(lineH, b.h);
            }
            return tags.empty() ? 0.0f : cy + lineH;
        }
        // The state colour of a row's left edge: what the loader really did, amber when it loses files to another mod.
        ImU32 stateColor(const Card &c) { return toneColor(view::stateTone(c)); }
        void drawStripe(ImDrawList *dl, float ax, float ay, float by, float round, const Card &c)
        {
            if (!newUi())
                return;
            dl->AddRectFilled(ImVec2(ax, ay + round * 0.5f), ImVec2(ax + std::max(3.0f, round * 0.35f), by - round * 0.5f), stateColor(c));
        }

        // the cell every mod and group row stands in: a surface, the selection ring or the faint outline
        void cardFrame(ImDrawList *dl, float ax, float ay, float bx, float by, bool sel, float round)
        {
            dl->AddRectFilled(ImVec2(ax, ay), ImVec2(bx, by), ui::theme::withAlpha(ui::theme::palette().surface, 0.95f), round);
            if (sel)
                dl->AddRect(ImVec2(ax - 1.0f, ay - 1.0f), ImVec2(bx + 1.0f, by + 1.0f), kTeal, round, 0, 2.5f);
            else
                dl->AddRect(ImVec2(ax, ay), ImVec2(bx, by), ui::theme::palette().controlLine, round, 0, 1.0f);
        }
        // A pack's group row: the same cell as a mod's (a row on one pane, a card on two), no picture: the count stands there.
        // Tap: opens / closes it; the switch (right) turns every part on / off.
        std::vector<Tag> packTags(const group::Pack &p)
        {
            std::vector<Tag> v;
            for (const view::Mark &m : group::packMarks(p, group::conflictsOf(p, g_conflicts)))
                v.push_back({m.text, toneColor(m.tone)});
            return v;
        }
        ImU32 packStripe(const group::Pack &p) { return p.on == 0 ? ui::theme::palette().faint : p.off == 0 ? kGreen : kTeal; }
        void packChevron(ImDrawList *dl, float cx, float cy, float r, bool open, ImU32 col)
        {
            if (open)
                dl->AddTriangleFilled(ImVec2(cx - r, cy - r * 0.5f), ImVec2(cx + r, cy - r * 0.5f), ImVec2(cx, cy + r * 0.6f), col);
            else
                dl->AddTriangleFilled(ImVec2(cx - r * 0.5f, cy - r), ImVec2(cx - r * 0.5f, cy + r), ImVec2(cx + r * 0.6f, cy), col);
        }
        void packSwitch(ImDrawList *dl, ImVec2 p0, float pw, float ph, bool on)
        {
            dl->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), on ? kTeal : ui::theme::palette().control, ph * 0.5f);
            dl->AddCircleFilled(ImVec2(on ? p0.x + pw - ph * 0.5f : p0.x + ph * 0.5f, p0.y + ph * 0.5f), ph * 0.38f, on ? kInk : ui::theme::palette().dim);
        }
        std::string packLine2(const group::Pack &p, const group::Entry &e)
        {
            return group::packSubLine(p) + (e.matching != static_cast<int>(p.parts.size()) ? "  -  " + std::to_string(e.matching) + " of " + std::to_string(p.parts.size()) + " match" : "");
        }
        // a pack row's name (one pane): from after its chevron to the switch
        float packNameWidth(float fs, float cardW, float zoneW) { return cardW - zoneW - fs * 2.1f; }
        void drawPackCell(ImDrawList *dl, ImFont *font, float fs, float ax, float ay, float bx, float by, bool sel, bool grid, const group::Pack &p, const group::Entry &e,
                          float zoneW)
        {
            const float round = fs * 0.4f;
            const bool all = group::groupOn(p);
            const ImU32 tint = p.on == 0 ? kDim : kText;
            cardFrame(dl, ax, ay, bx, by, sel, round);
            dl->AddRectFilled(ImVec2(ax, ay + round * 0.5f), ImVec2(ax + std::max(3.0f, round * 0.35f), by - round * 0.5f), packStripe(p));
            const float sx = grid ? ax + fs * 0.6f : ax + fs * 0.9f;
            const float cy = grid ? ay + fs * 1.1f : ay + (by - ay) * 0.5f;
            packChevron(dl, sx, cy, fs * 0.38f, e.open, kTeal);
            const float tx = sx + fs * 0.9f;
            const float lw = (grid ? bx - fs * 0.5f : bx - zoneW - fs * 0.3f) - tx;
            dl->PushClipRect(ImVec2(ax, ay), ImVec2(bx, by), true);
            if (grid)
            {
                const float more = drawWrap(dl, font, fs * 0.92f, tx, ay + fs * 0.45f, lw, tint, p.name) - wrapH(font, fs * 0.92f, lw, "A");
                dl->AddText(font, fs * 0.72f, ImVec2(ax + fs * 0.5f, ay + fs * 1.75f + more), kDim, fitText(font, fs * 0.72f, bx - ax - fs, packLine2(p, e)).c_str());
                float ty = ay + fs * 2.9f + more;
                for (const Tag &tg : packTags(p))
                {
                    const BadgeBox tb = badgeBox(font, fs * 0.62f, (bx - ax) * 0.6f, tg.text);
                    drawBadge(dl, font, fs * 0.62f, ax + fs * 0.5f, ty, tb, tg.text, tg.color);
                    ty += tb.h + fs * 0.2f;
                }
                dl->AddText(font, fs * 0.66f, ImVec2(ax + fs * 0.5f, by - fs * 1.2f), ui::theme::palette().faint, e.open ? "open: tap to close" : "pack: tap to open");
                packSwitch(dl, ImVec2(bx - fs * 1.9f - fs * 0.5f, by - fs * 0.95f - fs * 0.5f), fs * 1.9f, fs * 0.95f, all);
            }
            else
            {
                const float more = drawWrap(dl, font, fs, tx, ay + fs * 0.4f, lw, tint, p.name) - wrapH(font, fs, lw, "A");
                float mx = bx - zoneW - fs * 0.4f;
                const std::vector<Tag> tags = packTags(p);
                for (size_t i = tags.size(); i-- > 0;)
                {
                    const BadgeBox tb = badgeBox(font, fs * 0.62f, lw * 0.5f, tags[i].text);
                    mx -= tb.w;
                    drawBadge(dl, font, fs * 0.62f, mx, ay + fs * 1.55f + more, tb, tags[i].text, tags[i].color);
                    mx -= fs * 0.3f;
                }
                dl->AddText(font, fs * 0.78f, ImVec2(tx, ay + fs * 1.6f + more), kDim, fitText(font, fs * 0.78f, std::max(fs * 3.0f, mx - tx), packLine2(p, e)).c_str());
                packSwitch(dl, ImVec2(bx - zoneW * 0.5f - fs * 1.1f, ay + (by - ay) * 0.5f - fs * 0.55f), fs * 2.2f, fs * 1.1f, all);
            }
            dl->PopClipRect();
        }
        // the right pane for a selected group row
        void drawPackDetail(ImDrawList *dl, ImFont *font, float fs, float rx0, float y, float rw, float bottom, const group::Pack &p, const group::Entry &e)
        {
            const group::Conflicts cf = group::conflictsOf(p, g_conflicts);
            dl->PushClipRect(ImVec2(rx0, y), ImVec2(rx0 + rw + 2.0f, bottom), true);
            y += drawWrap(dl, font, fs * 1.1f, rx0, y, rw, kText, p.name) + fs * 0.2f;
            y += drawWrap(dl, font, fs * 0.85f, rx0, y, rw, kDim, group::packSubLine(p)) + fs * 0.5f;
            y += drawWrap(dl, font, fs * 0.84f, rx0, y, rw, kText, group::packHelp(p, cf, e.matching).substr(p.name.size() + 2)) + fs * 0.4f;
            int shown = 0;
            for (int ci : p.parts)
            {
                if (y > bottom - fs * 1.2f)
                    break;
                const Card &c = g_cards[static_cast<size_t>(ci)];
                dl->AddText(font, fs * 0.82f, ImVec2(rx0, y), c.enabled ? kText : kDim, fitText(font, fs * 0.82f, rw - fs * 3.5f, cardName(c)).c_str());
                const std::string st = c.enabled ? "on" : "off";
                dl->AddText(font, fs * 0.82f, ImVec2(rx0 + rw - font->CalcTextSizeA(fs * 0.82f, 1e9f, 0.0f, st.c_str()).x, y), c.enabled ? kGreen : kDim, st.c_str());
                y += fs * 1.2f;
                ++shown;
            }
            if (shown < static_cast<int>(p.parts.size()))
                dl->AddText(font, fs * 0.78f, ImVec2(rx0, y), kDim, ("+" + std::to_string(static_cast<int>(p.parts.size()) - shown) + " more (open the group to see them)").c_str());
            dl->PopClipRect();
        }

        // ---- the detail text of the selected mod, as wrapped, variable-height lines (cached: a mod can have thousands of files) ----
        struct DetailCache
        {
            std::string key;
            std::vector<Line> lines;
            ui::list::Layout layout;
            bool hasInfo = false; // item 0 on the first tab: the facts and the description
        };
        struct InfoBlock
        {
            float size, gap;
            ImU32 color;
            std::string text;
        };
        std::vector<InfoBlock> infoBlocks(float fs, const Card &c, const Disc::ModReport &m)
        {
            std::vector<InfoBlock> v;
            std::string mt = c.folder != c.name ? "folder " + c.folder + "   " : std::string();
            mt += std::to_string(c.activeFiles) + " active / " + std::to_string(c.totalFiles) + " files, " + sizeText(c.bytes) + ", priority " + std::to_string(c.priority);
            if (!c.pack.empty())
                mt += ", pack " + c.pack;
            v.push_back({fs * 0.78f, fs * 0.2f, kDim, mt});
            if (newUi())
            {
                std::string cl = "Category: ";
                const std::vector<meta::Category> all = c.cats.all();
                for (size_t i = 0; i < all.size(); ++i)
                    cl += (i ? ", " : "") + std::string(meta::categoryLabel(all[i])) + (c.cats.files[static_cast<int>(all[i])] > 0 ? " (" + std::to_string(c.cats.files[static_cast<int>(all[i])]) + ")" : "");
                v.push_back({fs * 0.78f, fs * 0.2f, kDim, cl});
                const auto it = g_rowStat.find(c.folder);
                if (it != g_rowStat.end() && (it->second.loses > 0 || it->second.wins > 0))
                {
                    std::string cf = "Conflicts: ";
                    if (it->second.loses > 0)
                        cf += "loses " + std::to_string(it->second.loses) + " file(s) to " + it->second.rival + (it->second.wins > 0 ? ", " : "");
                    if (it->second.wins > 0)
                        cf += "wins " + std::to_string(it->second.wins);
                    v.push_back({fs * 0.78f, fs * 0.2f, it->second.loses > 0 ? kAmber : kDim, cf + "  (the Conflicts tab lists them)"});
                }
                if (view::restartNoted(c.folder))
                    v.push_back({fs * 0.78f, fs * 0.2f, kBlue, "Restart needed: data files apply at the next start."});
            }
            v.push_back({fs * 0.86f, fs * 0.2f, badgeColor(c.badge), c.verdict.headline}); // [sa] verdict
            if (!c.verdict.kinds.empty())
            {
                std::string k = "contains: ";
                for (size_t i = 0; i < c.verdict.kinds.size(); ++i)
                    k += (i ? ", " : "") + c.verdict.kinds[i];
                v.push_back({fs * 0.76f, fs * 0.2f, kDim, k});
            }
            if (!m.layout.empty())
                v.push_back({fs * 0.78f, fs * 0.2f, kDim, "layout: " + m.layout});
            if (!c.description.empty())
                v.push_back({fs * 0.9f, fs * 0.3f, kText, c.description});
            if (!c.summary.empty() && c.summary != c.description)
                v.push_back({fs * 0.82f, fs * 0.3f, kDim, "What it changes: " + c.summary});
            std::string from = c.descSource.empty() ? std::string() : "Text from: " + c.descSource;
            if (!c.edited.empty())
                from += (from.empty() ? "" : "   ") + std::string("edited by you: ") + c.edited;
            if (!from.empty())
                v.push_back({fs * 0.72f, fs * 0.2f, ui::theme::palette().faint, from});
            return v;
        }
        float infoHeight(ImFont *f, float fs, float rw, const Card &c, const Disc::ModReport &m)
        {
            float h = fs * 0.3f;
            for (const InfoBlock &b : infoBlocks(fs, c, m))
                h += wrapH(f, b.size, rw, b.text) + b.gap;
            return h;
        }
        void buildDetailCache(DetailCache &dc, ImFont *f, float fs, float rw, bool single, const Card &c, const Disc::ModReport &m)
        {
            const std::string key = c.folder + "|" + std::to_string(g_tab) + "|" + std::to_string(g_dataRev) + (g_restart ? "r|" : "|") + std::to_string(static_cast<int>(rw)) + "|" +
                                    std::to_string(static_cast<int>(fs * 10.0f)) + (single ? "s" : "w");
            if (key == dc.key)
                return;
            dc.key = key;
            dc.lines = detailLines(c, m);
            dc.layout.clear();
            dc.hasInfo = g_tab == 0;
            if (dc.hasInfo)
                dc.layout.add(infoHeight(f, fs, rw, c, m));
            const float baseH = std::round(fs * 1.2f), ts = fs * 0.84f, tagW = fs * (single ? 5.6f : 6.2f);
            for (const Line &l : dc.lines)
            {
                float h;
                if (l.sub)
                    h = std::max(baseH * 0.8f, wrapH(f, fs * 0.74f, rw - tagW, l.text) + fs * 0.12f);
                else
                {
                    float textW = rw - (l.tag.empty() ? 0.0f : tagW) - fs * 0.3f, extra = 0.0f;
                    if (!l.right.empty())
                    {
                        const float rs = f->CalcTextSizeA(fs * 0.7f, FLT_MAX, 0.0f, l.right.c_str()).x;
                        if (single || rs > textW * 0.4f)
                            extra = wrapH(f, fs * 0.72f, textW, l.right); // below the text
                        else
                            textW -= rs + fs * 0.5f;
                    }
                    h = std::max(baseH, wrapH(f, ts, std::max(fs * 4.0f, textW), l.text) + extra + fs * 0.12f);
                }
                dc.layout.add(h);
            }
        }

        struct Metrics
        {
            float fs, pad, w, h, gridW, gap, cardW, cardH, picH;
            int cols;
            bool single; // one pane: a list of mods, a mod's page after a tap (a phone, or a narrow window)
        };
        Metrics metrics()
        {
            Metrics m;
            // [uipolish] the shared text size (ui/theme.h; a dense page: 90 % of the menus' body text), in the safe area.
            // On a touch screen the full size: the page is read at arm's length.
            const ui::theme::Metrics &tm = ui::theme::metrics();
            const bool touch = ui::touchmenu::touchMode();
            m.fs = ui::theme::bodySize(touch ? 1.0f : 0.9f);
            m.pad = std::round(m.fs * 0.8f);
            const float availW = tm.x1 - tm.x0, availH = tm.y1 - tm.y0;
            const float wideW = std::min(availW * 0.97f, std::round(m.fs * 92.0f));
            m.single = touch || wideW < m.fs * 70.0f;
            const float top = ui::touchmenu::topInset(); // [sa] below the touch top row
            if (m.single)
            {
                m.w = std::min(availW * 0.97f, std::round(m.fs * (touch ? 52.0f : 62.0f)));
                m.h = std::min(availH * 0.96f - top, std::round(m.fs * 80.0f));
                m.gridW = m.w;
                m.gap = std::round(m.fs * 0.5f);
                m.cols = 1;
                m.cardW = m.w - m.pad * 2.0f;
                m.cardH = m.picH = 0.0f; // rows have their own heights
                return m;
            }
            m.w = wideW;
            m.h = std::min(availH * 0.96f - top, std::round(m.fs * 46.0f));
            m.gridW = std::round(m.w * 0.58f);
            m.gap = std::round(m.fs * 0.6f);
            const float target = m.fs * 11.0f;
            m.cols = std::max(1, static_cast<int>((m.gridW - m.pad - m.gap) / (target + m.gap)));
            m.cardW = std::floor((m.gridW - m.pad * 1.4f - m.gap * static_cast<float>(m.cols - 1)) / static_cast<float>(m.cols));
            m.picH = std::round(m.cardW * 0.52f);
            m.cardH = m.picH + std::round(m.fs * (newUi() ? 5.4f : 4.3f));
            return m;
        }

        // ---- edit info: title, author, version, description, saved to the mod's own mod.ini (never to the archive it came from) ----
        // The shared text form (ui/text_form.h): real Dear ImGui fields (a phone's keyboard comes up), a letter picker on a pad.
        void startEdit()
        {
            const Card *c = current();
            const Disc::ModReport *m = currentMod();
            if (!c || !m)
                return;
            ui::textform::Form f;
            f.title = "EDIT MOD INFO";
            f.note = "Saved to this mod's mod.ini. The original archive is not changed. The folder keeps its name. Clear a field to get the automatic text back.";
            const std::string v[4] = {m->title, m->author, m->version, c->description};
            static const char *labels[4] = {"Title", "Author", "Version", "Description"};
            for (int i = 0; i < 4; ++i)
                f.fields.push_back({labels[i], v[i], i == 3 ? 500 : 120, i == 3});
            g_more = false;
            const std::string folder = c->folder;
            f.onSave = [folder, v](const std::vector<std::string> &now) {
                Disc *md = mods::current();
                const Disc::ModReport *r = nullptr;
                for (const Disc::ModReport &x : g_mods)
                    if (x.name == folder)
                        r = &x;
                if (!md || !r)
                    return;
                static const char *keys[4] = {"name", "author", "version", "description"};
                std::vector<std::pair<std::string, std::string>> fields;
                for (int i = 0; i < 4; ++i)
                    if (v[i] != now[static_cast<size_t>(i)])
                        fields.emplace_back(keys[i], now[static_cast<size_t>(i)]);
                std::string why;
                if (fields.empty())
                    pushMessage("Nothing changed.");
                else if (!meta::saveMeta(r->dir, fields, why))
                    pushMessage("Could not save: " + why);
                else
                {
                    g_lastSelected = r->name;
                    md->reload();
                    refresh();
                    pushMessage(r->name + ": saved to its mod.ini (" + std::to_string(fields.size()) + " field" + (fields.size() > 1 ? "s" : "") + "). The original archive is unchanged.");
                }
            };
            ui::textform::openForm(std::move(f));
            g_gesture.reset();
        }
        // [sa] the pad's "more actions" list (R3): what the keyboard has on letters, the chips on a mouse / finger
        enum MoreId { MoreEdit, MoreAllow, MoreWholeImg, MoreSearch, MoreFolder, MoreInstall, MorePath, MoreRestart, MorePackSwitch, MorePackOpen, MoreSmaller, MoreBigger, MoreKeys };
        struct MoreItem
        {
            std::string label;
            MoreId id;
        };
        // [sa] Keys: the selected mod's keys are changed on the Mods tab; the card page closes and that page opens
        void openKeys()
        {
            const Disc::ModReport *r = currentMod();
            if (!r || !modkeymap::keymapOn())
                return;
            const std::string folder = r->name; // setOpen(false) may drop the list r points into
            setOpen(false);
            menu::openModKeys(folder);
        }
        std::vector<MoreItem> moreItems()
        {
            std::vector<MoreItem> v;
            const Disc::ModReport *r = currentMod();
            if (const group::Pack *gp = currentPack())
            {
                v.push_back({group::groupOn(*gp) ? "Switch the whole pack off" : "Switch the whole pack on", MorePackSwitch});
                v.push_back({group::isPackOpen(gp->key) ? "Close the pack" : "Open the pack", MorePackOpen});
            }
            if (current() && r)
                v.push_back({"Edit info (title, author, description)", MoreEdit});
            if (r && r->hasScripts)
            {
                const bool on = r->scriptAccess;
                v.push_back({on ? "Revoke script access" : "Allow script access", MoreAllow});
            }
            if (r && modkeymap::keymapOn())
                v.push_back({"Keys", MoreKeys});
            if (r && r->wholeImg)
                v.push_back({r->wholeImgOn ? "Leave whole archive out" : "Use whole archive", MoreWholeImg});
            v.push_back({"Search", MoreSearch});
            v.push_back({"Open the mods folder", MoreFolder});
            v.push_back({"Install all (inbox)", MoreInstall});
            v.push_back({"Type a path to install", MorePath});
            if (g_restart)
                v.push_back({"Restart now", MoreRestart});
            v.push_back({"Smaller menus", MoreSmaller});
            v.push_back({"Bigger menus", MoreBigger});
            return v;
        }
        void runMore(MoreId id)
        {
            switch (id)
            {
            case MoreEdit: startEdit(); break;
            case MorePackSwitch: flipPack(); break;
            case MorePackOpen: openSelected(); break;
            case MoreWholeImg: toggleWholeImg(); break;
            case MoreAllow: toggleAllow(); break;
            case MoreKeys: openKeys(); break;
            case MoreSearch: g_searching = true, g_search.clear(), rebuildView(); break;
            case MoreFolder: openFolder(); break;
            case MoreInstall: installAll(); break;
            case MorePath: g_prompting = true, g_promptText.clear(), g_promptOne = false; break;
            case MoreSmaller: ui::touchmenu::stepMenuSize(-1); break;
            case MoreBigger: ui::touchmenu::stepMenuSize(1); break;
            case MoreRestart:
                if (!platform::relaunchSelf())
                    pushMessage("Can't restart from here. Close the game and start it again.");
                break;
            }
        }
        void drawMore(ImDrawList *dl, ImFont *font, float fs, float x0, float y0, float w, float h)
        {
            const std::vector<MoreItem> items = moreItems();
            g_moreSel = std::clamp(g_moreSel, 0, std::max(0, static_cast<int>(items.size()) - 1));
            const std::vector<ui::prompts::Item> hints = ui::prompts::items(ui::prompts::modBayMoreHints());
            const float hs = fs * 0.68f, rowH = std::min(fs * 1.8f, h * 0.72f / static_cast<float>(std::max<size_t>(1, items.size()))), pw = std::min(w * 0.9f, fs * 24.0f);
            const float ph = fs * 2.4f + rowH * static_cast<float>(items.size()) + fs * 0.4f + ui::prompts::linesHeight(1, hs) + fs * 0.5f;
            const float px = x0 + (w - pw) * 0.5f, py = y0 + (h - ph) * 0.5f;
            modalPanel(dl, font, fs, x0, y0, w, h, px, py, pw, ph, fs * 0.8f, "More actions");
            for (size_t i = 0; i < items.size(); ++i)
            {
                const float ry = py + fs * 2.2f + rowH * static_cast<float>(i);
                const bool sel = static_cast<int>(i) == g_moreSel;
                if (sel)
                    dl->AddRectFilled(ImVec2(px + fs * 0.5f, ry), ImVec2(px + pw - fs * 0.5f, ry + rowH - 3.0f), kTeal, fs * 0.3f);
                dl->AddText(font, fs * 0.95f, ImVec2(px + fs * 0.9f, ry + (rowH - fs * 0.95f) * 0.5f - 1.0f), sel ? kInk : kText, items[i].label.c_str());
            }
            ui::prompts::draw(dl, px + fs * 0.8f, py + ph - fs * 0.5f - hs * 0.75f, px + pw - fs * 0.8f, hs, hints, kDim, 1);
        }

        void drawPage()
        {
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            ImFont *font = ImGui::GetFont();
            const Metrics mt = metrics();
            const float fs = mt.fs, pad = mt.pad, w = mt.w, h = mt.h;
            const bool single = mt.single;
            namespace tm = ui::touchmenu;
            const bool touch = tm::touchMode();
            const ui::theme::Metrics &tmx = ui::theme::metrics();
            if (!single || !current())
                g_detail = false;
            const bool detail = single && g_detail;
            const float x0 = tmx.x0 + (tmx.x1 - tmx.x0 - w) * 0.5f, y0 = std::max(tmx.y0 + (tmx.y1 - tmx.y0 - h) * 0.5f, vp->Pos.y + tm::topInset());
            const float headH = touch ? std::max(std::round(fs * 3.0f), std::round(tm::targetSize() + 8.0f)) : std::round(fs * 3.0f);
            const float chH = std::max(fs * 1.5f, touch ? std::round(tm::targetSize() * 0.8f) : 0.0f); // chips: a touch target tall
            const float filtH = detail ? 0.0f : chH + fs * 0.9f;
            const float gridW = mt.gridW;
            // a finger or the mouse (ui/menu_touch.h; a hidden run takes only synthetic touches): a click is a tap - let go where
            // it went down - so a drag over a card or a switch never presses it
            const tm::Pointer ptr = tm::pointer();
            tm::feed(g_gesture, ptr);
            const bool click = g_gesture.tapped();
            const ImVec2 mp = click ? ImVec2(g_gesture.downX(), g_gesture.downY()) : ImVec2(ptr.x, ptr.y);
            const float wheel = ptr.wheel;
            const bool dragFromGrid = single || g_gesture.downX() < x0 + mt.gridW; // which part a drag scrolls
            auto hit = [&](float ax, float ay, float bx, float by) { return mp.x >= ax && mp.x < bx && mp.y >= ay && mp.y < by; };
            {
                tm::Rect backR, closeR;
                tm::headerRects(x0, y0, x0 + w, headH - 3.0f, detail, backR, closeR);
                if (click && closeR.contains(mp.x, mp.y))
                {
                    setOpen(false);
                    return;
                }
                if (click && detail && backR.contains(mp.x, mp.y))
                {
                    g_detail = false;
                    g_detailOff = 0.0f;
                    return;
                }
            }
            g_picBudget = 2;

            // ---- the footer's chips and texts are measured first: its height is what the body gives up ----
            struct Act
            {
                std::string label, key;
                bool *fired;
            };
            bool edt = false, tog = false, pdn = false, pup = false, rel = false, opn = false, ins = false, ptx = false, alw = false, rst = false, kys = false, whl = false;
            std::vector<Act> acts;
            bool canAllowNow = false;
            {
                const Disc::ModReport *cr = currentMod();
                const bool canAllow = cr && cr->hasScripts;
                canAllowNow = canAllow;
                const std::string allowLabel = canAllow && cr->scriptAccess ? "Revoke script access" : "Allow script access";
                const size_t waiting = inboxItems().size();
                const std::string installLabel = waiting ? "Install all (" + std::to_string(waiting) + " waiting)" : "Install";
                if (!single || detail)
                {
                    acts.push_back({"On / off", "Enter", &tog});
                    acts.push_back({newUi() ? "Load earlier" : "Priority -", "[", &pdn});
                    acts.push_back({newUi() ? "Load later" : "Priority +", "]", &pup});
                    acts.push_back({"Edit info", "E", &edt});
                }
                if (!detail)
                {
                    acts.push_back({"Reload", "R", &rel});
                    acts.push_back({"Open folder", "O", &opn});
                    acts.push_back({installLabel, "I", &ins});
                }
                if (g_restart)
                    acts.push_back({"Restart now", "X", &rst});
                if (!touch && !detail)
                    acts.push_back({"Type a path", "P", &ptx});
                if (canAllow && (!single || detail))
                    acts.push_back({allowLabel, "A", &alw});
                if (cr && modkeymap::keymapOn() && (!single || detail))
                    acts.push_back({"Keys", "K", &kys});
                if (cr && cr->wholeImg && (!single || detail))
                    acts.push_back({cr->wholeImgOn ? "Leave whole archive out" : "Use whole archive", "W", &whl});
            }
            std::vector<std::string> actLabels;
            for (const Act &a : acts)
                actLabels.push_back(ui::prompts::chipLabel(ui::prompts::device(), a.key, a.label));
            std::vector<ChipBox> actBoxes;
            const float actPad = fs * 0.45f, actGap = fs * 0.35f, actSize = fs * 0.8f;
            const float actH = flowChips(font, actSize, actPad, chH, actGap, x0 + pad, x0 + w - pad, actLabels, actBoxes);
            std::string msg;
            ImU32 msgCol = kText;
            const bool running = installsRunning();
            if (!running)
            {
                const std::vector<std::string> msgs = recentMessages();
                // [sa] on a phone / tablet there is no window to drop on: mods come from the app's launcher (docs/MODS.md)
                const std::vector<InboxEntry> waiting = inboxItems();
                // [sa] phones: files that already failed are not offered to "Install all" again
                const bool onlyFailed = !waiting.empty() && std::all_of(waiting.begin(), waiting.end(), [](const InboxEntry &e) { return e.gaveUp; });
                if (onlyFailed && msgs.empty())
                    msg = waiting[0].why + (waiting.size() > 1 ? " (+" + std::to_string(waiting.size() - 1) + ")" : std::string());
                else if (!waiting.empty() && msgs.empty())
                {
                    msg = "Waiting in the inbox: ";
                    for (size_t i = 0; i < waiting.size() && i < 3; ++i)
                        msg += (i ? ", " : "") + waiting[i].name;
                    if (waiting.size() > 3)
                        msg += " +" + std::to_string(waiting.size() - 3);
                    msg += ui::prompts::device() == ui::prompts::Device::Keyboard ? ".  Press I to install all." : ui::prompts::device() == ui::prompts::Device::Touch ? ".  Use Install all." : ".  R3, Install all.";
                }
                else if (!msgs.empty())
                    msg = msgs.back();
                else if (touch)
#if defined(__ANDROID__) || defined(SA_IOS)
                    msg = "Copy mods into the app's mods folder (Files app, or share them to the game), then tap Install. Switches apply now, handling, weapon and ped data too; other data files at the next start.";
#else // a desktop with a touch screen has no Files app and no share sheet
                    msg = "Put a mod (.zip .7z .rar, or an Install Creator .exe) in the mods folder (Open folder), then tap Install. Switches apply now, handling, weapon and ped data too; other data files at the next start.";
#endif
                else if (ui::prompts::device() != ui::prompts::Device::Keyboard)
                    msg = "Put a mod (.zip .7z .rar) in the mods folder (R3 lists \"Open the mods folder\"), then choose Install all. Switches apply now, handling, weapon and ped data too; other data files at the next start.";
                else
                    msg = "Put a mod (.zip .7z .rar, or an Install Creator .exe) in the mods folder (O opens it), then press I. You can also drop it on the window.";
                if (g_restart)
                    msg += "   [restart for data files]";
                if (g_restart && msgs.empty() && waiting.empty())
                    msg = "Restart to apply (" + std::to_string(std::max(1, restartChanges())) + " change" + (restartChanges() > 1 ? "s" : "") + "): " +
                          (ui::prompts::device() == ui::prompts::Device::Keyboard ? "press X, or close the game and start it again." : touch ? "tap Restart now, or close the game and start it again." : "R3, Restart now, or close the game and start it again.");
                if (g_restart || !waiting.empty())
                    msgCol = kAmber;
            }
            const float msgW = w - pad * 2.0f;
            const float msgH = running ? fs * 1.4f : std::min(wrapH(font, fs * 0.82f, msgW, msg), fs * 0.82f * 1.25f * 3.0f);
            // [sa] the key hints follow the device (ui/prompts_menus.h): none for a finger, Cross / A and Start on a pad
            const std::vector<ui::prompts::Item> hintItems = touch ? std::vector<ui::prompts::Item>()
                                                                   : ui::prompts::items(ui::prompts::modBayHints(single, detail, canAllowNow));
            const float hintSz = fs * 0.68f;
            const float hintH = hintItems.empty() ? 0.0f : ui::prompts::linesHeight(std::min(2, ui::prompts::lineCount(hintItems, hintSz, msgW)), hintSz);
            const float footH = std::round(fs * 0.4f + actH + fs * 0.3f + msgH + (hintH > 0.0f ? fs * 0.2f + hintH : 0.0f) + fs * 0.4f);
            const float bodyY = y0 + headH + filtH, bodyH = h - headH - filtH - footH;

            ui::theme::panel(dl, x0, y0, x0 + w, y0 + h, headH);
            // ---- header ----
            {
                int on = 0;
                for (const Card &c : g_cards)
                    on += c.enabled;
                tm::Rect backR, closeR; // the close button (a finger has no Esc)
                tm::headerButtons(x0, y0, x0 + w, headH - 3.0f, detail, kTeal, backR, closeR, false); // R3 is "more actions" here
                const float hx = detail ? backR.x1 + fs * 0.5f : x0 + pad;
                if (detail)
                {
                    const Card *c = current();
                    const std::string name = c ? c->name : std::string("Mod");
                    const float nfs = ui::theme::snap(fs * 1.15f), right = tm::headerTextRight(closeR) - fs * 0.4f;
                    if (font->CalcTextSizeA(nfs, 1e9f, 0.0f, name.c_str()).x <= right - hx)
                    {
                        ui::theme::text(dl, nfs, hx, y0 + fs * 0.35f, right, kTeal, name);
                        ui::theme::text(dl, fs * 0.85f, hx, y0 + fs * 1.75f, right, kDim, "Mod details");
                    }
                    else // a long name takes both header lines
                        ui::theme::wrapped(dl, fs, hx, y0 + fs * 0.25f, right, y0 + headH - fs * 0.2f, kTeal, name);
                }
                else
                {
                    ui::theme::bold(dl, ui::theme::snap(fs * 1.3f), hx, y0 + fs * 0.35f, kTeal, "MOD BAY");
                    char sub[200];
                    if (single)
                        std::snprintf(sub, sizeof sub, "%d mods, %d on, %d conflicts", static_cast<int>(g_cards.size()), on, static_cast<int>(g_conflicts.size()));
                    else
                        std::snprintf(sub, sizeof sub, "%d mods, %d on, %d conflicts, %d shown", static_cast<int>(g_cards.size()), on, static_cast<int>(g_conflicts.size()),
                                      static_cast<int>(g_view.size()));
                    float rightLimit = tm::headerTextRight(closeR) - fs * 0.4f;
                    if (!single)
                    {
                        if (Disc *m = mods::current())
                        {
                            const std::string root = sa_util::u8(m->root());
                            const ImVec2 rs = font->CalcTextSizeA(fs * 0.75f, 1e9f, 0.0f, root.c_str());
                            const float rw = std::min(rs.x, w * 0.5f);
                            const float rr = tm::headerTextRight(closeR) - fs * 0.4f;
                            dl->PushClipRect(ImVec2(rr - rw, y0 + fs * 1.6f), ImVec2(rr, y0 + headH), true);
                            dl->AddText(font, fs * 0.75f, ImVec2(rr - rs.x, y0 + fs * 1.85f), kDim, root.c_str());
                            dl->PopClipRect();
                            rightLimit = rr - rw - fs * 0.4f;
                        }
                    }
                    ui::theme::text(dl, fs * 0.9f, hx, y0 + fs * 1.75f, std::max(hx + fs * 4.0f, rightLimit), kText, sub);
                }
            }
            // ---- filter chips (a strip a finger drags sideways) + search ----
            if (!detail)
            {
                const float cy = y0 + headH + fs * 0.45f;
                const float chipSize = fs * 0.82f;
                const float sw = fs * (single ? 7.0f : 11.0f), sx = x0 + w - pad - sw;
                const float stripX0 = x0 + pad, stripX1 = sx - fs * 0.5f;
                struct Ch
                {
                    std::string label;
                    bool active, planned;
                    int target;
                };
                std::vector<Ch> chs;
                chs.push_back({"All " + std::to_string(g_cards.size()), g_cat < 0, false, -1});
                if (newUi())
                {
                    // [sa] the launcher's categories (core/mods/mod_meta.h), only the ones some mod belongs to; a mod with files of two kinds counts in both
                    for (const view::Chip &vc : view::chips(g_cards))
                        if (vc.cat >= 0)
                            chs.push_back({vc.label, g_cat == vc.cat, false, vc.cat});
                    // [sa] each mod is in ONE category (its main kind); this optional chip lets a category also match mods that only touch it
                    chs.push_back({std::string("also touches: ") + (view::touches() ? "on" : "off"), view::touches(), false, -2});
                }
                else
                {
                    int counts[kCategoryCount] = {};
                    for (const Card &c : g_cards)
                        ++counts[static_cast<int>(c.category)];
                    for (int k = 0; k < kCategoryCount; ++k)
                        chs.push_back({std::string(categoryName(static_cast<Category>(k))) + (categoryPlanned(static_cast<Category>(k)) ? "*" : "") + " " + std::to_string(counts[k]),
                                       g_cat == k, categoryPlanned(static_cast<Category>(k)), k});
                }
                float content = 0.0f, activeX0 = 0.0f, activeX1 = 0.0f;
                for (const Ch &c : chs)
                {
                    const float cw = font->CalcTextSizeA(chipSize, 1e9f, 0.0f, c.label.c_str()).x + fs * 1.0f;
                    if (c.active)
                        activeX0 = content, activeX1 = content + cw;
                    content += cw + fs * 0.35f;
                }
                const float viewW = stripX1 - stripX0;
                ui::list::dragX(g_gesture, tm::Rect{stripX0, cy - fs * 0.2f, stripX1, cy + chH + fs * 0.2f}, content, viewW, g_chipOff);
                if (g_chipFollow) // a key or the pad changed the category: bring its chip into view
                {
                    g_chipFollow = false;
                    if (activeX0 < g_chipOff)
                        g_chipOff = activeX0;
                    else if (activeX1 > g_chipOff + viewW)
                        g_chipOff = activeX1 - viewW;
                }
                g_chipOff = std::clamp(g_chipOff, 0.0f, std::max(0.0f, content - viewW));
                float cx = stripX0 - g_chipOff;
                dl->PushClipRect(ImVec2(stripX0, cy - 2.0f), ImVec2(stripX1, cy + chH + 2.0f), true);
                for (const Ch &c : chs)
                {
                    const ImVec2 ts = font->CalcTextSizeA(chipSize, 1e9f, 0.0f, c.label.c_str());
                    const float cw = ts.x + fs * 1.0f;
                    if (click && hit(cx, cy, cx + cw, cy + chH) && hit(stripX0, cy, stripX1, cy + chH))
                    {
                        if (c.target == -2)
                            toggleTouches();
                        else
                        {
                            g_cat = c.target;
                            g_gridOff = 0.0f;
                            rebuildView();
                        }
                    }
                    dl->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + cw, cy + chH), c.active ? accentA(0.22f) : ui::theme::palette().control, chH * 0.5f);
                    if (c.active)
                        dl->AddRect(ImVec2(cx, cy), ImVec2(cx + cw, cy + chH), kTeal, chH * 0.5f, 0, 1.5f);
                    dl->AddText(font, chipSize, ImVec2(cx + fs * 0.5f, cy + chH * 0.5f - ts.y * 0.5f), c.active ? kTeal : c.planned ? rgba(170, 140, 230) : kDim, c.label.c_str());
                    cx += cw + fs * 0.35f;
                }
                dl->PopClipRect();
                // search box
                if (hit(sx, cy, sx + sw, cy + chH) && click)
                    g_searching = true;
                dl->AddRectFilled(ImVec2(sx, cy), ImVec2(sx + sw, cy + chH), ui::theme::palette().control, chH * 0.3f);
                if (g_searching)
                    dl->AddRect(ImVec2(sx, cy), ImVec2(sx + sw, cy + chH), kTeal, chH * 0.3f, 0, 1.5f);
                const std::string st = g_searching ? g_search + "_" : g_search.empty() ? "/ search" : g_search;
                dl->PushClipRect(ImVec2(sx + fs * 0.4f, cy), ImVec2(sx + sw - fs * 0.4f, cy + chH), true);
                dl->AddText(font, chipSize, ImVec2(sx + fs * 0.5f, cy + chH * 0.5f - font->CalcTextSizeA(chipSize, 1e9f, 0.0f, "Ag").y * 0.5f), g_search.empty() && !g_searching ? kDim : kText, st.c_str());
                dl->PopClipRect();
            }

            const float gap = mt.gap, cardW = mt.cardW, picH = mt.picH;
            float cardH = mt.cardH;
            const int cols = mt.cols;
            const int n = static_cast<int>(g_view.size());
            const tm::Rect gridRect{x0, bodyY + gap * 0.5f, x0 + gridW, bodyY + bodyH};
            const float gx = x0 + pad, gy = bodyY + gap * 0.5f;
            static ui::list::Layout gridLayout;

            if (!detail)
            {
                // ---- the mods: a list of rows (one pane) or a grid of cards (two panes), scrolled by pixels (ui/list_scroll.h) ----
                std::vector<float> rowHs; // one pane: each row's own height
                const float lh = fs * 1.25f;
                const float picW1 = std::round(fs * 5.6f), picH1 = std::round(picW1 * 0.62f);
                const float zoneW = std::max(fs * 3.0f, touch ? tm::targetSize() * 1.3f : 0.0f);
                const float padv = fs * 0.55f;
                if (single)
                {
                    gridLayout.clear();
                    const float tw = cardW - picW1 - fs * 0.7f - zoneW - fs * 0.5f - padv;
                    for (int i = 0; i < n; ++i)
                    {
                        if (g_view[static_cast<size_t>(i)] < 0) // a group row: a name line and its second line
                        {
                            const std::string &name = g_packs[static_cast<size_t>(g_entries[static_cast<size_t>(i)].pack)].name;
                            const float nameMore = wrapH(font, fs, packNameWidth(fs, cardW, zoneW), name) - wrapH(font, fs, cardW, "A");
                            const float rh = std::max(padv * 2.0f + fs * 2.4f + nameMore, touch ? std::round(tm::targetSize() * 1.5f) : 0.0f);
                            rowHs.push_back(rh);
                            gridLayout.add(rh + gap);
                            continue;
                        }
                        const Card &c = g_cards[static_cast<size_t>(g_view[static_cast<size_t>(i)])];
                        const float nameH = wrapH(font, fs, tw, cardName(c));
                        const std::string l2 = rowLine2(c);
                        const float l2H = wrapH(font, fs * 0.8f, tw, l2);
                        const BadgeBox bb = badgeBox(font, fs * 0.74f, tw, c.badgeText);
                        float rh = padv * 2.0f + nameH + fs * 0.15f + l2H + fs * 0.3f + bb.h;
                        if (newUi())
                        {
                            if (!oneLine(c.description).empty())
                                rh += fs * 0.78f * 1.2f + fs * 0.2f;
                            if (const std::vector<Tag> tg = rowTags(c); !tg.empty())
                                rh += fs * 0.25f + tagsFlow(nullptr, font, fs * 0.66f, 0.0f, 0.0f, tw, tg);
                        }
                        rh = std::max({rh, picH1 + padv * 2.0f, touch ? std::round(tm::targetSize() * 1.5f) : 0.0f});
                        rowHs.push_back(rh);
                        gridLayout.add(rh + gap);
                    }
                }
                else
                {
                    // names are shown whole: every card is as tall as the longest name needs
                    float most = 0.0f;
                    for (int i = 0; i < n; ++i)
                    {
                        const int v = g_view[static_cast<size_t>(i)];
                        const std::string &name = v < 0 ? g_packs[static_cast<size_t>(g_entries[static_cast<size_t>(i)].pack)].name : g_names[static_cast<size_t>(v)];
                        const float lw = cardW - fs * (v < 0 ? 2.0f : 1.0f);
                        most = std::max(most, wrapH(font, fs * 0.92f, lw, name) - wrapH(font, fs * 0.92f, lw, "A"));
                    }
                    cardH += most;
                    gridLayout.uniform((n + cols - 1) / cols, cardH + gap);
                }
                ui::list::ListView gridView(gridRect, gridLayout, g_gridOff);
                const int selRow = single ? g_sel : g_sel / cols;
                if (g_follow && n)
                    gridView.ensureVisible(selRow);
                gridView.clamp();
                if (gridView.wheel(-wheel * 1.5f, single ? fs * 4.0f : cardH + gap, ptr.x, ptr.y))
                    g_follow = false;
                if (dragFromGrid && gridView.drag(g_gesture, tm::Rect{x0, bodyY, x0 + gridW, bodyY + bodyH}))
                    g_follow = false;
                dl->PushClipRect(ImVec2(x0, bodyY), ImVec2(x0 + gridW, bodyY + bodyH), true);
                if (n == 0)
                {
                    drawWrap(dl, font, fs, gx, gy + fs * 0.5f, gridW - pad * 2.0f, kText, g_cards.empty() ? "No mods yet." : "No mod matches the filter.");
                    if (g_cards.empty())
                    {
                        // [sa] the empty state is the install guide (docs/MODS_QUICKSTART.md)
                        const std::string folder = inboxPath().empty() ? std::string("the mods folder") : sa_util::u8(sa_util::pathOf(inboxPath()).parent_path());
                        const std::string steps[] = {"1. Get the mod as a .zip, .7z or .rar. Leave it packed.",
                                                     "2. Put it in the mods folder:  " + folder + (touch ? std::string() : "   (O opens it)"),
                                                     touch ? "3. The game shows \"Found 1 new mod\". Tap Install." : "3. The game shows \"Found 1 new mod\". Press I.",
                                                     "4. If it says restart needed, restart the game."};
                        float sy = gy + fs * 2.2f;
                        for (const std::string &step : steps)
                            sy += drawWrap(dl, font, fs * 0.85f, gx, sy, gridW - pad * 2.0f, kDim, step) + fs * 0.3f;
                    }
                }
                int firstRow = 0, lastRow = -1;
                gridView.visible(firstRow, lastRow);
                firstRow = std::max(firstRow, 0);
                if (single)
                {
                    for (int i = firstRow; i <= lastRow && i < n; ++i)
                    {
                        if (g_view[static_cast<size_t>(i)] < 0)
                        {
                            const group::Entry &ge = g_entries[static_cast<size_t>(i)];
                            const float rh = rowHs[static_cast<size_t>(i)];
                            const float ax = gx, ay = gridView.itemTop(i), bx = ax + cardW, by = ay + rh;
                            if (click && hit(ax, ay, bx, by) && gridRect.contains(mp.x, mp.y))
                            {
                                select(i);
                                if (mp.x > bx - zoneW)
                                    flipPack();
                                else
                                    openSelected();
                            }
                            drawPackCell(dl, font, fs, ax, ay, bx, by, i == g_sel, false, g_packs[static_cast<size_t>(ge.pack)], ge, zoneW);
                            continue;
                        }
                        const Card &c = g_cards[static_cast<size_t>(g_view[static_cast<size_t>(i)])];
                        const float rh = rowHs[static_cast<size_t>(i)];
                        const float ax = gx, ay = gridView.itemTop(i), bx = ax + cardW, by = ay + rh;
                        const bool sel = i == g_sel;
                        const float round = fs * 0.4f;
                        if (click && hit(ax, ay, bx, by) && gridRect.contains(mp.x, mp.y))
                        {
                            select(i);
                            if (mp.x > bx - zoneW)
                                toggleSelected();
                            else
                            {
                                g_detail = true; // one tap on a row opens its page
                                g_detailOff = 0.0f;
                            }
                        }
                        cardFrame(dl, ax, ay, bx, by, sel, round);
                        const float px0 = ax + padv, py0 = ay + padv;
                        dl->PushClipRect(ImVec2(px0, py0), ImVec2(px0 + picW1, py0 + picH1), true);
                        drawPicture(dl, ImVec2(px0, py0), ImVec2(px0 + picW1, py0 + picH1), c, fs, c.enabled ? 1.0f : 0.5f);
                        if (!c.enabled)
                            dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + picW1, py0 + picH1), rgba(14, 10, 18, 0.5f));
                        dl->PopClipRect();
                        const float textX = ax + padv + picW1 + fs * 0.7f, tw = bx - zoneW - fs * 0.5f - textX;
                        float ty = ay + padv;
                        const float nameH = drawWrap(dl, font, fs, textX, ty, tw, c.enabled ? kText : kDim, cardName(c));
                        ty += nameH + fs * 0.15f;
                        const std::string l2 = rowLine2(c);
                        ty += drawWrap(dl, font, fs * 0.8f, textX, ty, tw, kDim, l2) + fs * 0.3f;
                        if (newUi())
                        {
                            const std::string d1 = fitText(font, fs * 0.78f, tw, oneLine(c.description));
                            if (!d1.empty())
                            {
                                dl->AddText(font, fs * 0.78f, ImVec2(textX, ty - fs * 0.1f), c.enabled ? ui::theme::palette().text : kDim, d1.c_str());
                                ty += fs * 0.78f * 1.2f + fs * 0.2f - fs * 0.1f;
                            }
                        }
                        const BadgeBox bb = badgeBox(font, fs * 0.74f, tw, c.badgeText);
                        drawBadge(dl, font, fs * 0.74f, textX, ty, bb, c.badgeText, badgeColor(c.badge));
                        if (newUi())
                            if (const std::vector<Tag> tg = rowTags(c); !tg.empty())
                                tagsFlow(dl, font, fs * 0.66f, textX, ty + bb.h + fs * 0.25f, tw, tg);
                        drawStripe(dl, ax, ay, by, round, c);
                        // the switch, centred in its touch zone
                        const float pw = fs * 2.2f, ph = fs * 1.1f, pcx = bx - zoneW * 0.5f, pcy = ay + rh * 0.5f;
                        const ImVec2 p0(pcx - pw * 0.5f, pcy - ph * 0.5f);
                        dl->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), c.enabled ? kTeal : ui::theme::palette().control, ph * 0.5f);
                        dl->AddCircleFilled(ImVec2(c.enabled ? p0.x + pw - ph * 0.5f : p0.x + ph * 0.5f, p0.y + ph * 0.5f), ph * 0.38f, c.enabled ? kInk : ui::theme::palette().dim);
                    }
                }
                else
                {
                    for (int i = firstRow * cols; i < n && i < (lastRow + 1) * cols; ++i)
                    {
                        if (g_view[static_cast<size_t>(i)] < 0)
                        {
                            const group::Entry &ge = g_entries[static_cast<size_t>(i)];
                            const int r = i / cols, k = i % cols;
                            const float ax = gx + k * (cardW + gap), ay = gridView.itemTop(r), bx = ax + cardW, by = ay + cardH;
                            if (hit(ax, ay, bx, by) && click && gridRect.contains(mp.x, mp.y))
                            {
                                select(i);
                                const float sw = std::max(fs * 2.8f, touch ? tm::targetSize() * 1.3f : 0.0f);
                                const float sh = std::max(fs * 1.9f, touch ? tm::targetSize() : 0.0f);
                                if (mp.x > bx - sw && mp.y > by - sh)
                                    flipPack();
                                else
                                    openSelected();
                            }
                            drawPackCell(dl, font, fs, ax, ay, bx, by, i == g_sel, true, g_packs[static_cast<size_t>(ge.pack)], ge, 0.0f);
                            continue;
                        }
                        const Card &c = g_cards[static_cast<size_t>(g_view[static_cast<size_t>(i)])];
                        const int r = i / cols, k = i % cols;
                        const float ax = gx + k * (cardW + gap), ay = gridView.itemTop(r), bx = ax + cardW, by = ay + cardH;
                        const bool sel = i == g_sel;
                        const float alpha = c.enabled ? 1.0f : 0.5f;
                        const float round = fs * 0.4f;
                        if (hit(ax, ay, bx, by) && click && gridRect.contains(mp.x, mp.y))
                        {
                            select(i);
                            // the switch's corner, at least a touch target
                            const float sw = std::max(fs * 2.8f, touch ? tm::targetSize() * 1.3f : 0.0f);
                            const float sh = std::max(fs * 1.9f, touch ? tm::targetSize() : 0.0f);
                            if (mp.x > bx - sw && mp.y > by - sh)
                                toggleSelected();
                        }
                        cardFrame(dl, ax, ay, bx, by, sel, round);
                        dl->PushClipRect(ImVec2(ax, ay), ImVec2(bx, ay + picH), true);
                        drawPicture(dl, ImVec2(ax, ay), ImVec2(bx, ay + picH), c, fs, alpha);
                        dl->PopClipRect();
                        if (!c.enabled)
                            dl->AddRectFilled(ImVec2(ax, ay), ImVec2(bx, ay + picH), rgba(14, 10, 18, 0.5f), round, ImDrawFlags_RoundCornersTop);
                        // badge on the picture (wraps inside its pill when the card is narrow)
                        {
                            const BadgeBox bb = badgeBox(font, fs * 0.68f, cardW - fs * 0.8f, c.badgeText);
                            drawBadge(dl, font, fs * 0.68f, ax + fs * 0.4f, ay + picH - bb.h - fs * 0.35f, bb, c.badgeText, badgeColor(c.badge));
                        }
                        char pr[16];
                        std::snprintf(pr, sizeof pr, "p%d", c.priority);
                        dl->AddText(font, fs * 0.7f, ImVec2(ax + fs * 0.45f, ay + fs * 0.3f), rgba(226, 232, 238, 0.85f), pr);
                        // name, second line
                        dl->PushClipRect(ImVec2(ax + fs * 0.4f, ay + picH), ImVec2(bx - fs * 0.4f, by), true);
                        // the name whole; the lines under it are shortened with "..." (the page on the right has the whole text)
                        const float lw = cardW - fs * 1.0f;
                        const float more = drawWrap(dl, font, fs * 0.92f, ax + fs * 0.5f, ay + picH + fs * 0.35f, lw, c.enabled ? kText : kDim, cardName(c)) -
                                           wrapH(font, fs * 0.92f, lw, "A");
                        const float y2 = ay + picH + fs * 1.55f + more;
                        if (newUi())
                        {
                            dl->AddText(font, fs * 0.72f, ImVec2(ax + fs * 0.5f, y2), kDim, fitText(font, fs * 0.72f, lw, rowLine2(c)).c_str());
                            const std::string d1 = fitText(font, fs * 0.72f, lw, oneLine(c.description));
                            if (!d1.empty())
                                dl->AddText(font, fs * 0.72f, ImVec2(ax + fs * 0.5f, y2 + fs), c.enabled ? ui::theme::palette().text : kDim, d1.c_str());
                        }
                        else
                        {
                            std::string line2 = c.author.empty() ? c.subtitle : c.author + (c.version.empty() ? "" : "  v" + c.version);
                            dl->AddText(font, fs * 0.72f, ImVec2(ax + fs * 0.5f, y2), kDim, line2.c_str());
                        }
                        dl->PopClipRect();
                        if (newUi())
                        {
                            // status marks on the picture's top right edge (conflict, restart, missing requirement) and the state colour down the left
                            float tyy = ay + fs * 0.3f;
                            for (const Tag &tg : rowTags(c))
                            {
                                const BadgeBox tb = badgeBox(font, fs * 0.62f, cardW * 0.6f, tg.text);
                                drawBadge(dl, font, fs * 0.62f, bx - fs * 0.4f - tb.w, tyy, tb, tg.text, tg.color);
                                tyy += tb.h + fs * 0.2f;
                            }
                            drawStripe(dl, ax, ay, by, round, c);
                        }
                        // switch
                        const float pw = fs * 1.9f, ph = fs * 0.95f;
                        const ImVec2 p0(bx - pw - fs * 0.5f, by - ph - fs * 0.5f);
                        dl->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), c.enabled ? kTeal : ui::theme::palette().control, ph * 0.5f);
                        dl->AddCircleFilled(ImVec2(c.enabled ? p0.x + pw - ph * 0.5f : p0.x + ph * 0.5f, p0.y + ph * 0.5f), ph * 0.38f, c.enabled ? kInk : ui::theme::palette().dim);
                        if (!c.pack.empty())
                            dl->AddText(font, fs * 0.66f, ImVec2(ax + fs * 0.5f, by - fs * 1.2f), ui::theme::palette().faint, "pack");
                    }
                }
                dl->PopClipRect();
                {
                    float tf, ts, tt;
                    gridView.thumb(tf, ts, tt);
                    ui::theme::scrollbar(dl, x0 + gridW - 3.0f, gridRect.y0, gridRect.y1, tf, ts, tt);
                }
                if (!single)
                    dl->AddLine(ImVec2(x0 + gridW, bodyY + gap), ImVec2(x0 + gridW, bodyY + bodyH - gap), kLine);
            }

            // ---- details: the right pane of two panes, or the page of one mod ----
            if (!single || detail)
            {
                const float rx0 = single ? x0 + pad : x0 + gridW + pad, rw = single ? w - pad * 2.0f : w - gridW - pad * 2.0f;
                if (const group::Pack *gp = currentPack())
                    drawPackDetail(dl, font, fs, rx0, bodyY + gap * 0.5f, rw, bodyY + bodyH - gap * 0.3f, *gp, *currentEntry());
                else if (const Card *c = current(); const Disc::ModReport *m = currentMod())
                {
                    float y = bodyY + gap * 0.5f;
                    // fixed top block: the picture, name, author, kind, status
                    const float picW = std::round(std::min(fs * 8.0f, rw * 0.34f)), pH = std::round(picW * 0.58f);
                    dl->PushClipRect(ImVec2(rx0, y), ImVec2(rx0 + picW, y + pH), true);
                    drawPicture(dl, ImVec2(rx0, y), ImVec2(rx0 + picW, y + pH), *c, fs, c->enabled ? 1.0f : 0.5f);
                    dl->PopClipRect();
                    dl->AddRect(ImVec2(rx0, y), ImVec2(rx0 + picW, y + pH), kLine, fs * 0.2f);
                    const float tx = rx0 + picW + fs * 0.7f, tw = rw - picW - fs * 0.7f;
                    float ty = y;
                    {
                        const float lh = fs * 1.1f * 1.25f;
                        dl->PushClipRect(ImVec2(tx, ty), ImVec2(tx + tw + 2.0f, ty + lh * 3.0f), true);
                        ty += std::min(drawWrap(dl, font, fs * 1.1f, tx, ty, tw, kText, c->name), lh * 3.0f);
                        dl->PopClipRect();
                    }
                    std::string by = c->author.empty() ? "" : "by " + c->author;
                    if (!c->version.empty())
                        by += (by.empty() ? "" : "  ") + std::string("v") + c->version;
                    ty += drawWrap(dl, font, fs * 0.82f, tx, ty + fs * 0.1f, tw, kDim, by) + fs * 0.1f;
                    ty += drawWrap(dl, font, fs * 0.82f, tx, ty + fs * 0.1f, tw, kDim, c->subtitle) + fs * 0.25f;
                    const BadgeBox bb = badgeBox(font, fs * 0.74f, tw, c->badgeText);
                    drawBadge(dl, font, fs * 0.74f, tx, ty, bb, c->badgeText, badgeColor(c->badge));
                    y = std::max(y + pH, ty + bb.h) + fs * 0.5f;
                    // the tabs (chips, a new line when they do not fit)
                    const char *tabs[6] = {"What it does", "Replaces", "Files", "Conflicts", "Why", "Read me"};
                    {
                        std::vector<std::string> tl;
                        for (const char *t : tabs)
                            tl.push_back(t);
                        std::vector<ChipBox> tb;
                        const float tabH = std::max(fs * 1.5f, touch ? std::round(tm::targetSize() * 0.8f) : 0.0f);
                        const float th = flowChips(font, fs * 0.85f, fs * 0.55f, tabH, fs * 0.25f, rx0, rx0 + rw, tl, tb);
                        for (int t = 0; t < 6; ++t)
                        {
                            const ChipBox &b = tb[static_cast<size_t>(t)];
                            const float ax = b.x, ay = y + b.y;
                            if (click && hit(ax, ay, ax + b.w, ay + b.h))
                            {
                                g_tab = t;
                                g_detailOff = 0.0f;
                            }
                            if (g_tab == t)
                            {
                                dl->AddRectFilled(ImVec2(ax, ay), ImVec2(ax + b.w, ay + b.h), accentA(0.18f), fs * 0.3f);
                                dl->AddRectFilled(ImVec2(ax, ay + b.h - 3.0f), ImVec2(ax + b.w, ay + b.h), kTeal);
                            }
                            const ImVec2 ts2 = font->CalcTextSizeA(fs * 0.85f, 1e9f, 0.0f, tabs[t]);
                            dl->AddText(font, fs * 0.85f, ImVec2(ax + fs * 0.55f, ay + b.h * 0.5f - ts2.y * 0.5f), g_tab == t ? kTeal : kDim, tabs[t]);
                        }
                        y += th + fs * 0.4f;
                    }
                    static DetailCache dcache;
                    buildDetailCache(dcache, font, fs, rw - fs * 0.3f, single, *c, *m);
                    const float areaBottom = bodyY + bodyH - gap * 0.3f;
                    const tm::Rect lineRect{rx0, y, rx0 + rw, std::max(y + fs * 3.0f, areaBottom)};
                    ui::list::ListView lineView(lineRect, dcache.layout, g_detailOff);
                    lineView.clamp();
                    lineView.wheel(-wheel * 3.0f, std::round(fs * 1.2f), ptr.x, ptr.y);
                    if (single || !dragFromGrid)
                        lineView.drag(g_gesture, tm::Rect{single ? x0 : rx0, y, x0 + w, bodyY + bodyH});
                    const float tagW = fs * (single ? 5.6f : 6.2f);
                    dl->PushClipRect(ImVec2(rx0, lineRect.y0), ImVec2(rx0 + rw, lineRect.y1), true);
                    int l0 = 0, l1 = -1;
                    lineView.visible(l0, l1);
                    l0 = std::max(l0, 0);
                    const int off = dcache.hasInfo ? 1 : 0;
                    for (int it = l0; it <= l1 && it < dcache.layout.size(); ++it)
                    {
                        const float ly = lineView.itemTop(it);
                        if (it < off)
                        {
                            // the facts, the description, what it changes: whole, wrapped
                            float iy = ly;
                            for (const InfoBlock &ib : infoBlocks(fs, *c, *m))
                                iy += drawWrap(dl, font, ib.size, rx0, iy, rw - fs * 0.3f, ib.color, ib.text) + ib.gap;
                            continue;
                        }
                        const Line &l = dcache.lines[static_cast<size_t>(it - off)];
                        if (!l.sub)
                        {
                            if (!l.tag.empty())
                                dl->AddText(font, fs * 0.68f, ImVec2(rx0, ly + fs * 0.12f), l.color, l.tag.c_str());
                            const float textX = rx0 + (l.tag.empty() ? 0.0f : tagW);
                            float textW = rw - (l.tag.empty() ? 0.0f : tagW) - fs * 0.3f;
                            bool below = false;
                            if (!l.right.empty())
                            {
                                const ImVec2 rs = font->CalcTextSizeA(fs * 0.7f, 1e9f, 0.0f, l.right.c_str());
                                if (single || rs.x > textW * 0.4f)
                                    below = true;
                                else
                                {
                                    dl->AddText(font, fs * 0.7f, ImVec2(rx0 + rw - fs * 0.3f - rs.x, ly + fs * 0.08f), kDim, l.right.c_str());
                                    textW -= rs.x + fs * 0.5f;
                                }
                            }
                            const float th2 = drawWrap(dl, font, fs * 0.84f, textX, ly, std::max(fs * 4.0f, textW), kText, l.text);
                            if (below)
                                drawWrap(dl, font, fs * 0.72f, textX, ly + th2, textW, kDim, l.right);
                        }
                        else
                            drawWrap(dl, font, fs * 0.74f, rx0 + tagW, ly + fs * 0.03f, rw - tagW, l.color, l.text);
                    }
                    dl->PopClipRect();
                    {
                        float tf, ts, tt;
                        lineView.thumb(tf, ts, tt);
                        ui::theme::scrollbar(dl, x0 + w - 3.0f, lineRect.y0, lineRect.y1, tf, ts, tt);
                    }
                }
            }

            g_gesture.discardScroll(); // a drag that began outside both lists scrolls nothing

            // ---- footer: action chips, progress / message ----
            const float fy = y0 + h - footH;
            dl->AddLine(ImVec2(x0 + pad, fy), ImVec2(x0 + w - pad, fy), kLine);
            {
                const float cy0 = fy + fs * 0.4f;
                for (size_t i = 0; i < acts.size(); ++i)
                {
                    const ChipBox &b = actBoxes[i];
                    const float ax = b.x, ay = cy0 + b.y;
                    const bool over = hit(ax, ay, ax + b.w, ay + b.h);
                    if (over && click)
                        *acts[i].fired = true;
                    dl->AddRectFilled(ImVec2(ax, ay), ImVec2(ax + b.w, ay + b.h), over ? ui::theme::hex(0x3A2F42) : ui::theme::palette().control, b.h * 0.3f);
                    dl->PushClipRect(ImVec2(ax, ay), ImVec2(ax + b.w, ay + b.h), true);
                    dl->AddText(font, actSize, ImVec2(ax + actPad, ay + b.h * 0.5f - font->CalcTextSizeA(actSize, 1e9f, 0.0f, "Ag").y * 0.5f), kText, actLabels[i].c_str());
                    dl->PopClipRect();
                }
                if (rst && !platform::relaunchSelf())
                    pushMessage(touch ? "Close the game and open it again." : "Can't restart from here. Close the game and start it again.");
                if (edt)
                    startEdit();
                if (ptx)
                    g_prompting = true, g_promptText.clear(), g_promptOne = false;
                if (alw)
                    toggleAllow();
                if (kys)
                    openKeys();
                if (whl)
                    toggleWholeImg();
                if (tog)
                    toggleSelected();
                if (pdn)
                    moveSelected(-1);
                if (pup)
                    moveSelected(+1);
                if (rel)
                    doReload();
                if (opn)
                    openFolder();
                if (ins)
                    installAll();
            }
            {
                Progress &pg = progress();
                const float ly = fy + fs * 0.4f + actH + fs * 0.3f;
                if (running)
                {
                    std::string phase, cur, src;
                    pg.get(phase, cur, src);
                    const uint64_t tot = pg.total.load(), dn = pg.done.load();
                    const float frac = tot ? std::min(1.0f, static_cast<float>(dn) / static_cast<float>(tot)) : 0.0f;
                    const float bw = std::min(fs * 12.0f, msgW * 0.4f);
                    dl->AddRectFilled(ImVec2(x0 + pad, ly + fs * 0.2f), ImVec2(x0 + pad + bw, ly + fs * 0.9f), ui::theme::palette().control, fs * 0.35f);
                    dl->AddRectFilled(ImVec2(x0 + pad, ly + fs * 0.2f), ImVec2(x0 + pad + bw * frac, ly + fs * 0.9f), kTeal, fs * 0.35f);
                    char pc[160];
                    std::snprintf(pc, sizeof pc, "%s %s: %d files%s", phase.c_str(), src.c_str(), pg.files.load(), pg.skipped.load() ? " (some skipped)" : "");
                    dl->PushClipRect(ImVec2(x0 + pad + bw + fs * 0.6f, ly), ImVec2(x0 + w - pad, ly + fs * 1.4f), true);
                    dl->AddText(font, fs * 0.8f, ImVec2(x0 + pad + bw + fs * 0.6f, ly + fs * 0.1f), kText, pc);
                    dl->PopClipRect();
                }
                else
                {
                    dl->PushClipRect(ImVec2(x0 + pad, ly), ImVec2(x0 + w - pad, ly + msgH + 1.0f), true);
                    drawWrap(dl, font, fs * 0.82f, x0 + pad, ly, msgW, msgCol, msg);
                    dl->PopClipRect();
                }
                if (hintH > 0.0f)
                    ui::prompts::draw(dl, x0 + pad, ly + msgH + fs * 0.2f + hintSz * 0.75f, x0 + pad + msgW, hintSz, hintItems, kDim, 2);
            }

            // ---- install prompt ----
            if (g_prompting)
            {
                const float pw = std::min(w * (single ? 0.94f : 0.8f), fs * 50.0f);
                const bool padKeys = padTyping();
                const std::string help1 = padKeys ? "Path of a .zip, .7z, .rar, a folder or a model / texture / .lua file."
                                                  : "Path of a .zip, .7z, .rar, a folder or a model / texture / .lua file. Ctrl/Cmd+V pastes.";
                const std::string help2 = padKeys ? (g_promptOne ? "Installs as ONE pack (the pack toggle splits it into parts)." : "Installs the parts it finds (the pack toggle keeps one pack together).")
                                                  : g_promptOne ? "Enter install as ONE pack (Tab: split into parts)   Esc cancel" : "Enter install   Tab: keep a pack together   Esc cancel";
                const float h1 = wrapH(font, fs * 0.78f, pw - pad * 2.0f, help1), h2 = wrapH(font, fs * 0.74f, pw - pad * 2.0f, help2);
                const float ph = fs * 2.2f + h1 + fs * 2.0f + h2 + fs * 0.8f;
                const float px = x0 + (w - pw) * 0.5f, py = y0 + (h - ph) * 0.5f;
                modalPanel(dl, font, fs, x0, y0, w, h, px, py, pw, ph, pad, "Install a mod");
                drawWrap(dl, font, fs * 0.78f, px + pad, py + fs * 1.9f, pw - pad * 2.0f, kDim, help1);
                const float iy = py + fs * 2.2f + h1;
                dl->AddRectFilled(ImVec2(px + pad, iy), ImVec2(px + pw - pad, iy + fs * 1.6f), ui::theme::palette().panel, fs * 0.3f);
                const ImVec2 ts = font->CalcTextSizeA(fs * 0.9f, 1e9f, 0.0f, (g_promptText + "_").c_str());
                dl->PushClipRect(ImVec2(px + pad, iy), ImVec2(px + pw - pad, iy + fs * 1.6f), true);
                dl->AddText(font, fs * 0.9f, ImVec2(px + pad + fs * 0.4f - std::max(0.0f, ts.x - (pw - 2 * pad - fs * 1.0f)), iy + fs * 0.3f), kText, (g_promptText + "_").c_str());
                dl->PopClipRect();
                drawWrap(dl, font, fs * 0.74f, px + pad, iy + fs * 2.0f, pw - pad * 2.0f, kDim, help2);
                if (click && !hit(px, py, px + pw, py + ph)) // [exit] a tap outside the box cancels (no Esc on a tablet)
                    g_prompting = false;
            }
            if (padTyping() && (g_prompting || g_searching))
                ui::padtype::draw(g_typer, dl, font, fs, x0 + pad, y0 + h - pad * 0.5f, w - pad * 2.0f, g_prompting);
            if (g_more)
                drawMore(dl, font, fs, x0, y0, w, h);
        }
    }

    bool isOpen() { return g_open; }
    bool available()
    {
        return sa_env::defaultOn("SA_MODMGR");
    }
    void openModsFolder() { openFolder(); }
    void openInstallPrompt()
    {
        setOpen(true);
        if (g_open)
            installAll();
    }
    void setOpen(bool open)
    {
        if (g_disabledByEnv)
            return;
        if (open && ui::settingsMenuOpen())
        {
            ui::closeSettingsMenu();
            g_pendingOpen = true;
            return;
        }
        if (open && !g_open)
        {
            refresh();
            g_searching = g_prompting = g_more = false;
            g_gesture.reset();
            g_follow = true;
            g_detail = false;
            g_chipOff = 0.0f;
        }
        g_open = open;
        if (!open)
            g_closeWait = 12;
    }
    bool blocksInput() { return !g_disabledByEnv && (g_open || g_closeWait > 0); }

    void draw()
    {
        static const bool off = sa_env::off("SA_MODMGR");
        g_disabledByEnv = off;
        if (off)
            return;
        results::tick();
        pumpDrops();
        if (g_pendingOpen && !ui::settingsMenuOpen())
        {
            g_pendingOpen = false;
            setOpen(true);
        }
        if (!g_open)
        {
            if (g_closeWait > 0)
                --g_closeWait;
            return;
        }
        if (ui::pagesCovered())
            return;
        initColors();
        g_keys.maskPad = (g_prompting || g_searching || ui::textform::formOpen()) && padTyping();
        g_keys.begin();
        g_pad.begin();
        if (Disc *m = mods::current(); m && (m->generation() != g_gen || results::revision() != g_resultsRev))
        {
            if (const Card *c = current())
                g_lastSelected = c->folder;
            refresh();
        }
        if (ui::textform::formOpen()) // the text form over the page has the keys
        {
            drawPage();
            return;
        }
        const ImGuiIO &io = ImGui::GetIO();
        const bool shift = g_keys.now[platform::KEY_LEFT_SHIFT] || g_keys.now[platform::KEY_RIGHT_SHIFT];
        const bool ctrl = io.KeyCtrl || io.KeySuper || g_keys.now[platform::KEY_LEFT_CONTROL] || g_keys.now[platform::KEY_RIGHT_CONTROL];
        const int n = static_cast<int>(g_view.size());
        const bool padType = padTyping();
        ui::padtype::Out po; // [sa] the pad's letter picker (search / path); none on a keyboard or a finger
        if (padType && (g_prompting || g_searching))
            po = g_typer.update(g_pad);
        if (g_prompting)
        {
            if (po.add && g_promptText.size() < 400)
                g_promptText += po.add;
            if (po.back && !g_promptText.empty())
                g_promptText.pop_back();
            if (po.toggle)
                g_promptOne = !g_promptOne;
            for (int k = 0; k < 400; ++k)
                if (const char c = keyChar(k, shift); c && g_keys.repeat(k) && !ctrl && g_promptText.size() < 400)
                    g_promptText += c;
            if (ctrl && g_keys.edge(platform::KEY_V))
                if (const char *clip = ImGui::GetClipboardText())
                    for (const char *p = clip; *p && g_promptText.size() < 400; ++p)
                        if (*p != '\n' && *p != '\r')
                            g_promptText += *p;
            if (g_keys.repeat(platform::KEY_BACKSPACE) && !g_promptText.empty())
                g_promptText.pop_back();
            if (g_keys.edge(platform::KEY_TAB))
                g_promptOne = !g_promptOne;
            if (g_keys.edge(platform::KEY_ESCAPE) || (!padType && ui::overlay::keys().close()) || po.cancel) // [exit] Esc, Start, a tap outside the box cancel; on a pad Start is "done", Select cancels
                g_prompting = false;
            if (g_keys.edge(platform::KEY_ENTER) || g_keys.edge(platform::KEY_KP_ENTER) || po.done)
            {
                std::string path = g_promptText;
                while (!path.empty() && std::isspace(static_cast<unsigned char>(path.back())))
                    path.pop_back();
                if (path.size() >= 2 && path.front() == '\'' && path.back() == '\'')
                    path = path.substr(1, path.size() - 2);
                if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
                    path = path.substr(1, path.size() - 2);
                if (!path.empty() && path[0] == '~')
                    if (const char *home = sa_env::rawValue("HOME"))
                        path = std::string(home) + path.substr(1);
                g_prompting = false;
                if (!path.empty())
                    queueDrop(path, g_promptOne, std::string());
            }
        }
        else if (g_searching)
        {
            bool changed = false;
            if (po.add && g_search.size() < 40)
                g_search += po.add, changed = true;
            if (po.back && !g_search.empty())
                g_search.pop_back(), changed = true;
            if (po.done || po.cancel)
                g_searching = false;
            for (int k = 0; k < 400; ++k)
                if (const char c = keyChar(k, false); c && c != '/' && g_keys.repeat(k) && g_search.size() < 40)
                {
                    g_search += c;
                    changed = true;
                }
            if (g_keys.repeat(platform::KEY_BACKSPACE))
            {
                if (g_search.empty())
                    g_searching = false;
                else
                    g_search.pop_back(), changed = true;
            }
            if (g_keys.edge(platform::KEY_ENTER) || g_keys.edge(platform::KEY_ESCAPE) || g_keys.edge(platform::KEY_UP) || g_keys.edge(platform::KEY_DOWN))
                g_searching = false;
            if (changed)
            {
                g_gridOff = 0.0f;
                rebuildView();
            }
        }
        else if (g_more)
        {
            // [sa] the pad's "more actions" list: D-pad / Cross / Circle (the pad's buttons arrive as keys through g_keys)
            const std::vector<MoreItem> its = moreItems();
            const int cnt = static_cast<int>(its.size());
            if (g_keys.repeat(platform::KEY_DOWN) && cnt)
                g_moreSel = g_moreSel + 1 >= cnt ? 0 : g_moreSel + 1;
            if (g_keys.repeat(platform::KEY_UP) && cnt)
                g_moreSel = g_moreSel <= 0 ? cnt - 1 : g_moreSel - 1;
            if (g_keys.edge(platform::KEY_ENTER) && cnt)
            {
                g_more = false;
                runMore(its[std::clamp(g_moreSel, 0, cnt - 1)].id);
            }
            else if (g_keys.edge(platform::KEY_ESCAPE) || g_keys.edge(platform::KEY_BACKSPACE) || g_pad.edge(platform::GAMEPAD_START) || g_pad.edge(platform::GAMEPAD_RIGHT_STICK))
                g_more = false;
        }
        else
        {
            const Metrics km = metrics();
            if (g_pad.edge(platform::GAMEPAD_RIGHT_STICK)) // [sa] R3: the actions the pad has no letter for
                g_more = true, g_moreSel = 0;
            const int c = km.cols;
            const float lineStep = std::round(km.fs * 1.2f) * 2.0f;
            if (km.single && g_detail)
            {
                // one mod's page: Up / Down scroll it, Left goes back to the list
                if (g_keys.repeat(platform::KEY_DOWN))
                    g_detailOff += lineStep;
                if (g_keys.repeat(platform::KEY_UP))
                    g_detailOff = std::max(0.0f, g_detailOff - lineStep);
                if (g_keys.edge(platform::KEY_LEFT))
                    g_detail = false, g_detailOff = 0.0f;
            }
            else if (km.single)
            {
                // one pane's list: Up / Down move, Right opens the mod's page
                if (g_keys.repeat(platform::KEY_DOWN) && n)
                    select(g_sel + 1 >= n ? 0 : g_sel + 1);
                if (g_keys.repeat(platform::KEY_UP) && n)
                    select(g_sel <= 0 ? n - 1 : g_sel - 1);
                if (g_keys.edge(platform::KEY_RIGHT) && n)
                {
                    if (currentPack())
                        openSelected(+1); // a group row has no page: Right opens it, Left closes it
                    else
                        g_detail = true, g_detailOff = 0.0f;
                }
                if (g_keys.edge(platform::KEY_LEFT) && currentPack())
                    openSelected(-1);
            }
            else
            {
                if (g_keys.repeat(platform::KEY_RIGHT) && n)
                    select(g_sel + 1 >= n ? 0 : g_sel + 1);
                if (g_keys.repeat(platform::KEY_LEFT) && n)
                    select(g_sel <= 0 ? n - 1 : g_sel - 1);
                if (g_keys.repeat(platform::KEY_DOWN) && n && !shift)
                    select(g_sel + c < n ? g_sel + c : g_sel);
                if (g_keys.repeat(platform::KEY_UP) && n && !shift)
                    select(g_sel - c >= 0 ? g_sel - c : g_sel);
            }
            if (g_keys.edge(platform::KEY_HOME))
                select(0);
            if (g_keys.edge(platform::KEY_END))
                select(n - 1);
            if (g_keys.edge(platform::KEY_ENTER) || g_keys.edge(platform::KEY_KP_ENTER))
            {
                if (currentPack())
                    openSelected(); // a group row: Enter opens / closes it (Space flips every part)
                else
                    toggleSelected();
            }
            else if (g_keys.edge(platform::KEY_SPACE))
            {
                if (currentPack())
                    flipPack();
                else
                    toggleSelected();
            }
            if (g_keys.repeat(platform::KEY_RIGHT_BRACKET))
                moveSelected(+1);
            if (g_keys.repeat(platform::KEY_LEFT_BRACKET))
                moveSelected(-1);
            if (g_keys.edge(platform::KEY_TAB))
            {
                g_tab = (g_tab + 1) % 6;
                g_detailOff = 0.0f;
            }
            for (int t = 0; t < 6; ++t)
                if (g_keys.edge(platform::KEY_ONE + t))
                {
                    g_tab = t;
                    g_detailOff = 0.0f;
                }
            if (g_keys.repeat(platform::KEY_PAGE_DOWN))
                g_detailOff += 6.0f * std::round(metrics().fs * 1.2f);
            if (g_keys.repeat(platform::KEY_PAGE_UP))
                g_detailOff = std::max(0.0f, g_detailOff - 6.0f * std::round(metrics().fs * 1.2f));
            if (g_keys.edge(platform::KEY_T))
                cycleCategory(shift ? -1 : 1);
            if (g_keys.edge(platform::KEY_G) && newUi())
                toggleTouches();
            { // [sa] the details scroll on every input: wheel / drag (the page), PgUp / PgDn, Shift+Up / Down, the right stick, L2 / R2
                const float step = std::round(metrics().fs * 1.2f);
                if (shift && g_keys.repeat(platform::KEY_DOWN))
                    g_detailOff += step * 2.0f;
                if (shift && g_keys.repeat(platform::KEY_UP))
                    g_detailOff = std::max(0.0f, g_detailOff - step * 2.0f);
                if (platform::gamepadConnected())
                {
                    const float ry = platform::gamepadAxis(platform::AXIS_RIGHT_Y);
                    if (std::fabs(ry) > 0.3f)
                        g_detailOff = std::max(0.0f, g_detailOff + ry * step * 0.7f);
                    g_detailOff = std::max(0.0f, g_detailOff + (platform::gamepadAxis(platform::AXIS_RIGHT_TRIGGER) - platform::gamepadAxis(platform::AXIS_LEFT_TRIGGER)) * step * 0.7f);
                }
            }
            if (g_keys.edge(platform::KEY_SLASH))
                g_searching = true, g_search.clear(), rebuildView();
            if (g_keys.edge(platform::KEY_E))
                startEdit();
            if (g_keys.edge(platform::KEY_R))
                doReload();
            if (g_keys.edge(platform::KEY_O))
                openFolder();
            if (g_keys.edge(platform::KEY_I))
                installAll();
            if (g_keys.edge(platform::KEY_P))
                g_prompting = true, g_promptText.clear(), g_promptOne = false;
            if (g_keys.edge(platform::KEY_A))
                toggleAllow();
            if (g_keys.edge(platform::KEY_K))
                openKeys();
            if (g_keys.edge(platform::KEY_W))
                toggleWholeImg();
            if (g_keys.edge(platform::KEY_X) && g_restart)
            {
                if (!platform::relaunchSelf())
                    pushMessage(ui::touchmenu::touchMode() ? "Close the game and open it again." : "Can't restart from here. Close the game and start it again.");
            }
            if (ui::overlay::keys().start) // [exit] Start: out of the whole page
                setOpen(false);
            else if (g_keys.edge(platform::KEY_ESCAPE) || g_keys.edge(platform::KEY_BACKSPACE) || ui::overlay::keys().back || ui::overlay::keys().esc)
            {
                if (g_detail)
                    g_detail = false, g_detailOff = 0.0f; // the mod's page first, then the list
                else if (!g_search.empty() || g_cat >= 0)
                {
                    g_search.clear();
                    g_cat = -1;
                    rebuildView();
                }
                else
                    setOpen(false);
            }
        }
        if (g_open)
            drawPage();
    }
}
