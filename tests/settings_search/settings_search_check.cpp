// The settings menu's search (src/ui/settings_search.cpp and its words): no Dear ImGui, no registry, no game.
//   settings_search_check                 the rules, on made-up rows
//   settings_search_check rows NAME FILE  what players type, on a game's own rows: one row a line, tabs between key, label, help, the choices
//                                         (0x1F between them), the path (the same) and "rare" (1: Advanced or Support)
//   settings_search_check find FILE TEXT  the first ten results, to look at
// tools/settings_search_check.py builds and runs it.
#include "ui/settings_search.h"
#include "ui/settings_search_view.h"
#include "ui/overlay_exit.h"
#include "util/str.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

using namespace ui::search;

namespace
{
    int g_checks = 0, g_failed = 0;
    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        if (!ok)
            ++g_failed, std::printf("FAIL %s\n", what.c_str());
    }

    std::string foundKeys(const Index &index, const std::string &text, size_t most)
    {
        std::string out;
        for (const Hit &h : index.find(text, most))
            out += (out.empty() ? "" : " ") + index.rows()[h.row].key;
        return out;
    }
    std::string bestKey(const Index &index, const std::string &text) { return foundKeys(index, text, 1); }
    bool finds(const Index &index, const std::string &text, const std::string &key, size_t most = 40)
    {
        return (" " + foundKeys(index, text, most) + " ").find(" " + key + " ") != std::string::npos;
    }

    void checkRules()
    {
        check(openFromKeyboard(true, false, true, false, false), "Tab enters the inline search field");
        check(openFromKeyboard(true, false, false, false, true), "keyboard Up from the first row enters search");
        check(!openFromKeyboard(true, false, true, true, false), "Shift+Tab stays with settings help");
        check(!openFromKeyboard(true, false, false, false, false), "other row navigation and pad Up stay in settings");
        check(!openFromKeyboard(false, false, true, false, true), "legacy search keeps its original shortcuts");
        check(!openFromKeyboard(true, true, true, false, true), "help or exit blocks opening search");
        ui::overlay::ButtonEdge backspace;
        check(backspace.read(true), "Backspace is an edge on first press");
        check(!backspace.read(true), "a consumed Backspace does not repeat after returning to search");
        check(!backspace.read(false) && backspace.read(true), "Backspace works again after release");
        check(exitAction(true, false, false) == Exit::Back && exitAction(false, true, false) == Exit::Back,
              "back and escape return to settings");
        check(exitAction(false, false, true) == Exit::Close && exitAction(false, false, false) == Exit::None,
              "close exits settings and no input leaves search open");
        const ReturnRoute fromSearch = returnRoute(4, 2, 4, true);
        const ReturnRoute fromPage = returnRoute(4, 2, 4, false);
        const ReturnRoute moved = returnRoute(3, 2, 4, true);
        check(fromSearch.search && fromSearch.level == 2, "return to the original page and search results");
        check(!fromPage.search && fromPage.level == 4 && !moved.search && moved.level == 3, "return to the current page after ordinary navigation");
        check(foldText("Größe  (HUD): ÉTÉ") == "grosse hud ete", "fold: accents, signs, blanks: " + foldText("Größe  (HUD): ÉTÉ"));
        check(foldText("İstanbul ışık Ağır") == "istanbul isik agir", "fold: Turkish");
        check(foldText("Łódź e\xCC\x81 V-sync 4:3 game's") == "lodz e v sync 4 3 games", "fold: Polish, a combining accent, signs");
        check(foldText("\xC3") == "" && foldText("a\xFFz") == "a z", "fold: broken UTF-8");

        Index x;
        check(x.find("anything").empty(), "nothing in an empty list");
        std::vector<Row> rows;
        const auto row = [&](const char *key, const char *label, const char *help, std::vector<std::string> path, std::vector<std::string> choices = {}, bool rare = false) {
            Row r;
            r.key = key, r.label = label, r.help = help, r.path = std::move(path), r.choices = std::move(choices), r.rare = rare;
            rows.push_back(r);
        };
        row("t.help", "Alpha", "Says something about traffic lights.", {"Pictures", "One"});
        row("t.page", "Beta", "", {"Traffic", "One"});
        row("game.traffic_density", "Population", "", {"Game", "World"}); // "traffic" is an everyday word for this key
        row("t.word", "Heavy traffic jam", "", {"Game", "World"});
        row("t.exact", "Traffic", "", {"Game", "World"}, {}, true);
        row("t.choice", "Mode", "", {"Game", "World"}, {"Off", "Quiet zebra"});
        row("t.size", "Menu size", "How big the menus are.", {"General", "Interface"});
        row("t.full", "Fullscreen", "", {"Display", "Window"});
        row("t.rate", "Frame rate", "", {"Display", "Window"});
        row("t.rare", "Menu size of the rest", "", {"General", "Advanced"}, {}, true);
        row("touch.edit", "Move and resize buttons", "", {"Customize screen"});
        row("t.size", "Menu size", "", {"Customize screen"});
        x.build(rows, [](const std::string &t) { return t == "Menu size" ? std::string("Menügröße") : t == "Traffic" ? std::string("Verkehr") : t; });

        check(foundKeys(x, "traffic", 5) == "t.exact game.traffic_density t.word t.page t.help", "the order: whole label, whole everyday word, word, page, help: " + foundKeys(x, "traffic", 5));
        check(bestKey(x, "TRAFFIC") == "t.exact", "capitals");
        check(bestKey(x, "menugro") == "t.size" && bestKey(x, "menü grösse") == "t.size", "the player's language, without accents, two words for one");
        check(bestKey(x, "menu size") == "t.size", "the English words in another language");
        check(bestKey(x, "verkehr") == "t.exact", "a translated label");
        check(foundKeys(x, "menu size", 9).find("t.size", 1) == std::string::npos, "a setting in two places is one result");
        check(bestKey(x, "size menu") == "t.size" && bestKey(x, "si me") == "t.size", "any order, beginnings of words");
        check(bestKey(x, "full screen") == "t.full" && bestKey(x, "framerate") == "t.rate", "one word or two");
        check(bestKey(x, "zebra") == "t.choice", "a choice");
        check(finds(x, "trafic", "t.exact", 2) && bestKey(x, "fulscreen") == "t.full" && bestKey(x, "mneu size") == "t.size", "small typing errors");
        check(bestKey(x, "how do i change the menu size") == "t.size", "a sentence");
        check(bestKey(x, "Edit layout") == "touch.edit" && finds(x, "touch layout", "touch.edit"), "an old name, an old place");
        check(bestKey(x, "beta qqqq") == "t.page", "a word nobody knows does not hide the rest");
        check(x.find("qqqq").empty() && x.find("").empty() && x.find(" ,. ").empty(), "nothing found");
        check(x.find("e", 3).size() <= 3, "the limit");
        check(bestKey(x, "menu size " + std::string(3000, 'a')) == "t.size", "a very long word");
        for (size_t k = 0; k < kWordsCount; ++k)
            check(kWords[k].words[0] && kWords[k].keys[0], "an empty line in the words");
    }

    // What a player types -> one of these is among the first three. A game without any of them passes the line over.
    const char kPlayers[] =
        R"(move buttons: touch.edit game.edit_layout
buttons: touch.edit game.edit_layout
button size: touch.scale touch.edit
edit layout: touch.edit game.edit_layout
how do i edit on screen button positions: touch.edit
load layout: touch.layout
hud parts: display.radar display.hud_weapon bully.hud_radar
display advanced: display.radar display.hud_weapon display.fps_counter_size
layout: touch.layout controls.keymap
touch layout: touch.edit touch.layout touch.reset
hud: display.hud display.hud_show display.radar
minimap: display.radar
map position: display.radar
radar: display.radar
fps: display.fps_counter display.frame_cap display.fps bully.frame_rate
stats: display.fps_counter display.fps_counter_style
fps counter: display.fps_counter
frame rate: display.frame_cap display.fps bully.frame_rate
lag: profile.level presets.fast graphics.look display.scale bully.resolution
slow: profile.level presets.fast graphics.look display.scale bully.resolution
blurry: display.scale bully.resolution display.render_pct
full screen: display.window bully.full_screen
fullscreen: display.window bully.full_screen
sound: audio.volume bully.volume
volume: audio.volume bully.volume
language: ui.language game.language
invert camera: pad.invert_y touch.look_invert controls.mouse_invert_y bully.mouse_upside_down
sensitivity: controls.mouse_sens mouse.sensitivity bully.mouse_speed touch.look_sens
sensitvity: controls.mouse_sens mouse.sensitivity bully.mouse_speed touch.look_sens
save: game.save_here game.saves_page save.auto save.mission save.before
sprint: controls.k_sprint controls.sprint_hold keys.cross pad.cross bully.key_run touch.sprint_toggle
vibration: pad.vibration touch.haptics
controller: controls.pad_layout pad.layout controls.pad_roles controls.pad_slot1
keyboard: controls.keymap controls.keymap_page controls.kbm_phone keys.move_up bully.key_forward
black bars: display.cutscene_bars display.aspect
stretch: display.aspect display.hud
subtitles: ui.language game.language display.hud_help
traffic: game.traffic_density enhance.traffic
multiplayer: game.multiplayer_page
scholarship: game.scholarship
santa: game.scholarship
classes: game.scholarship
online: game.multiplayer_page
game memory: game.ram_mb)";

    // What moved or got another name when the pages were put in order: key, old label, old group. Each is found by both.
    const char kMoved[] =
        R"(controls.foot_stick|Stick response on foot|Walking
controls.k_walk|Walk slowly|Walking
controls.kbm_phone|Keyboard and mouse|Touch
controls.walk_mode|Walk key|Walking
display.hud|HUD|Window
display.hud|HUD position|HUD
display.hud_bars|Health bars position|HUD parts
display.hud_clock|Clock position|HUD parts
display.hud_corner_edges|Corners at the picture's edges|HUD
display.hud_counter|Counter position|HUD
display.hud_help|Tutorial text position|HUD parts
display.hud_help|Tutorial text position|HUD
display.hud_layout|HUD layout|HUD
display.hud_mission|Mission text position|HUD
display.hud_money|Money position|HUD parts
display.hud_money|Money position|HUD
display.hud_prompts|Prompts position|HUD
display.hud_reset|Reset HUD layout|HUD parts
display.hud_reset|Reset HUD layout|HUD
display.hud_show|Show HUD|HUD
display.hud_stats|Stats box position|HUD parts
display.hud_timer|Timer position|HUD
display.hud_wanted|Wanted level position|HUD parts
display.hud_weapon|Weapon position|HUD parts
display.hud_weapon|Weapon position|HUD
display.radar|Minimap position|HUD parts
display.radar|Minimap position|HUD
display.fps_counter|Show FPS counter|Window
display.fps_counter_size|FPS counter size|Frame rate
display.fps_counter_style|FPS counter text|Frame rate
enhance.driveby_rate|Drive-by fire rate|Combat
enhance.swimming|Swimming|Gameplay
env.VCS_EVEN_RUN|Run as fast diagonally|Overrides
env.VCS_SAVE_SHOTS|Pictures of your saves|Overrides
keys.cam_down|Camera down|Camera keys
keys.cam_left|Camera left|Camera keys
keys.cam_right|Camera right|Camera keys
keys.cam_up|Camera up (right stick)|Camera keys
keys.dpad_down|D-pad down|D-pad keys
keys.dpad_left|D-pad left|D-pad keys
keys.dpad_right|D-pad right|D-pad keys
keys.dpad_up|D-pad up|D-pad keys
pad.driving_vibration|Driving vibration (Liberty City Stories)|Vibration
pad.layout|Gamepad layout|Pad buttons
pad.vibration|Vibration|Vibration
touch.accelerator_lock|Accelerator lock|Touch
touch.double_tap_fire|Double-tap fires|Touch gestures
touch.edit|Edit layout|Touch layout
touch.hand|Layout|Touch
touch.haptics|Vibrate on press|Touch
touch.icons|Button icons|Touch layout
touch.icons_import|Import icon pack|Touch layout
touch.layout|Load layout|Touch layout
touch.look_latch|Look latch|Touch
touch.mode|On-screen controls|Touch
touch.opacity|Opacity|Touch
touch.reset|Reset layout|Touch layout
touch.scale|Size|Touch
touch.sprint_toggle|Sprint toggle|Touch
touch.stick_float|Floating stick|Touch
touch.style|Style|Touch
touch.top_opacity|Top buttons: opacity|Touch
touch.top_scale|Top buttons: size|Touch
touch.two_finger_aim|Two-finger aim|Touch gestures
touch.weapon_swipe|Weapon swipe|Touch gestures)";

    std::vector<Row> rowsFrom(const std::string &file)
    {
        std::vector<Row> rows;
        std::ifstream in(file, std::ios::binary);
        for (std::string line; std::getline(in, line);)
        {
            const std::vector<std::string> f = sa_util::split(line, '\t');
            if (f.size() < 6)
                continue;
            Row r;
            r.key = f[0], r.label = f[1], r.help = f[2], r.choices = sa_util::split(f[3], '\x1f'), r.path = sa_util::split(f[4], '\x1f'), r.rare = f[5] == "1";
            rows.push_back(std::move(r));
        }
        return rows;
    }

    void players(const std::string &name, const std::string &file)
    {
        Index x;
        x.build(rowsFrom(file));
        check(x.rows().size() > 50, name + ": rows to search");
        for (const std::string &line : sa_util::split(kPlayers, '\n'))
        {
            const size_t colon = line.find(':');
            const std::string typed = line.substr(0, colon);
            const std::vector<std::string> wanted = sa_util::split(line.substr(colon + 2), ' ');
            const auto wants = [&](const Row &r) { return std::find(wanted.begin(), wanted.end(), r.key) != wanted.end(); };
            if (std::none_of(x.rows().begin(), x.rows().end(), wants))
            {
                std::printf("  -- %s has no setting for \"%s\"\n", name.c_str(), typed.c_str());
                continue;
            }
            const std::vector<Hit> hits = x.find(typed, 3);
            check(std::any_of(hits.begin(), hits.end(), [&](const Hit &h) { return wants(x.rows()[h.row]); }), name + ": \"" + typed + "\" gives " + foundKeys(x, typed, 3));
        }
        for (const std::string &line : sa_util::split(kMoved, '\n'))
        {
            const std::vector<std::string> f = sa_util::split(line, '|');
            if (std::none_of(x.rows().begin(), x.rows().end(), [&](const Row &r) { return r.key == f[0]; }))
                continue;
            check(finds(x, f[1], f[0], 10), name + ": " + f[0] + " is not among the first ten for its old name \"" + f[1] + "\"");
            check(finds(x, f[2], f[0], 200) && finds(x, f[2] + " " + f[1], f[0], 5), name + ": " + f[0] + " is not found by its old group \"" + f[2] + "\"");
        }
        for (const Row &r : x.rows()) // every row can be reached by its own name
            check(finds(x, r.label, r.key), name + ": " + r.key + " is not found by its label \"" + r.label + "\"");
        size_t found = 0;
        for (size_t k = 0; k < kCommonCount; ++k)
            found += !x.find(kCommon[k], 1).empty();
        check(found + 1 >= kCommonCount, name + ": the searches to choose from find something");
        const auto from = std::chrono::steady_clock::now();
        for (int n = 0; n < 20; ++n)
            x.find("sensitvity of the camera on the");
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count() / 20;
        std::printf("%s: %zu rows, %.2f ms a search\n", name.c_str(), x.rows().size(), ms);
        check(ms < 15.0, name + ": a search is too slow for every key press");
    }
}

int main(int argc, char **argv)
{
    if (argc == 4 && std::string(argv[1]) == "find")
    {
        Index x;
        x.build(rowsFrom(argv[2]));
        for (const Hit &h : x.find(argv[3], 10))
            std::printf("%5d %-28s %s\n", h.score, x.rows()[h.row].key.c_str(), x.rows()[h.row].label.c_str());
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "rows")
        players(argv[2], argv[3]);
    else
        checkRules();
    std::printf("settings search check: %d checks, %d failures\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
