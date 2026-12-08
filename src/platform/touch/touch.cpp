// See touch.h. The facade: the schema and the player's file, the controller fed by the platform and the game, its
// output to the input router. Drawing is touch_overlay.cpp.
#include "platform/touch/touch.h"
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "platform/input_router.h"
#include "platform/touch/touch_controller.h"
#include "platform/touch/touch_internal.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>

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
            v.set("hand", json::Value::makeString(s.settings.leftHanded ? "left" : "right"));
            v.set("haptics", json::Value::makeBool(s.settings.haptics));
            v.set("look", json::Value::makeBool(s.settings.look));
            v.set("look_sens", json::Value::makeNumber(s.settings.lookSens));
            v.set("look_smooth", json::Value::makeNumber(s.settings.lookSmooth));
            v.set("look_invert", json::Value::makeBool(s.settings.lookInvert));
            v.set("look_fling", json::Value::makeBool(s.settings.lookFling));
            v.set("stick_float", json::Value::makeBool(s.settings.stickFloat));
            v.set("style", json::Value::makeString(s.settings.style == 1 ? "minimal" : s.settings.style == 2 ? "outline" : "neon"));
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
            if (fold)
                setFold(sc, fold == 1, (angle >= 165.0f ? 4.0f : 10.0f) / 25.4f * 135.0f * sc.u);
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
            o.haptics = s.settings.haptics;
            o.look = s.settings.look;
            o.touchPrimary = s.host.touchPrimary;
            o.lookDegPerCm = lookDegreesPerCm(s.settings.lookSens);
            o.lookRadPerCount = s.game.lookRadPerCount > 0.0f ? s.game.lookRadPerCount : 0.0025f;
            o.lookSmooth = 0.015f * static_cast<float>(std::clamp(s.settings.lookSmooth, 0, 10));
            o.lookInvertY = s.settings.lookInvert;
            o.lookFling = s.settings.lookFling;
            o.stickFloating = s.settings.stickFloat;
            s.ctl.setOptions(o);
            const Screen sc = hostScreen();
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
                s.ctl.setEdits(s.edits[s.settings.leftHanded ? 1 : 0][s.classId]);
            }
            s.ctl.setScreen(sc);
        }

        int gameContextIndex(const Schema &schema, const GameState &g)
        {
            const char *id = "on_foot";
            if (g.settingsMenu)
                id = "settings";
            else if (g.trainer && schema.context("panel") >= 0)
                id = "panel"; // our own menus take a finger directly: only the top row
            else if (g.trainer || g.context == GameContext::Menu)
                id = "menu";
            else
                switch (g.context)
                {
                case GameContext::Car: id = "car"; break;
                case GameContext::Bike: id = "bike"; break;
                case GameContext::Boat: id = "boat"; break;
                case GameContext::Aircraft: id = "aircraft"; break;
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
            s.ctl.setPlaying(playing || s.host.lookWanted, s.haveGame && s.game.game);
        }
    }

    void configure(const Host &host)
    {
        ensure();
        State &s = S();
        s.host = host;
        s.ctl.setRealGamepad(host.realGamepad);
        applySettings();
        updateContext();
        detail::layoutPanel();
        detail::prepareFont();
    }

    bool handleFinger(const Finger &f)
    {
        if (!g_enabled.load(std::memory_order_relaxed))
            return false;
        ensure();
        State &s = S();
        if (!f.synthetic)
            s.ctl.setTouchSeen();
        else
            s.syntheticFingers = true;
        if (s.ctl.editing())
        {
            detail::layoutPanel();
            if (detail::panelFinger(f))
                return true;
            if (f.phase == Phase::Down && !s.ctl.down(f.id, f.x, f.y))
            {
                s.ctl.selectNone(); // a touch on no control: nothing picked (and no click under the editor)
                return true;
            }
        }
        switch (f.phase)
        {
        case Phase::Down:
        {
            if (s.ctl.editing())
                return true; // taken above
            const bool took = s.ctl.down(f.id, f.x, f.y);
            if (took)
                g_presses.fetch_add(1, std::memory_order_relaxed);
            return took;
        }
        case Phase::Move:
            s.ctl.move(f.id, f.x, f.y);
            return s.ctl.ownsFinger(f.id);
        case Phase::Up:
        case Phase::Cancel:
        {
            const bool owned = s.ctl.ownsFinger(f.id);
            s.ctl.up(f.id, f.x, f.y);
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

    void setGameState(const GameState &g)
    {
        State &s = S();
        s.game = g;
        s.haveGame = true;
        ensure();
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
            else if (a == TopAction::EditLayout)
                openEditor();
            else if (a == TopAction::Debug)
                input::request(input::Request::Debug);
        }
        if (const int n = s.ctl.takeBuzz(); n > 0 && s.haptic)
            s.haptic(0.35f, 12);
        if (s.ctl.takeOffsetsChanged())
        {
            s.edits[s.settings.leftHanded ? 1 : 0][s.classId] = s.ctl.edits();
            s.layoutIndex = -1;
            saveFile();
        }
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

    Settings settings()
    {
        ensure();
        return S().settings;
    }

    void setSettings(const Settings &in)
    {
        ensure();
        State &s = S();
        Settings v = in;
        v.scale = std::clamp(v.scale, 70, 140);
        v.opacity = std::clamp(v.opacity, 30, 100);
        v.lookSens = std::clamp(v.lookSens, 1, 20);
        v.lookSmooth = std::clamp(v.lookSmooth, 0, 10);
        v.style = std::clamp(v.style, 0, 2);
        const bool same = v.mode == s.settings.mode && v.scale == s.settings.scale && v.opacity == s.settings.opacity &&
                          v.leftHanded == s.settings.leftHanded && v.haptics == s.settings.haptics && v.look == s.settings.look &&
                          v.lookSens == s.settings.lookSens && v.lookSmooth == s.settings.lookSmooth &&
                          v.lookInvert == s.settings.lookInvert && v.lookFling == s.settings.lookFling && v.stickFloat == s.settings.stickFloat && v.style == s.settings.style;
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

    void setEditing(bool on)
    {
        ensure();
        State &s = S();
        if (on && s.editCtx < 0)
            s.editCtx = s.ctl.context() == s.schema.context("settings") || s.ctl.context() == s.schema.context("panel")
                            ? std::max(0, s.schema.context("on_foot"))
                            : s.ctl.context();
        s.ctl.setEditing(on);
        s.panelShown = std::max(0, s.layoutIndex);
        s.panelFingerDown = false;
        s.renaming = false;
        s.deleteArmed = false;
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

    uint64_t pressCount() { return g_presses.load(std::memory_order_relaxed); }

    std::string labelFor(uint32_t bit)
    {
        const State &s = S();
        if (!s.schemaLoaded || !bit)
            return "";
        const int ctx = g_ctxForLabels.load(std::memory_order_relaxed);
        if (ctx < 0 || ctx >= static_cast<int>(s.schema.contexts.size()))
            return "";
        for (const ControlSpec &c : s.schema.controls)
            if ((c.when >> ctx & 1u) && c.bits == bit && c.shape != Shape::Dpad)
            {
                const std::string &l = c.labelIn(ctx);
                if (!l.empty())
                    return l;
            }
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
        if (i < 0 || i >= static_cast<int>(l.topX.size()))
            return false;
        x = l.topX[i];
        y = l.topY;
        return true;
    }

    void screenSize(float &w, float &h)
    {
        w = S().host.w;
        h = S().host.h;
    }

    float uiUnit() { return S().host.unit > 0.0f ? S().host.unit : 1.0f; }
    bool touchPrimary() { return S().host.touchPrimary; }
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
        if (!active())
            return 0.0f;
        const State &s = S();
        const Layout &l = s.ctl.layout();
        return s.ctl.topRowShown() && !l.topX.empty() ? l.topY + l.topHalfH * 1.5f : 0.0f;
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
        // the controls of every gameplay context (the ones with a stick), whether or not the player hid them for now
        uint32_t play = 0;
        for (size_t c = 0; c < s.schema.contexts.size() && c < 32; ++c)
            if (s.schema.contexts[c].stick)
                play |= 1u << c;
        if (s.ctl.visible() || s.ctl.hidden())
            for (size_t i = 0; i < l.controls.size(); ++i)
                if (s.schema.controls[i].when & play)
                {
                    const Box b = l.controlBox(static_cast<int>(i));
                    out.boxes.push_back({b.l, b.t, b.r, b.b});
                }
        if (s.ctl.topRowShown())
            for (const float x : l.topX)
                out.boxes.push_back({x - l.topHalfW, l.topY - l.topHalfH, x + l.topHalfW, l.topY + l.topHalfH});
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
                      "enabled=%d mode=%s override=%d visible=%d top=%d hidden=%d editing=%d context=%s pad_on=%d buttons=0x%04x "
                      "lx=%.2f ly=%.2f lt=%.0f rt=%.0f stick=%d screen=%.0fx%.0f unit=%.2f d=%.2f scale=%d opacity=%d hand=%s look=%d look_sens=%d presses=%llu "
                      "class=%s fold=%d style=%d smooth=%d invert=%d fling=%d layout=%d select=%d look_counts=%.1f,%.1f rad_per_count=%.5f deg_per_cm=%.1f",
                      g_enabled.load() ? 1 : 0, modeName(s.settings.mode), s.modeOverride, s.ctl.visible() ? 1 : 0,
                      s.ctl.topRowShown() ? 1 : 0, s.ctl.hidden() ? 1 : 0, s.ctl.editing() ? 1 : 0,
                      s.schema.contexts.empty() ? "?" : s.schema.contexts[s.ctl.context()].id.c_str(), p.on ? 1 : 0, p.buttons,
                      p.axes[0], p.axes[1], p.axes[4], p.axes[5], s.ctl.stickHeld() ? 1 : 0, s.host.w, s.host.h, s.host.unit, l.d,
                      s.settings.scale, s.settings.opacity, s.settings.leftHanded ? "left" : "right", s.settings.look ? 1 : 0,
                      s.settings.lookSens, static_cast<unsigned long long>(g_presses.load()), s.classId.c_str(),
                      l.screen.hasFold() ? (l.screen.foldB - l.screen.foldT > l.screen.foldR - l.screen.foldL ? 1 : 2) : 0, s.settings.style,
                      s.settings.lookSmooth, s.settings.lookInvert ? 1 : 0, s.settings.lookFling ? 1 : 0, s.layoutIndex, s.ctl.editControl(),
                      s.lookTotalX, s.lookTotalY, s.ctl.options().lookRadPerCount, s.ctl.options().lookDegPerCm);
        return buf;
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

    bool loadLayout(int i)
    {
        ensure();
        State &s = S();
        if (!layoutSaved(i))
            return false;
        if (i < kPresets)
        {
            // the presets: the built-in layout at a size, for a hand, without the editor's changes
            s.edits[0].clear();
            s.edits[1].clear();
            s.settings.leftHanded = i == 1 ? true : i == 0 ? false : s.settings.leftHanded;
            s.settings.scale = i == 2 ? 80 : i == 3 ? 125 : s.schema.defaults.scale;
        }
        else
        {
            const Slot &c = s.slots[i - kPresets];
            s.edits[0] = c.edits[0];
            s.edits[1] = c.edits[1];
            s.settings.scale = c.scale;
            s.settings.opacity = c.opacity;
            s.settings.leftHanded = c.leftHanded;
        }
        s.layoutIndex = i;
        s.offsetsDirty = true;
        applySettings();
        saveFile();
        std::fprintf(stderr, "[touch] layout %s loaded\n", layoutName(i).c_str());
        return true;
    }

    bool saveLayout(int i)
    {
        ensure();
        State &s = S();
        if (!layoutIsCustom(i))
            return false;
        Slot &c = s.slots[i - kPresets];
        c.used = true;
        c.scale = s.settings.scale;
        c.opacity = s.settings.opacity;
        c.leftHanded = s.settings.leftHanded;
        s.edits[s.settings.leftHanded ? 1 : 0][s.classId] = s.ctl.edits();
        c.edits[0] = s.edits[0];
        c.edits[1] = s.edits[1];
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
            const int i = s.schema.control(arg);
            if (i < 0)
                return false;
            s.ctl.select(i);
        }
        else if (verb == "whole")
            s.ctl.setEditWhole(arg != "off");
        else if (verb == "size")
            s.ctl.setSelectionSize(static_cast<float>(std::atof(arg.c_str())) / 100.0f);
        else if (verb == "snap")
            s.ctl.setSnap(arg != "off");
        else if (verb == "reset")
            s.ctl.resetSelection();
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

    namespace detail
    {
        using sa_clock::nowSeconds; // util/clock.h

        void layoutPanel()
        {
            State &s = S();
            if (!s.ctl.editing() || s.host.w <= 0.0f)
            {
                s.panel.items.clear();
                return;
            }
            PanelModel &m = s.panelModel;
            m.contexts.clear();
            static const char *const ids[] = {"on_foot", "car", "bike", "boat", "aircraft", "menu"};
            static const char *const names[] = {"On foot", "Car", "Bike", "Boat", "Air", "Menus"};
            int shown = 0;
            m.context = -1;
            for (int i = 0; i < 6; ++i)
                if (const int c = s.schema.context(ids[i]); c >= 0)
                {
                    if (c == s.ctl.context())
                        m.context = shown;
                    m.contexts.push_back(names[i]);
                    ++shown;
                }
            const int cls = s.ctl.layout().screenClass;
            m.screenClass = cls >= 0 ? s.schema.classes[cls].name : "this screen";
            const int sel = s.ctl.editControl();
            m.whole = s.ctl.editWhole();
            m.selection = sel < 0 ? "" : m.whole ? s.schema.groups[s.schema.controls[sel].group].name : s.schema.controls[sel].id;
            m.selectionSize = static_cast<int>(std::lround(s.ctl.selectionSize() * 100.0f));
            m.size = s.settings.scale;
            m.opacity = s.settings.opacity;
            m.snap = s.ctl.snap();
            m.layout = layoutName(s.panelShown) + (s.panelShown == s.layoutIndex ? " (in use)" : layoutSaved(s.panelShown) ? "" : " (empty)");
            m.layoutSavable = layoutIsCustom(s.panelShown) || firstFreeSlot(s.slots) >= 0; // a preset saves into a free slot
            m.layoutCustom = layoutIsCustom(s.panelShown) && layoutSaved(s.panelShown);
            m.layoutLoadable = layoutSaved(s.panelShown);
            m.deleteArmed = s.deleteArmed && m.layoutCustom;
            m.renaming = s.renaming;
            m.renameLimit = kNameMax;
            m.status = nowSeconds() < s.panelStatusUntil ? s.panelStatus : "";
            const float u = s.ppiOverride > 0.0f ? s.ppiOverride / 135.0f : s.host.unit;
            s.panel.layout(m, s.host.w, s.host.h, u, s.host.insetT, s.host.insetB);
            // the panel in the middle over the selection: at the top or the bottom instead, wherever it covers it less
            const Layout &l = s.ctl.layout();
            const Box b = sel < 0 ? Box{} : m.whole ? l.groupBox(s.schema.controls[sel].group, 1u << s.ctl.context()) : l.controlBox(sel);
            auto covers = [&](const EditorPanel &p) {
                const float ix = std::min(p.frame.x1, b.r) - std::max(p.frame.x0, b.l), iy = std::min(p.frame.y1, b.b) - std::max(p.frame.y0, b.t);
                return ix > 0.0f && iy > 0.0f ? ix * iy : 0.0f;
            };
            if (b.valid && m.place == 0 && covers(s.panel) > 0.0f)
            {
                PanelModel alt = m;
                float best = covers(s.panel);
                for (int place : {1, 2})
                {
                    alt.place = place;
                    EditorPanel p;
                    p.layout(alt, s.host.w, s.host.h, u, s.host.insetT, s.host.insetB);
                    if (const float c = covers(p); c < best)
                    {
                        best = c;
                        s.panel = p;
                    }
                }
            }
        }

        void panelStatus(const std::string &text)
        {
            State &s = S();
            s.panelStatus = text;
            s.panelStatusUntil = nowSeconds() + 2.5;
        }

        // the name field's text kept as the shown slot's name
        void renameCommit()
        {
            State &s = S();
            if (!s.renaming)
                return;
            s.renaming = false;
            if (renameLayout(s.panelShown, s.renameText))
                panelStatus("Named " + layoutName(s.panelShown));
        }

        void panelAction(PanelAct a, int arg)
        {
            State &s = S();
            Settings st = s.settings;
            if (a != PanelAct::Delete)
                s.deleteArmed = false;
            static const char *const ids[] = {"on_foot", "car", "bike", "boat", "aircraft", "menu"};
            switch (a)
            {
            case PanelAct::Context:
            {
                int shown = 0;
                for (const char *id : ids)
                    if (s.schema.context(id) >= 0 && shown++ == arg)
                        setEditorContext(id);
                break;
            }
            case PanelAct::Whole: s.ctl.setEditWhole(!s.ctl.editWhole()); break;
            case PanelAct::SizeDown: s.ctl.setSelectionSize(s.ctl.selectionSize() - 0.05f); break;
            case PanelAct::SizeUp: s.ctl.setSelectionSize(s.ctl.selectionSize() + 0.05f); break;
            case PanelAct::ResetThis: s.ctl.resetSelection(); break;
            case PanelAct::AllSizeDown: st.scale -= 5; setSettings(st); break;
            case PanelAct::AllSizeUp: st.scale += 5; setSettings(st); break;
            case PanelAct::OpacityDown: st.opacity -= 5; setSettings(st); break;
            case PanelAct::OpacityUp: st.opacity += 5; setSettings(st); break;
            case PanelAct::Snap: s.ctl.setSnap(!s.ctl.snap()); break;
            case PanelAct::LayoutPrev: s.panelShown = (s.panelShown + kLayouts - 1) % kLayouts; break;
            case PanelAct::LayoutNext: s.panelShown = (s.panelShown + 1) % kLayouts; break;
            case PanelAct::Load:
                panelStatus(loadLayout(s.panelShown) ? layoutName(s.panelShown) + " loaded" : layoutName(s.panelShown) + " is empty: Save fills it");
                break;
            case PanelAct::Save:
            {
                const int into = layoutIsCustom(s.panelShown) ? s.panelShown : saveLayoutNew();
                if (into >= 0 && (into != s.panelShown || saveLayout(into)))
                {
                    s.panelShown = into;
                    panelStatus("Saved as " + layoutName(into));
                }
                else
                    panelStatus("All " + std::to_string(kMaxSlots) + " slots are used: delete one first");
                break;
            }
            case PanelAct::Delete:
                if (!s.deleteArmed)
                {
                    s.deleteArmed = true; // the second tap does it
                    panelStatus("Tap Delete again to remove " + layoutName(s.panelShown));
                }
                else
                {
                    s.deleteArmed = false;
                    const std::string name = layoutName(s.panelShown);
                    if (deleteLayout(s.panelShown))
                        panelStatus(name + " deleted");
                }
                break;
            case PanelAct::Rename:
                if (layoutIsCustom(s.panelShown) && layoutSaved(s.panelShown))
                {
                    std::snprintf(s.renameText, sizeof s.renameText, "%s", layoutName(s.panelShown).c_str());
                    s.renaming = true;
                    s.renameFocus = true;
                }
                break;
            case PanelAct::RenameOk: renameCommit(); break;
            case PanelAct::RenameCancel: s.renaming = false; break;
            case PanelAct::ResetAll:
                resetLayout();
                panelStatus("Every button back home on this screen");
                break;
            case PanelAct::Move: s.panelModel.place = (s.panelModel.place + 1) % 3; break;
            case PanelAct::Done:
                setEditing(false);
                s.editDone = true;
                break;
            default: break;
            }
            layoutPanel();
        }

        // A finger on the editor's panel (true: the panel's): a tap acts when let go on the item it went down on.
        bool panelFinger(const Finger &f)
        {
            State &s = S();
            if (f.phase == Phase::Down)
            {
                if (s.panelFingerDown || !s.panel.contains(f.x, f.y))
                    return false;
                s.panelFingerDown = true;
                s.panelFinger = f.id;
                s.panelItem = s.panel.hit(f.x, f.y);
                return true;
            }
            if (!s.panelFingerDown || f.id != s.panelFinger)
                return false;
            if (f.phase == Phase::Up || f.phase == Phase::Cancel)
            {
                s.panelFingerDown = false;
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
