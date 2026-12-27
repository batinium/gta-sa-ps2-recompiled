// See touch.h. The facade: the schema and the player's file, the controller fed by the platform and the game, its
// output to the input router. Drawing is touch_overlay.cpp.
#include "platform/touch/touch.h"
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "platform/input_router.h"
#include "platform/second_screen.h" // [sa] a menu on the second screen: its unit, no controls there
#include "platform/touch/touch_controller.h"
#include "platform/touch/touch_icons.h"
#include "platform/touch/touch_internal.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include "util/u8path.h"
#include <mutex>
#include <sstream>
#include <utility>

namespace touch
{
    namespace
    {
        // layouts/default.json, made into a string by the build (CMake: touch_layout_default.inc)
        const char kDefaultLayout[] =
#include "touch_layout_default.inc"
            ;
    }

    const std::string &defaultSchemaText()
    {
        static const std::string text(kDefaultLayout);
        return text;
    }

    namespace detail
    {
        State &state()
        {
            static State s;
            return s;
        }
    }

    namespace
    {
        using detail::State;
        State &S() { return detail::state(); }

        std::atomic<bool> g_enabled{true};
        std::atomic<uint64_t> g_presses{0};
        std::atomic<int> g_ctxForLabels{0};
        std::atomic<uint64_t> g_remapForLabels{kRemapNone};

        const char *modeName(Mode m) { return m == Mode::On ? "on" : m == Mode::Off ? "off" : "auto"; }
        Mode modeFrom(const std::string &s) { return s == "on" ? Mode::On : s == "off" ? Mode::Off : Mode::Auto; }

        std::string filePath()
        {
            State &s = S();
            std::string dir = s.dataDir;
            if (dir.empty())
                if (const char *e = sa_env::nonEmpty("SA_DATA_DIR"))
                    dir = e;
            if (dir.empty())
                return "";
            return dir + "/touch_controls.json";
        }

    }

    namespace
    {
        void loadSchema()
        {
            State &s = S();
            if (s.schemaLoaded)
                return;
            s.schemaLoaded = true;
            std::string text = defaultSchemaText();
            if (const char *path = sa_env::nonEmpty("SA_TOUCH_LAYOUT"))
            {
                std::ifstream in(path, std::ios::binary);
                std::stringstream ss;
                ss << in.rdbuf();
                if (in && !ss.str().empty())
                    text = ss.str();
                else
                    std::fprintf(stderr, "[touch] SA_TOUCH_LAYOUT=%s: cannot read it, the built-in layout is used\n", path);
            }
            std::string error;
            if (!s.schema.load(text, error))
            {
                std::fprintf(stderr, "[touch] layout: %s; the built-in layout is used\n", error.c_str());
                s.error = error;
                if (!s.schema.load(defaultSchemaText(), error))
                {
                    s.error = "built-in layout: " + error;
                    std::fprintf(stderr, "[touch] %s\n", s.error.c_str());
                }
            }
            s.settings.mode = static_cast<Mode>(s.schema.defaults.mode);
            s.settings.scale = s.schema.defaults.scale;
            s.settings.opacity = s.schema.defaults.opacity;
            s.settings.leftHanded = s.schema.defaults.leftHanded;
            s.settings.haptics = s.schema.defaults.haptics;
            s.settings.extras = s.schema.extrasOn;
            s.offsetsDirty = true;
            s.ctl.setSchema(&s.schema);
        }

        // the old file's moves (version 1): {"group": [x, y]}
        Edits readOffsets(const json::Value *v, const Schema &schema)
        {
            Edits e;
            e.fit(schema);
            if (!v || !v->isObject())
                return e;
            for (const auto &kv : v->obj)
            {
                const int g = schema.group(kv.first);
                if (g >= 0 && kv.second.isArray() && kv.second.arr.size() == 2)
                {
                    e.groups[g].dx = static_cast<float>(kv.second.arr[0].num);
                    e.groups[g].dy = static_cast<float>(kv.second.arr[1].num);
                }
            }
            return e;
        }

        // every screen class's id ("" when the layout has none)
        std::vector<std::string> classIds(const Schema &schema)
        {
            std::vector<std::string> ids;
            for (const ScreenClassSpec &c : schema.classes)
                ids.push_back(c.id);
            if (ids.empty())
                ids.push_back("");
            return ids;
        }

        void loadFile()
        {
            State &s = S();
            if (s.fileLoaded)
                return;
            s.fileLoaded = true;
            const std::string path = filePath();
            if (path.empty())
                return;
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return;
            std::stringstream ss;
            ss << in.rdbuf();
            json::Value v;
            std::string error;
            if (!json::parse(ss.str(), v, error) || !v.isObject())
            {
                std::fprintf(stderr, "[touch] %s: %s (defaults used)\n", path.c_str(), error.c_str());
                return;
            }
            // [sa] TOUCHNEON: a file of a newer game is not read (and not overwritten): the defaults are used for this run
            if (const int fv = static_cast<int>(v.number("version", 1)); fv > kFileVersion)
            {
                std::fprintf(stderr, "[touch] %s: version %d is newer than this game's (%d): not read, not overwritten\n", path.c_str(), fv,
                             kFileVersion);
                s.keepFile = true;
                return;
            }
            else if (fv < kFileVersion)
                std::fprintf(stderr, "[touch] %s: version %d, moved to %d on the next save (renamed controls keep their changes)\n",
                             path.c_str(), fv, kFileVersion);
            s.settings.mode = modeFrom(v.string("mode", modeName(s.settings.mode)));
            s.settings.scale = std::clamp(static_cast<int>(v.number("scale", s.settings.scale)), 70, 140);
            s.settings.opacity = std::clamp(static_cast<int>(v.number("opacity", s.settings.opacity)), 30, 100);
            s.settings.topScale = std::clamp(static_cast<int>(v.number("top_scale", s.settings.topScale)), 60, 140);
            s.settings.topOpacity = std::clamp(static_cast<int>(v.number("top_opacity", s.settings.topOpacity)), 20, 100);
            s.settings.leftHanded = v.string("hand", s.settings.leftHanded ? "left" : "right") == "left";
            s.settings.haptics = v.boolean("haptics", s.settings.haptics);
            s.settings.look = v.boolean("look", s.settings.look);
            s.settings.lookSens = std::clamp(static_cast<int>(v.number("look_sens", s.settings.lookSens)), 1, 20);
            s.settings.lookSmooth = std::clamp(static_cast<int>(v.number("look_smooth", s.settings.lookSmooth)), 0, 10);
            s.settings.lookInvert = v.boolean("look_invert", s.settings.lookInvert);
            s.settings.lookFling = v.boolean("look_fling", s.settings.lookFling);
            s.settings.stickFloat = v.boolean("stick_float", s.settings.stickFloat);
            const std::string style = v.string("style", "neon"); // [sa] TOUCHNEON: "classic" (version 2) is the neon style now
            s.settings.style = style == "minimal" ? 1 : style == "outline" ? 2 : 0;
            s.settings.icons = v.string("icons", s.settings.icons ? "buttons" : "actions") == "buttons" ? 1 : 0;
            s.settings.iconPack = v.string("icon_pack", s.settings.iconPack);
            if (const json::Value *x = v.find("extras")) // [stories]
                for (int e = 0; e < static_cast<int>(Extra::Count); ++e)
                    if ((s.schema.extras & ~kExtraOffers) >> e & 1u)
                    {
                        const bool on = x->boolean(extraId(static_cast<Extra>(e)), (s.settings.extras >> e & 1u) != 0);
                        s.settings.extras = (s.settings.extras & ~(1u << e)) | (on ? 1u << e : 0u);
                    }
            if (const json::Value *m = v.find("remap"); m && s.schema.extras & extraBit(Extra::Remap))
                s.settings.remap = readRemap(*m);
            if (const json::Value *o = v.find("offsets")) // version 1: one set of moves per hand, for every screen class
                for (int hand = 0; hand < 2; ++hand)
                {
                    const Edits e = readOffsets(o->find(hand ? "left" : "right"), s.schema);
                    for (const std::string &id : classIds(s.schema))
                        s.edits[hand][id] = e;
                }
            if (const json::Value *e = v.find("edits"))
                readHands(e, s.schema, s.edits);
            readSlots(v.find("custom"), s.schema, s.slots);
            s.layoutIndex = static_cast<int>(v.number("layout", 0));
            s.offsetsDirty = true;
            s.launcherPrefs = v.string("launcher_prefs");
        }

        void saveFile()
        {
            State &s = S();
            if (s.keepFile)
                return;
            const std::string path = filePath();
            if (path.empty())
                return;
            json::Value v = json::Value::makeObject();
            v.set("version", json::Value::makeNumber(kFileVersion));
            v.set("mode", json::Value::makeString(modeName(s.settings.mode)));
            v.set("scale", json::Value::makeNumber(s.settings.scale));
            v.set("opacity", json::Value::makeNumber(s.settings.opacity));
            v.set("top_scale", json::Value::makeNumber(s.settings.topScale));
            v.set("top_opacity", json::Value::makeNumber(s.settings.topOpacity));
            v.set("hand", json::Value::makeString(s.settings.leftHanded ? "left" : "right"));
            v.set("haptics", json::Value::makeBool(s.settings.haptics));
            v.set("look", json::Value::makeBool(s.settings.look));
            v.set("look_sens", json::Value::makeNumber(s.settings.lookSens));
            v.set("look_smooth", json::Value::makeNumber(s.settings.lookSmooth));
            v.set("look_invert", json::Value::makeBool(s.settings.lookInvert));
            v.set("look_fling", json::Value::makeBool(s.settings.lookFling));
            v.set("stick_float", json::Value::makeBool(s.settings.stickFloat));
            v.set("style", json::Value::makeString(s.settings.style == 1 ? "minimal" : s.settings.style == 2 ? "outline" : "neon"));
            v.set("icons", json::Value::makeString(s.settings.icons ? "buttons" : "actions"));
            v.set("icon_pack", json::Value::makeString(s.settings.iconPack));
            if (s.schema.extras) // [stories] only where the game has them: the other games' files stay as they are
            {
                json::Value x = json::Value::makeObject();
                for (int e = 0; e < static_cast<int>(Extra::Count); ++e)
                    if ((s.schema.extras & ~kExtraOffers) >> e & 1u)
                        x.set(extraId(static_cast<Extra>(e)), json::Value::makeBool((s.settings.extras >> e & 1u) != 0));
                v.set("extras", x);
                v.set("remap", writeRemap(s.settings.remap));
            }
            v.set("layout", json::Value::makeNumber(s.layoutIndex));
            v.set("edits", writeHands(s.edits, s.schema));
            v.set("custom", writeSlots(s.slots, s.schema));
            if (!s.launcherPrefs.empty())
                v.set("launcher_prefs", json::Value::makeString(s.launcherPrefs));
            const std::string tmp = path + ".tmp";
            {
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                out << json::write(v);
                if (!out)
                {
                    std::fprintf(stderr, "[touch] cannot write %s\n", tmp.c_str());
                    return;
                }
            }
            std::rename(tmp.c_str(), path.c_str());
        }

        void ensure()
        {
            loadSchema();
            loadFile();
        }

        // the screen as the platform and the game describe it (the picture, a fold), for the layout
        Screen hostScreen()
        {
            State &s = S();
            Screen sc;
            sc.w = s.host.w;
            sc.h = s.host.h;
            sc.u = s.ppiOverride > 0.0f ? s.ppiOverride / 135.0f : s.host.unit;
            sc.scale = s.settings.scale / 100.0f;
            sc.topScale = s.settings.topScale / 100.0f;
            sc.noTrainer = !s.trainerButton;
            sc.noMultiplayer = !s.multiplayerButton;
            sc.extras = s.settings.extras & s.schema.extras;
            sc.insetL = s.host.insetL;
            sc.insetT = s.host.insetT;
            sc.insetR = s.host.insetR;
            sc.insetB = s.host.insetB;
            sc.leftHanded = s.settings.leftHanded;
            sc.touch = s.host.touchPrimary; // [sa] edge margin and rounded corners (touch_layout.h)
            sc.cornerR = s.host.cornerRadius;
            static const bool oldInsets = sa_env::is1("SA_TOUCH_OLD_INSETS"); // [sa] TOUCHGAP switch back (touch_layout.h)
            sc.oldInsets = oldInsets;
            // the game's picture, letterboxed as the presenter does (at the top on an upright Android screen)
            const float aspect = s.game.pictureAspect > 0.0f ? s.game.pictureAspect : 4.0f / 3.0f;
            if (sc.w > 0.0f && sc.h > 0.0f)
            {
                const float pw = std::min(sc.w, sc.h * aspect), ph = pw / aspect;
                sc.picL = (sc.w - pw) / 2.0f;
                sc.picR = sc.picL + pw;
                sc.picT = s.host.pictureTop && sc.h > sc.w ? 0.0f : (sc.h - ph) / 2.0f;
                sc.picB = sc.picT + ph;
            }
            // a fold, opened past 30 degrees: a crease of 4 mm when flat, 10 mm half open (where the screen bends)
            const int fold = s.foldOverride >= 0 ? s.foldOverride : s.host.foldAngle > 30.0f ? (s.host.foldVertical ? 1 : 2) : 0;
            const float angle = s.foldOverride >= 0 ? s.foldOverrideAngle : s.host.foldAngle;
            sc.foldFlat = fold && angle >= 165.0f;
            if (fold)
                setFold(sc, fold == 1, (sc.foldFlat ? 4.0f : 10.0f) / 25.4f * 135.0f * sc.u);
            return sc;
        }

        // the settings to the controller (the editor's changes only when they changed here: the controller holds the
        // live ones while a control is dragged)
        void applySettings()
        {
            State &s = S();
            Options o = s.ctl.options();
            o.mode = s.modeOverride >= 0 ? static_cast<Mode>(s.modeOverride) : s.settings.mode;
            o.opacity = s.settings.opacity / 100.0f;
            o.topOpacity = s.settings.topOpacity / 100.0f;
            o.haptics = s.settings.haptics;
            static const bool oldHide = sa_env::is1("SA_TOUCH_HIDE_OLD"); // [shared] switch back: the hide button only hides what is there
            o.dotsShow = !oldHide;
            o.look = s.settings.look;
            o.touchPrimary = s.host.touchPrimary;
            o.lookDegPerCm = lookDegreesPerCm(s.settings.lookSens);
            o.lookRadPerCount = s.game.lookRadPerCount > 0.0f ? s.game.lookRadPerCount : 0.0025f;
            o.lookSmooth = 0.015f * static_cast<float>(std::clamp(s.settings.lookSmooth, 0, 10));
            o.lookInvertY = s.settings.lookInvert;
            o.lookFling = s.settings.lookFling;
            o.stickFloating = s.settings.stickFloat;
            o.extras = s.settings.extras & s.schema.extras;
            o.remap = s.schema.extras & extraBit(Extra::Remap) ? s.settings.remap : kRemapNone;
            g_remapForLabels.store(o.remap, std::memory_order_relaxed);
            s.ctl.setOptions(o);
            Screen sc = hostScreen();
            sc.modern = s.settings.icons == 0; // [sa] TOUCHICONS: the old placement comes with the old pictures
            if (sc.w <= 0.0f || sc.h <= 0.0f)
                return;
            // the screen class: a fold opened or closed, the screen turned, split screen - that class's changes
            const int cls = s.schema.classFor(sc.w, sc.h, sc.u);
            const std::string id = cls >= 0 ? s.schema.classes[cls].id : "";
            if (id != s.classId)
            {
                if (!s.classId.empty() || s.schemaLoaded)
                    std::fprintf(stderr, "[touch] screen %.0fx%.0f: layout for %s\n", sc.w, sc.h, cls >= 0 ? s.schema.classes[cls].name.c_str() : "-");
                s.classId = id;
                s.offsetsDirty = true;
            }
            if (s.offsetsDirty)
            {
                s.offsetsDirty = false;
                Edits edits = s.edits[s.settings.leftHanded ? 1 : 0][s.classId];
                // a phone's layout with both small buttons that lead to the settings switched off (saved before the editor kept the gear)
                const int gear = s.schema.topButton("settings"), trainer = s.schema.topButton("trainer");
                const auto off = [&](int i) { return i < 0 || i >= static_cast<int>(edits.tops.size()) || edits.tops[i].off; };
                if (s.host.touchPrimary && gear >= 0 && gear < static_cast<int>(edits.tops.size()) && edits.tops[gear].off && (!s.trainerButton || off(trainer)))
                    edits.tops[gear].off = false;
                s.ctl.setEdits(edits);
            }
            s.ctl.setScreen(sc);
        }

        bool g_scriptMenu = false;

        int gameContextIndex(const Schema &schema, const GameState &g)
        {
            const char *id = "on_foot";
            if (g.settingsMenu)
                id = "settings";
            else if ((g.trainer || g.inputBlocked || (g_scriptMenu && g.context != GameContext::Menu)) && schema.context("panel") >= 0)
                id = "panel"; // our own menus take a finger directly: only the top row. inputBlocked: whatever is open, named by the game or not
            else if (g.trainer || g.context == GameContext::Menu)
                id = "menu";
            else if (g.layoutContext && schema.context(g.layoutContext) >= 0)
                id = g.layoutContext;
            else if (g.layoutFallback && schema.context(g.layoutFallback) >= 0)
                id = g.layoutFallback;
            else
                switch (g.context)
                {
                case GameContext::Car: id = "car"; break;
                case GameContext::Bike: id = "bike"; break;
                case GameContext::Bicycle: id = schema.context("bicycle") >= 0 ? "bicycle" : "bike"; break;
                case GameContext::Boat: id = "boat"; break;
                case GameContext::Aircraft: id = "aircraft"; break;
                case GameContext::SmallGame: id = "game"; break;
                default: break;
                }
            const int c = schema.context(id);
            return c >= 0 ? c : 0;
        }

        void updateContext()
        {
            State &s = S();
            const int ctx = s.ctl.editing() && s.editCtx >= 0 ? s.editCtx : gameContextIndex(s.schema, s.game);
            s.ctl.setContext(ctx);
            g_ctxForLabels.store(gameContextIndex(s.schema, s.game), std::memory_order_relaxed);
            const bool playing = s.haveGame && s.game.game && s.game.context != GameContext::Menu && !s.game.settingsMenu &&
                                 !s.game.trainer && !s.game.inputBlocked;
            s.ctl.setScene(s.game.scene);
            Box weapon;
            if (const Screen &sc = s.ctl.layout().screen; s.game.weaponR > s.game.weaponL && sc.picR > sc.picL)
            {
                const float w = sc.picR - sc.picL, h = sc.picB - sc.picT;
                weapon = Box{sc.picL + s.game.weaponL * w, sc.picT + s.game.weaponT * h, sc.picL + s.game.weaponR * w, sc.picT + s.game.weaponB * h, true};
            }
            s.ctl.setWeaponBox(weapon);
            s.playing = playing;
            s.ctl.setPlaying(playing || s.host.lookWanted, s.haveGame && s.game.game);
        }
    }

    void configure(const Host &host)
    {
        ensure();
        State &s = S();
        s.host = host;
        s.ctl.setRealGamepad(host.realGamepad);
        s.ctl.setKeyboardMouse(host.keyboardMouse);
        applySettings();
        updateContext();
        s.ctl.setLatching(s.game.holdStays);
        if (s.ctl.buttonsOn())
            s.hiddenTouches = 0, s.hiddenNoted = false;
        s.ctl.setEnterWanted(s.settings.icons != 0 || !s.game.game || s.game.context != GameContext::OnFoot || s.game.vehicleNear);
        s.ctl.setWeaponWanted(s.settings.icons != 0 || !s.game.game || s.game.context != GameContext::OnFoot || s.game.weaponInHand);
        detail::layoutPanel();
        detail::prepareFont();
    }

    namespace
    {
        bool (*g_scriptFinger)(const Finger &) = nullptr, (*g_cardFinger)(const Finger &) = nullptr; // [sa] hud.button; the question card
    }
    void setScriptFinger(bool (*fn)(const Finger &)) { g_scriptFinger = fn; }
    void setCardFinger(bool (*fn)(const Finger &)) { g_cardFinger = fn; }
    void setScriptMenu(bool shown) { g_scriptMenu = shown; }

    namespace
    {
        // [shared] A finger on the game, taken by nothing. The first one says so when the setting hides the buttons; after the hide button
        // it takes three: who hid them for a picture knows how to get them back.
        void noteHiddenTouch()
        {
            State &s = S();
            if (!s.host.touchPrimary || !s.playing || s.host.realGamepad || s.host.keyboardMouse || s.hiddenNoted || !s.ctl.options().dotsShow)
                return;
            if (++s.hiddenTouches < (s.ctl.options().mode == Mode::Off ? 1 : 3))
                return;
            s.hiddenNoted = true;
            const int dots = s.schema.topButton("hide");
            s.hiddenNote = dots >= 0 && s.ctl.layout().topShown(dots, s.ctl.context()) ? HiddenNote::Dots : HiddenNote::Setting;
        }

        // the hide button brought the buttons back over the setting Off: the setting follows, or they were gone at the next start
        void keepShown()
        {
            State &s = S();
            if (!s.ctl.forced() || s.modeOverride >= 0 || s.settings.mode != Mode::Off)
                return;
            Settings on = s.settings;
            on.mode = Mode::Auto;
            setSettings(on);
            std::fprintf(stderr, "[touch] the hide button showed the controls again: On-screen controls is Auto now\n");
        }
    }

    HiddenNote takeHiddenNote() { return std::exchange(S().hiddenNote, HiddenNote::None); }

    bool handleFinger(const Finger &f)
    {
        if (!g_enabled.load(std::memory_order_relaxed))
            return false;
        ensure();
        State &s = S();
        s.ctl.setTime(sa_clock::nowSeconds());
        if (!f.synthetic)
            s.ctl.setTouchSeen();
        else
            s.syntheticFingers = true;
        if (s.ctl.editing())
        {
            detail::layoutPanel();
            if (detail::panelFinger(f))
                return true;
            if (f.phase == Phase::Down && s.panelPage != PanelPage::None)
                detail::closeSheet(); // a touch outside the sheet closes it (and picks what it lands on)
            if (f.phase == Phase::Down && !s.ctl.down(f.id, f.x, f.y))
            {
                s.ctl.selectNone(); // a touch on no control: nothing picked (and no click under the editor)
                return true;
            }
        }
        if (!s.ctl.ownsFinger(f.id) && !s.ctl.editing() && (f.phase != Phase::Down || !(s.game.settingsMenu || s.game.trainer || s.game.inputBlocked)) &&
            ((g_cardFinger && g_cardFinger(f)) || (g_scriptFinger && g_scriptFinger(f))))
            return true;
        switch (f.phase)
        {
        case Phase::Down:
        {
            if (s.ctl.editing())
                return true; // taken above
            const bool took = s.ctl.down(f.id, f.x, f.y);
            if (took)
                g_presses.fetch_add(1, std::memory_order_relaxed);
            else if (!s.ctl.buttonsOn())
                noteHiddenTouch();
            return took;
        }
        case Phase::Move:
            s.ctl.move(f.id, f.x, f.y);
            return s.ctl.ownsFinger(f.id);
        case Phase::Up:
        case Phase::Cancel:
        {
            const bool owned = s.ctl.ownsFinger(f.id);
            f.phase == Phase::Up ? s.ctl.up(f.id, f.x, f.y) : s.ctl.lost(f.id);
            keepShown();
            return owned;
        }
        }
        return false;
    }

    void cancelAll()
    {
        if (S().schemaLoaded)
            S().ctl.releaseAll();
    }

    // [sa] the buttons of the top row that are not always there
    static void topButtons()
    {
        State &s = S();
        const bool trainer = s.game.trainerMenu, multiplayer = s.game.multiplayer || s.ctl.editing();
        if (s.trainerButton == trainer && s.multiplayerButton == multiplayer)
            return;
        s.trainerButton = trainer, s.multiplayerButton = multiplayer;
        applySettings();
    }

    void setGameState(const GameState &g)
    {
        State &s = S();
        s.game = g;
        s.haveGame = true;
        ensure();
        topButtons();
        updateContext();
    }

    void frame()
    {
        ensure();
        detail::applyPendingImport();
        State &s = S();
        if (!g_enabled.load(std::memory_order_relaxed))
        {
            if (s.published)
                s.ctl.releaseAll();
            input::setVirtualPad(input::Source::Touch, input::VirtualPad{});
            s.published = false;
            return;
        }
        s.ctl.setTime(sa_clock::nowSeconds());
        input::setVirtualPad(input::Source::Touch, s.ctl.pad());
        input::setVirtualPadInjected(s.syntheticFingers);
        s.published = true;
        // the camera drag's time step (smoothing, fling)
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        s.ctl.tick(s.lastFrame > 0.0 ? static_cast<float>(now - s.lastFrame) : 0.0f);
        s.lastFrame = now;
        float dx = 0.0f, dy = 0.0f;
        if (s.ctl.takeLook(dx, dy))
        {
            input::addLook(dx, dy);
            s.lookTotalX += dx; // the counts sent, for tests (`touch` state)
            s.lookTotalY += dy;
        }
        for (TopAction a : s.ctl.takeActions())
        {
            if (a == TopAction::SettingsMenu)
                input::request(input::Request::SettingsMenu);
            else if (a == TopAction::Trainer)
                input::request(input::Request::Trainer);
            else if (a == TopAction::Multiplayer)
                input::request(input::Request::Multiplayer);
            else if (a == TopAction::QuickSave)
                input::request(input::Request::QuickSave);
            else if (a == TopAction::QuickLoad)
                input::request(input::Request::QuickLoad);
            else if (a == TopAction::FastForward)
                input::request(input::Request::FastForward);
            else if (a == TopAction::EditLayout)
                openEditor();
            else if (a == TopAction::Debug)
                input::request(input::Request::Debug);
        }
        if (const int n = s.ctl.takeBuzz(); n > 0 && s.haptic)
            s.haptic(0.35f, 12);
        detail::commitEdits();
    }

    // [sa] The layout file read again (a profile was loaded): what the file holds replaces what is in use.
    void reloadFile()
    {
        State &s = S();
        s.edits[0].clear();
        s.edits[1].clear();
        for (Slot &c : s.slots)
            c = Slot{};
        s.fileLoaded = false;
        loadFile();
    }

    void setDataDir(const std::string &dir)
    {
        State &s = S();
        s.dataDir = dir;
        s.fileLoaded = false; // read from there at the next use
    }

    void keepFile() { S().keepFile = true; }

    std::string iconPacksDir()
    {
        ensure();
        const std::string file = filePath();
        return file.empty() ? "" : file.substr(0, file.rfind('/') + 1) + "icon_packs";
    }

    std::vector<std::string> iconPacks()
    {
        std::vector<std::string> names;
        const std::string dir = iconPacksDir();
        std::error_code ec;
        if (!dir.empty())
            for (std::filesystem::directory_iterator it(sa_util::pathOf(dir), ec), end; !ec && it != end; it.increment(ec))
            {
                const std::string name = sa_util::u8(it->path().filename());
                if (it->is_directory(ec) && !name.empty() && name[0] != '.')
                    names.push_back(name);
            }
        std::sort(names.begin(), names.end());
        return names;
    }

    namespace detail
    {
        int iconVersion = 0;
    }
    void iconPacksChanged() { ++detail::iconVersion; }

    Settings settings()
    {
        ensure();
        return S().settings;
    }

    uint32_t offeredExtras()
    {
        ensure();
        return S().schema.extras;
    }

    uint32_t defaultExtras()
    {
        ensure();
        return S().schema.extrasOn;
    }

    void setSettings(const Settings &in)
    {
        ensure();
        State &s = S();
        Settings v = in;
        v.scale = std::clamp(v.scale, 70, 140);
        v.opacity = std::clamp(v.opacity, 30, 100);
        v.topScale = std::clamp(v.topScale, 60, 140);
        v.topOpacity = std::clamp(v.topOpacity, 20, 100);
        v.lookSens = std::clamp(v.lookSens, 1, 20);
        v.lookSmooth = std::clamp(v.lookSmooth, 0, 10);
        v.style = std::clamp(v.style, 0, 2);
        v.icons = std::clamp(v.icons, 0, 1);
        v.extras &= s.schema.extras;
        v.remap = cleanRemap(v.remap);
        const bool same = v.mode == s.settings.mode && v.scale == s.settings.scale && v.opacity == s.settings.opacity &&
                          v.topScale == s.settings.topScale && v.topOpacity == s.settings.topOpacity &&
                          v.leftHanded == s.settings.leftHanded && v.haptics == s.settings.haptics && v.look == s.settings.look &&
                          v.lookSens == s.settings.lookSens && v.lookSmooth == s.settings.lookSmooth &&
                          v.lookInvert == s.settings.lookInvert && v.lookFling == s.settings.lookFling && v.stickFloat == s.settings.stickFloat && v.style == s.settings.style && v.icons == s.settings.icons && v.iconPack == s.settings.iconPack && v.extras == s.settings.extras &&
                          v.remap == s.settings.remap;
        if (v.scale != s.settings.scale || v.leftHanded != s.settings.leftHanded)
            s.layoutIndex = -1;
        if (v.leftHanded != s.settings.leftHanded)
            s.offsetsDirty = true; // the other hand's moves
        s.settings = v;
        applySettings();
        if (!same)
            saveFile();
    }

    void resetLayout()
    {
        ensure();
        State &s = S();
        s.edits[s.settings.leftHanded ? 1 : 0].erase(s.classId);
        s.offsetsDirty = true;
        s.layoutIndex = -1;
        s.settings.scale = s.schema.defaults.scale;
        s.settings.opacity = s.schema.defaults.opacity;
        applySettings();
        saveFile();
    }

    void setModeOverride(int mode)
    {
        ensure();
        S().modeOverride = mode >= 0 && mode <= 2 ? mode : -1;
        applySettings();
    }

    namespace
    {
        Slot layoutInUse(); // below, with the named layouts
    }

    void setEditing(bool on)
    {
        ensure();
        State &s = S();
        if (on && s.editCtx < 0)
            s.editCtx = s.ctl.context() == s.schema.context("settings") || s.ctl.context() == s.schema.context("panel")
                            ? std::max(0, s.schema.context("on_foot"))
                            : s.ctl.context();
        s.ctl.setEditing(on);
        topButtons();
        s.panelShown = s.layoutIndex;
        s.panelFingerDown = s.barHeld = s.barDragged = false;
        s.panelPage = PanelPage::None;
        s.armed = PanelAct::None;
        s.panelStatusUntil = 0.0;
        if (on)
        {
            s.panel = EditorPanel{};
            s.history.start({layoutInUse(), s.layoutIndex});
            detail::panelStatus(s.tr("Drag a button to move it, pinch to resize it"), 5.0);
        }
        updateContext();
        detail::layoutPanel();
    }

    bool editing() { return S().ctl.editing(); }
    void openEditor() { setEditing(true); }

    bool takeEditDone()
    {
        State &s = S();
        const bool d = s.editDone;
        s.editDone = false;
        return d;
    }

    void setHapticHook(std::function<void(float, int)> hook) { S().haptic = std::move(hook); }

    bool active()
    {
        const State &s = S();
        return g_enabled.load(std::memory_order_relaxed) && s.schemaLoaded && (s.ctl.visible() || s.ctl.topRowShown());
    }

    bool controlsInUse() { return g_enabled.load(std::memory_order_relaxed) && S().schemaLoaded && S().ctl.visible(); }

    uint64_t pressCount() { return g_presses.load(std::memory_order_relaxed); }

    std::string labelFor(uint32_t bit)
    {
        const State &s = S();
        if (!s.schemaLoaded || !bit)
            return "";
        const int ctx = g_ctxForLabels.load(std::memory_order_relaxed);
        if (ctx < 0 || ctx >= static_cast<int>(s.schema.contexts.size()))
            return "";
        const uint64_t map = s.schema.contexts[ctx].stick ? g_remapForLabels.load(std::memory_order_relaxed) : kRemapNone;
        for (const ControlSpec &c : s.schema.controls)
            if ((c.when >> ctx & 1u) && remapBits(map, c.bits) == bit && c.shape != Shape::Dpad && c.extra != static_cast<int>(Extra::AcceleratorLock))
            {
                const std::string &l = c.labelIn(ctx);
                if (!l.empty())
                    return l;
            }
        return "";
    }

    std::string buttonPicture(uint32_t bit)
    {
        const State &s = S();
        const int ctx = s.schemaLoaded ? gameContextIndex(s.schema, s.game) : -1;
        if (!bit || ctx < 0 || s.settings.icons != 0 || s.schema.contexts[ctx].symbols)
            return "";
        const uint64_t map = s.schema.contexts[ctx].stick ? s.ctl.options().remap : kRemapNone;
        for (const ControlSpec &c : s.schema.controls)
            if ((c.when >> ctx & 1u) && remapBits(map, c.bits) == bit && c.shape != Shape::Dpad && c.shape != Shape::Stick && c.extra != static_cast<int>(Extra::AcceleratorLock))
                return c.weapon && s.schema.contexts[ctx].id == "on_foot" && s.game.weaponIcon ? s.game.weaponIcon : icons::iconName(c.iconIn(ctx));
        return "";
    }

    bool controlCenter(const std::string &id, float &x, float &y)
    {
        ensure();
        const State &s = S();
        const int i = s.schema.control(id);
        const Layout &l = s.ctl.layout();
        if (i < 0 || i >= static_cast<int>(l.controls.size()))
            return false;
        x = l.controls[i].cx;
        y = l.controls[i].cy;
        return true;
    }

    bool topButtonCenter(const std::string &id, float &x, float &y)
    {
        ensure();
        const State &s = S();
        const int i = s.schema.topButton(id);
        const Layout &l = s.ctl.layout();
        if (i < 0 || i >= static_cast<int>(l.tops.size()) || !l.topShown(i, -1))
            return false;
        x = l.tops[i].cx;
        y = l.tops[i].cy;
        return true;
    }

    void screenSize(float &w, float &h)
    {
        w = S().host.w;
        h = S().host.h;
    }

    float uiUnit()
    {
        if (platform::second::inScope()) // [sa] a menu on the second screen
            return platform::second::outputUiUnit();
        if (S().ppiOverride > 0.0f) // tests: another screen
            return S().ppiOverride / 135.0f;
        return S().host.unit > 0.0f ? S().host.unit : 1.0f;
    }
    bool touchPrimary() { return platform::second::inScope() || S().host.touchPrimary; }
    void setDebugButton(bool on)
    {
        ensure();
        S().ctl.setDebugButton(on);
    }

    bool debugButtonCenter(float &x, float &y)
    {
        ensure();
        float r = 0.0f;
        return S().ctl.debugButton(x, y, r);
    }

    float topRowBottom()
    {
        if (!active() || platform::second::inScope()) // [sa] the controls are on the other screen
            return 0.0f;
        const State &s = S();
        return s.ctl.topRowShown() ? s.ctl.layout().topRowBottom() : 0.0f;
    }

    float topRowReserve()
    {
        if (!active())
            return 0.0f;
        return S().ctl.layout().topRowBottom();
    }

    bool hudKeepOut(KeepOut &out)
    {
        if (!active())
            return false;
        const State &s = S();
        const Layout &l = s.ctl.layout();
        if (l.screen.w <= 0.0f || l.screen.h <= 0.0f || l.controls.size() != s.schema.controls.size())
            return false;
        out.w = l.screen.w;
        out.h = l.screen.h;
        out.picL = l.picL;
        out.picT = l.picT;
        out.picR = l.picR;
        out.picB = l.picB;
        out.safeL = l.screen.insetL;
        out.safeT = l.screen.insetT;
        out.safeR = l.screen.w - l.screen.insetR;
        out.safeB = l.screen.h - l.screen.insetB;
        out.boxes.clear();
        // the controls on the screen while playing now (a context with a stick: on foot, a car, ...; in a menu the last of them),
        // whether or not the player hid them for now: the look-back button beside R2 is there in a vehicle only, and on foot the HUD
        // takes that room
        static int lastPlay = 0;
        const int ctx = s.ctl.context();
        if (ctx >= 0 && ctx < static_cast<int>(s.schema.contexts.size()) && (s.schema.contexts[ctx].stick || (s.game.layoutContext && s.schema.contexts[ctx].id == s.game.layoutContext)))
            lastPlay = ctx;
        const uint32_t play = 1u << std::min(lastPlay, 31);
        if (s.ctl.visible() || s.ctl.hidden())
            for (size_t i = 0; i < l.controls.size(); ++i)
                if ((s.schema.controls[i].when & play) && !l.off[i])
                {
                    const Box b = l.controlBox(static_cast<int>(i));
                    out.boxes.push_back({b.l, b.t, b.r, b.b});
                }
        if (s.ctl.topRowShown())
            for (size_t i = 0; i < l.tops.size(); ++i)
                if (l.topShown(static_cast<int>(i), -1))
                {
                    const Box b = l.controlBox(static_cast<int>(l.controls.size() + i));
                    out.boxes.push_back({b.l, b.t, b.r, b.b});
                }
        float dx = 0.0f, dy = 0.0f, dr = 0.0f;
        if (s.ctl.debugButton(dx, dy, dr))
            out.boxes.push_back({dx - dr, dy - dr, dx + dr, dy + dr});
        return true;
    }

    bool setEditorContext(const std::string &id)
    {
        ensure();
        State &s = S();
        const int c = s.schema.context(id);
        if (c < 0)
            return false;
        s.editCtx = c;
        updateContext();
        return true;
    }

    std::string state()
    {
        ensure();
        const State &s = S();
        const input::VirtualPad p = s.ctl.pad();
        const Layout &l = s.ctl.layout();
        char buf[768];
        std::snprintf(buf, sizeof buf,
                      "enabled=%d mode=%s override=%d visible=%d on=%d top=%d hidden=%d editing=%d context=%s pad_on=%d buttons=0x%04x "
                      "lx=%.2f ly=%.2f lt=%.0f rt=%.0f stick=%d screen=%.0fx%.0f unit=%.2f d=%.2f scale=%d opacity=%d hand=%s look=%d look_sens=%d presses=%llu "
                      "class=%s fold=%d style=%d smooth=%d invert=%d fling=%d layout=%d select=%d look_counts=%.1f,%.1f rad_per_count=%.5f deg_per_cm=%.1f",
                      g_enabled.load() ? 1 : 0, modeName(s.settings.mode), s.modeOverride, s.ctl.visible() ? 1 : 0, s.ctl.buttonsOn() ? 1 : 0,
                      s.ctl.topRowShown() ? 1 : 0, s.ctl.hidden() ? 1 : 0, s.ctl.editing() ? 1 : 0,
                      s.schema.contexts.empty() ? "?" : s.schema.contexts[s.ctl.context()].id.c_str(), p.on ? 1 : 0, p.buttons,
                      p.axes[0], p.axes[1], p.axes[4], p.axes[5], s.ctl.stickHeld() ? 1 : 0, s.host.w, s.host.h, s.host.unit, l.d,
                      s.settings.scale, s.settings.opacity, s.settings.leftHanded ? "left" : "right", s.settings.look ? 1 : 0,
                      s.settings.lookSens, static_cast<unsigned long long>(g_presses.load()), s.classId.c_str(),
                      l.screen.hasFold() ? (l.screen.foldB - l.screen.foldT > l.screen.foldR - l.screen.foldL ? 1 : 2) : 0, s.settings.style,
                      s.settings.lookSmooth, s.settings.lookInvert ? 1 : 0, s.settings.lookFling ? 1 : 0, s.layoutIndex, s.ctl.editControl(),
                      s.lookTotalX, s.lookTotalY, s.ctl.options().lookRadPerCount, s.ctl.options().lookDegPerCm);
        std::string line = buf;
        if (s.schema.extras) // [stories]
        {
            std::snprintf(buf, sizeof buf, " extras=0x%02x remap=%016llx fast=%d held=", s.settings.extras & s.schema.extras, static_cast<unsigned long long>(s.ctl.options().remap), s.game.fast ? 1 : 0);
            line += buf;
            for (size_t i = 0; i < s.schema.controls.size(); ++i)
                if (s.ctl.tapHeld(static_cast<int>(i)))
                    line += s.schema.controls[i].id + ",";
        }
        return line;
    }

    std::string layoutError()
    {
        ensure();
        return S().error;
    }

    namespace
    {
        std::mutex g_importMutex;
        struct PendingImport
        {
            bool set = false;
            int mode = 0, size = 100, opacity = 65;
            bool haptics = true;
            std::vector<float> offsets;
        } g_import;
    }
    static void applyLauncherPrefs(int mode, int size, int opacity, bool haptics, const float *groupOffsets, int groupCount);

    void importLauncherPrefs(int mode, int size, int opacity, bool haptics, const float *groupOffsets, int groupCount)
    {
        std::lock_guard<std::mutex> lock(g_importMutex); // from Android's UI thread: applied by the next frame()
        g_import.set = true;
        g_import.mode = mode;
        g_import.size = size;
        g_import.opacity = opacity;
        g_import.haptics = haptics;
        g_import.offsets.assign(groupOffsets, groupOffsets + 2 * std::max(0, groupCount));
    }

    void detail::applyPendingImport()
    {
        PendingImport p;
        {
            std::lock_guard<std::mutex> lock(g_importMutex);
            if (!g_import.set)
                return;
            p = g_import;
            g_import.set = false;
        }
        applyLauncherPrefs(p.mode, p.size, p.opacity, p.haptics, p.offsets.data(), static_cast<int>(p.offsets.size() / 2));
    }

    static void applyLauncherPrefs(int mode, int size, int opacity, bool haptics, const float *groupOffsets, int groupCount)
    {
        State &s = S();
        char sig[512];
        int n = std::snprintf(sig, sizeof sig, "%d/%d/%d/%d", mode, size, opacity, haptics ? 1 : 0);
        for (int g = 0; g < groupCount && n > 0 && n < static_cast<int>(sizeof sig) - 24; ++g)
            n += std::snprintf(sig + n, sizeof sig - n, "/%.2f,%.2f", groupOffsets[2 * g], groupOffsets[2 * g + 1]);
        if (s.launcherPrefs == sig)
            return; // nothing changed in the launcher since: the in-game settings stand
        s.launcherPrefs = sig;
        s.settings.mode = mode == 1 ? Mode::On : mode == 2 ? Mode::Off : Mode::Auto;
        s.settings.scale = std::clamp(size, 70, 140);
        s.settings.opacity = std::clamp(opacity, 30, 100);
        s.settings.haptics = haptics;
        // the Java layout's groups, in its order (TouchLayout.GROUP_NAMES), are the schema's first ones; every screen class
        for (const std::string &id : classIds(s.schema))
        {
            Edits &e = s.edits[0][id];
            e.fit(s.schema);
            for (int g = 0; g < groupCount && g < static_cast<int>(s.schema.groups.size()); ++g)
            {
                e.groups[g].dx = groupOffsets[2 * g];
                e.groups[g].dy = groupOffsets[2 * g + 1];
            }
        }
        s.offsetsDirty = true;
        std::fprintf(stderr, "[touch] the launcher's settings applied (%s)\n", sig);
        applySettings();
        saveFile();
    }

    // ------------------------------------------------------------------------------------------------ named layouts

    namespace
    {
        constexpr int kPresets = 4, kLayouts = kPresets + kMaxSlots;
        const char *const kPresetNames[kPresets] = {"Default", "Left-handed", "Compact", "Large"};
    }

    int layoutCount() { return kLayouts; }
    bool layoutIsCustom(int i) { return i >= kPresets && i < kLayouts; }
    std::string layoutName(int i)
    {
        if (i >= 0 && i < kPresets)
            return kPresetNames[i];
        return layoutIsCustom(i) ? slotName(S().slots, i - kPresets) : "";
    }
    bool layoutSaved(int i)
    {
        ensure();
        return i >= 0 && i < kLayouts && (i < kPresets || S().slots[i - kPresets].used);
    }
    int currentLayout() { return S().layoutIndex; }

    namespace
    {
        // the layout in use, as a slot keeps it
        Slot layoutInUse()
        {
            const State &s = S();
            Slot c;
            c.used = true;
            c.scale = s.settings.scale;
            c.opacity = s.settings.opacity;
            c.leftHanded = s.settings.leftHanded;
            c.edits[0] = s.edits[0];
            c.edits[1] = s.edits[1];
            return c;
        }
        void useLook(const Slot &c, int layoutIndex)
        {
            State &s = S();
            s.edits[0] = c.edits[0];
            s.edits[1] = c.edits[1];
            s.settings.scale = c.scale;
            s.settings.opacity = c.opacity;
            s.settings.leftHanded = c.leftHanded;
            if (layoutIsCustom(layoutIndex)) // undone to a slot that was saved over or deleted since: not that layout any more
            {
                const Slot &k = s.slots[layoutIndex - kPresets];
                if (!k.used || k.scale != c.scale || k.opacity != c.opacity || k.leftHanded != c.leftHanded || k.edits[0] != c.edits[0] || k.edits[1] != c.edits[1])
                    layoutIndex = -1;
            }
            s.layoutIndex = layoutIndex;
            s.offsetsDirty = true;
            applySettings();
            saveFile();
        }
    }

    bool loadLayout(int i)
    {
        ensure();
        State &s = S();
        if (!layoutSaved(i))
            return false;
        Slot c = i < kPresets ? layoutInUse() : s.slots[i - kPresets];
        if (i < kPresets)
        {
            // the presets: the built-in layout at a size, for a hand, without the editor's changes
            c.edits[0].clear();
            c.edits[1].clear();
            c.leftHanded = i == 1 ? true : i == 0 ? false : c.leftHanded;
            c.scale = i == 2 ? 80 : i == 3 ? 125 : s.schema.defaults.scale;
        }
        useLook(c, i);
        std::fprintf(stderr, "[touch] layout %s loaded\n", layoutName(i).c_str());
        return true;
    }

    bool saveLayout(int i)
    {
        ensure();
        State &s = S();
        if (!layoutIsCustom(i))
            return false;
        s.edits[s.settings.leftHanded ? 1 : 0][s.classId] = s.ctl.edits();
        Slot c = layoutInUse();
        c.name = s.slots[i - kPresets].name;
        s.slots[i - kPresets] = c;
        s.layoutIndex = i;
        saveFile();
        std::fprintf(stderr, "[touch] layout saved as %s\n", layoutName(i).c_str());
        return true;
    }

    int saveLayoutNew()
    {
        ensure();
        const int slot = firstFreeSlot(S().slots);
        if (slot < 0 || !saveLayout(kPresets + slot))
            return -1;
        return kPresets + slot;
    }

    bool deleteLayout(int i)
    {
        ensure();
        State &s = S();
        if (!layoutIsCustom(i) || !s.slots[i - kPresets].used)
            return false;
        std::fprintf(stderr, "[touch] layout %s deleted\n", layoutName(i).c_str());
        s.slots[i - kPresets] = Slot{};
        if (s.layoutIndex == i)
            s.layoutIndex = -1;
        saveFile();
        return true;
    }

    bool renameLayout(int i, const std::string &name)
    {
        ensure();
        State &s = S();
        if (!layoutIsCustom(i) || !s.slots[i - kPresets].used)
            return false;
        s.slots[i - kPresets].name = uniqueName(s.slots, i - kPresets, name);
        saveFile();
        return true;
    }

    bool editorCommand(const std::string &verb, const std::string &arg)
    {
        ensure();
        State &s = S();
        if (!s.ctl.editing())
            return false;
        if (verb == "select")
        {
            const int i = s.schema.control(arg), top = s.schema.topButton(arg);
            if (i < 0 && top < 0)
                return false;
            s.ctl.select(i >= 0 ? i : static_cast<int>(s.schema.controls.size()) + top);
        }
        else if (verb == "onoff")
            detail::panelAction(PanelAct::OnOff, 0);
        else if (verb == "whole")
            s.ctl.setEditWhole(arg != "off");
        else if (verb == "size")
            s.ctl.setSelectionSize(static_cast<float>(std::atof(arg.c_str())) / 100.0f);
        else if (verb == "fade" && s.schema.extras & extraBit(Extra::ButtonOpacity)) // [stories]
        {
            s.ctl.setSelectionOpacity(static_cast<float>(std::atof(arg.c_str())) / 100.0f);
            detail::commitEdits();
        }
        else if (verb == "snap")
            s.ctl.setSnap(arg != "off");
        else if (verb == "reset")
            s.ctl.resetSelection();
        else if (verb == "undo")
            detail::panelAction(PanelAct::Undo, 0);
        else if (verb == "page")
            s.panelPage = arg == "contexts" ? PanelPage::Contexts : arg == "more" ? PanelPage::More : arg == "layouts" ? PanelPage::Layouts : PanelPage::None;
        else
            return false;
        detail::layoutPanel();
        return true;
    }

    std::string screenClass()
    {
        ensure();
        return S().classId;
    }

    void setPpiOverride(float ppi)
    {
        ensure();
        S().ppiOverride = std::max(0.0f, ppi);
        applySettings();
    }

    void setFoldOverride(int fold, float angle)
    {
        ensure();
        S().foldOverride = fold >= 0 && fold <= 2 ? fold : -1;
        S().foldOverrideAngle = angle;
        applySettings();
    }

    // ------------------------------------------------------------------------------------------------ the editor's panel

    void setTranslator(std::string (*tr)(const std::string &))
    {
        S().tr = tr;
        S().translated = true;
    }

    bool editorHintSpot(float w, float h, float &x, float &y)
    {
        const State &s = S();
        if (!s.ctl.editing() || !s.panel.bar.shown() || s.ctl.editHeld() || s.barDragged)
            return false;
        const PanelRect r = s.panel.spotFor(w, h);
        x = r.x0;
        y = r.y0;
        return true;
    }

    namespace detail
    {
        using sa_clock::nowSeconds; // util/clock.h

        // The contexts the editor offers: the usual ones first and in this order, then the layout's own (a small game, a class, a contest).
        // Not the ones without a button of their own (our menus: only the top row, which every context shows).
        static std::vector<int> editorContexts(const Schema &schema)
        {
            std::vector<int> out;
            const auto offer = [&](int c) {
                if (c < 0 || std::find(out.begin(), out.end(), c) != out.end() || schema.contexts[c].id == "settings" || schema.contexts[c].id == "panel")
                    return;
                if (std::any_of(schema.controls.begin(), schema.controls.end(), [&](const ControlSpec &k) { return k.when >> c & 1u; }))
                    out.push_back(c);
            };
            for (const char *id : {"on_foot", "car", "bike", "bicycle", "boat", "aircraft", "menu"})
                offer(schema.context(id));
            for (size_t c = 0; c < schema.contexts.size(); ++c)
                offer(static_cast<int>(c));
            return out;
        }

        // a layout's name in the menu language (the player's own names as they are)
        static std::string shownLayoutName(int i)
        {
            State &s = S();
            const std::string name = layoutName(i);
            return !layoutIsCustom(i) || name == defaultSlotName(i - kPresets) ? s.tr(name) : name;
        }

        void layoutPanel()
        {
            State &s = S();
            if (!s.ctl.editing() || s.host.w <= 0.0f)
            {
                s.panel = EditorPanel{};
                return;
            }
            PanelModel &m = s.panelModel;
            m.tr = s.tr;
            m.page = s.panelPage;
            m.busy = s.ctl.editHeld();
            m.contexts.clear();
            m.context = -1;
            for (const int c : editorContexts(s.schema))
            {
                if (c == s.ctl.context())
                    m.context = static_cast<int>(m.contexts.size());
                m.contexts.push_back(s.tr(s.schema.contexts[c].name)); // tools/i18n_game.py reads the names from the layout files
            }
            // what the bar keeps off: every control shown, the small buttons at the top, a fold
            const Layout &l = s.ctl.layout();
            m.obstacles.clear();
            auto keepOff = [&](const Box &b) {
                if (b.valid)
                    m.obstacles.push_back(PanelRect{b.l, b.t, b.r, b.b});
            };
            for (size_t i = 0; i < l.controls.size(); ++i)
                if (l.shownIn(static_cast<int>(i), s.ctl.context()))
                    keepOff(l.controlBox(static_cast<int>(i)));
            for (size_t i = 0; i < l.tops.size(); ++i)
                if (l.topShown(static_cast<int>(i), -1))
                    keepOff(l.controlBox(static_cast<int>(l.controls.size() + i)));
            if (l.screen.hasFold())
                m.obstacles.push_back(PanelRect{l.screen.foldL, l.screen.foldT, l.screen.foldR, l.screen.foldB});

            const Box b = s.ctl.editBox();
            m.selection = b.valid ? s.ctl.editControl() : -1;
            m.selectionBox = PanelRect{b.l, b.t, b.r, b.b};
            m.hasGroup = s.ctl.editGroup() >= 0;
            m.whole = s.ctl.editWhole();
            m.selectionOff = s.ctl.selectionOff();
            m.selectionChanged = s.ctl.selectionChanged();
            m.selectionSize = static_cast<int>(std::lround(s.ctl.selectionSize() * 100.0f));
            m.canFade = s.schema.extras & extraBit(Extra::ButtonOpacity);
            m.fading = m.canFade && s.fading;
            m.selectionOpacity = static_cast<int>(std::lround(s.ctl.selectionOpacity() * 100.0f));
            m.size = s.settings.scale;
            m.opacity = s.settings.opacity;
            m.snap = s.ctl.snap();
            m.canUndo = !s.history.empty();
            m.layouts.clear();
            for (int i = 0; i < kLayouts; ++i)
                if (layoutSaved(i))
                    m.layouts.push_back({i, shownLayoutName(i), i == s.layoutIndex, i == s.panelShown});
            m.slotFree = firstFreeSlot(s.slots) >= 0;
            m.slotPicked = layoutIsCustom(s.panelShown) && layoutSaved(s.panelShown);
            m.armed = s.armed;
            m.renameLimit = kNameMax;
            m.status = nowSeconds() < s.panelStatusUntil ? s.panelStatus : "";
            const float u = s.ppiOverride > 0.0f ? s.ppiOverride / 135.0f : s.host.unit;
            const float edge = 4.0f * u;
            s.panel.layout(m, PanelRect{s.host.insetL + edge, s.host.insetT + edge, s.host.w - s.host.insetR - edge, s.host.h - s.host.insetB - edge}, u);
        }

        void panelStatus(const std::string &text, double seconds)
        {
            State &s = S();
            s.panelStatus = text;
            s.panelStatusUntil = nowSeconds() + seconds;
        }

        void closeSheet()
        {
            State &s = S();
            s.panelPage = PanelPage::None;
            s.armed = PanelAct::None;
            layoutPanel();
        }

        void commitEdits(const std::string &key)
        {
            State &s = S();
            if (!s.ctl.takeOffsetsChanged())
                return;
            Edits &kept = s.edits[s.settings.leftHanded ? 1 : 0][s.classId];
            kept.fit(s.schema);
            if (kept == s.ctl.edits())
                return; // dragged and put back
            if (s.ctl.editing())
                s.history.push({layoutInUse(), s.layoutIndex}, key);
            kept = s.ctl.edits();
            s.layoutIndex = -1;
            saveFile();
        }

        // the name field's text kept as the picked slot's name
        void renameCommit()
        {
            State &s = S();
            if (s.panelPage != PanelPage::Rename)
                return;
            s.panelPage = PanelPage::Layouts;
            renameLayout(s.panelShown, s.renameText);
        }

        // a change of the Size or the Opacity setting (one undo step for taps in a row)
        static void stepAll(int Settings::*value, int by, int low, int high, const char *key)
        {
            State &s = S();
            Settings st = s.settings;
            st.*value = std::clamp(st.*value + by, low, high);
            if (st.*value == s.settings.*value)
                return;
            s.history.push({layoutInUse(), s.layoutIndex}, key);
            s.layoutIndex = -1;
            setSettings(st);
        }

        void panelAction(PanelAct a, int arg)
        {
            State &s = S();
            commitEdits(); // a drag that ended this frame is its own step
            // Delete and Reset all: the second tap in a row does it
            const bool armed = s.armed == a;
            s.armed = PanelAct::None;
            const std::string picked = std::to_string(s.ctl.editControl()) + (s.ctl.editWhole() ? "w" : "");
            auto toggle = [&](PanelPage page) { s.panelPage = s.panelPage == page ? PanelPage::None : page; };
            switch (a)
            {
            case PanelAct::Contexts: toggle(PanelPage::Contexts); break;
            case PanelAct::More: s.panelPage = s.panelPage == PanelPage::None || s.panelPage == PanelPage::Contexts ? PanelPage::More : PanelPage::None; break;
            case PanelAct::Layouts: s.panelPage = PanelPage::Layouts; break;
            case PanelAct::Back: s.panelPage = PanelPage::More; break;
            case PanelAct::Context:
            {
                if (const std::vector<int> all = editorContexts(s.schema); arg >= 0 && arg < static_cast<int>(all.size()))
                    setEditorContext(s.schema.contexts[all[static_cast<size_t>(arg)]].id);
                s.ctl.selectNone();
                s.panelPage = PanelPage::None;
                break;
            }
            case PanelAct::Undo:
                if (EditStep step; s.history.undo(step))
                    useLook(step.look, step.layout);
                break;
            case PanelAct::UndoAll:
                if (!s.history.empty())
                {
                    const EditStep first = s.history.first();
                    s.history.push({layoutInUse(), s.layoutIndex});
                    useLook(first.look, first.layout);
                }
                break;
            case PanelAct::Whole:
                s.ctl.setEditWhole(!s.ctl.editWhole());
                panelStatus(s.ctl.editWhole() ? s.tr("Changes the whole group") : s.tr("Changes this button only"));
                break;
            case PanelAct::SizeDown:
            case PanelAct::SizeUp:
                if (s.panelModel.fading)
                {
                    s.ctl.setSelectionOpacity(s.ctl.selectionOpacity() + (a == PanelAct::SizeUp ? 0.1f : -0.1f));
                    commitEdits("opacity " + picked);
                    break;
                }
                s.ctl.setSelectionSize(s.ctl.selectionSize() + (a == PanelAct::SizeUp ? 0.05f : -0.05f));
                commitEdits("size " + picked);
                break;
            case PanelAct::Fade:
                s.fading = !s.fading;
                panelStatus(s.fading ? s.tr("Minus and plus: opacity") : s.tr("Minus and plus: size"));
                break;
            case PanelAct::ResetThis: s.ctl.resetSelection(); break;
            case PanelAct::OnOff:
                // a phone or tablet has no key for the settings: their button stays, or a layout could never be mended
                if (const int gear = s.schema.topButton("settings"); s.host.touchPrimary && gear >= 0 && !s.ctl.selectionOff() &&
                                                                     s.ctl.editControl() == static_cast<int>(s.schema.controls.size()) + gear)
                    panelStatus(s.tr("The settings button must stay: it opens the menu"));
                else if (!s.ctl.toggleSelection())
                    panelStatus(s.ctl.mustStay(s.ctl.editControl()) ? s.tr("This button must stay: it is there when no other is") : s.tr("Start or Settings must stay: they open the menus"));
                else if (s.ctl.selectionOff())
                    panelStatus(s.tr("Switched off. It stays faint here, so you can switch it on again."));
                break;
            case PanelAct::AllSizeDown: stepAll(&Settings::scale, -5, 70, 140, "scale"); break;
            case PanelAct::AllSizeUp: stepAll(&Settings::scale, 5, 70, 140, "scale"); break;
            case PanelAct::OpacityDown: stepAll(&Settings::opacity, -5, 30, 100, "opacity"); break;
            case PanelAct::OpacityUp: stepAll(&Settings::opacity, 5, 30, 100, "opacity"); break;
            case PanelAct::Snap: s.ctl.setSnap(!s.ctl.snap()); break;
            case PanelAct::Load:
                if (arg != s.layoutIndex && layoutSaved(arg))
                {
                    s.history.push({layoutInUse(), s.layoutIndex});
                    loadLayout(arg);
                    panelStatus(shownLayoutName(arg) + ": " + s.tr("loaded"));
                }
                s.panelShown = arg;
                break;
            case PanelAct::SaveNew:
                if (const int into = saveLayoutNew(); into >= 0)
                {
                    s.panelShown = into;
                    panelStatus(shownLayoutName(into) + ": " + s.tr("saved"));
                }
                break;
            case PanelAct::Save:
                if (saveLayout(s.panelShown))
                    panelStatus(shownLayoutName(s.panelShown) + ": " + s.tr("saved"));
                break;
            case PanelAct::Delete:
                if (!armed)
                    s.armed = a;
                else if (const std::string name = shownLayoutName(s.panelShown); deleteLayout(s.panelShown))
                {
                    s.panelShown = -1;
                    panelStatus(name + ": " + s.tr("deleted"));
                }
                break;
            case PanelAct::Rename:
                if (layoutIsCustom(s.panelShown) && layoutSaved(s.panelShown))
                {
                    std::snprintf(s.renameText, sizeof s.renameText, "%s", layoutName(s.panelShown).c_str());
                    s.panelPage = PanelPage::Rename;
                    s.renameFocus = true;
                }
                break;
            case PanelAct::RenameOk: renameCommit(); break;
            case PanelAct::RenameCancel: s.panelPage = PanelPage::Layouts; break;
            case PanelAct::ResetAll:
                if (!armed)
                    s.armed = a;
                else
                {
                    s.history.push({layoutInUse(), s.layoutIndex});
                    resetLayout();
                }
                break;
            case PanelAct::Done:
                setEditing(false);
                s.editDone = true;
                break;
            default: break;
            }
            commitEdits();
            layoutPanel();
        }

        // A finger on the bar, the tools or the sheet (true: theirs): a tap acts when let go on the item it went down on, a
        // drag that starts on the bar moves the bar.
        bool panelFinger(const Finger &f)
        {
            State &s = S();
            if (f.phase == Phase::Down)
            {
                if (s.ctl.editHeld() || !s.panel.contains(f.x, f.y))
                    return false; // the second finger of a pinch is the control's wherever it lands
                if (s.panelFingerDown)
                    return true;
                s.panelFingerDown = true;
                s.panelFinger = f.id;
                s.panelItem = s.panel.hit(f.x, f.y);
                s.panelDownX = f.x;
                s.panelDownY = f.y;
                s.barHeld = s.panel.bar.contains(f.x, f.y) && !s.panel.sheet.contains(f.x, f.y);
                s.barGrabX = f.x - s.panel.bar.x0;
                s.barGrabY = f.y - s.panel.bar.y0;
                return true;
            }
            if (!s.panelFingerDown || f.id != s.panelFinger)
                return false;
            if (s.barHeld && !s.barDragged && std::hypot(f.x - s.panelDownX, f.y - s.panelDownY) > s.panel.target * 0.3f)
            {
                s.barDragged = true;
                s.panelItem = -1;
                closeSheet();
            }
            if (s.barDragged && f.phase != Phase::Cancel)
            {
                s.panel.moveBar(f.x - s.barGrabX, f.y - s.barGrabY);
                layoutPanel();
            }
            if (f.phase == Phase::Up || f.phase == Phase::Cancel)
            {
                s.panelFingerDown = s.barHeld = s.barDragged = false;
                const int item = s.panel.hit(f.x, f.y);
                if (f.phase == Phase::Up && item >= 0 && item == s.panelItem)
                {
                    const PanelItem it = s.panel.items[item];
                    panelAction(it.act, it.arg);
                }
                s.panelItem = -1;
            }
            return true;
        }
    }

    void setEnabled(bool on)
    {
        if (g_enabled.exchange(on) != on)
            std::fprintf(stderr, "[touch] native touch controls %s\n", on ? "on" : "off (the Java overlay is used)");
    }

    bool enabled() { return g_enabled.load(std::memory_order_relaxed); }
}
