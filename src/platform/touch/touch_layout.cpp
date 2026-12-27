// See touch_layout.h.
#include "platform/touch/touch_layout.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <initializer_list>

namespace touch
{
    namespace
    {
        struct NamedBit
        {
            const char *name;
            uint32_t bit;
        };
        constexpr NamedBit kBits[] = {
            {"CROSS", BIT_CROSS}, {"CIRCLE", BIT_CIRCLE}, {"SQUARE", BIT_SQUARE}, {"TRIANGLE", BIT_TRIANGLE},
            {"SELECT", BIT_SELECT}, {"START", BIT_START}, {"L3", BIT_L3}, {"R3", BIT_R3}, {"L1", BIT_L1}, {"R1", BIT_R1},
            {"UP", BIT_UP}, {"DOWN", BIT_DOWN}, {"LEFT", BIT_LEFT}, {"RIGHT", BIT_RIGHT}, {"L2", BIT_L2}, {"R2", BIT_R2},
        };

        // the index of the entry whose id is `id` in a schema list, -1 when there is none
        template <class T> int indexById(const std::vector<T> &list, const std::string &id)
        {
            for (size_t i = 0; i < list.size(); ++i)
                if (list[i].id == id)
                    return static_cast<int>(i);
            return -1;
        }

        // `b` grown to hold the placed control `k` (an empty box becomes k's own)
        Box withControl(const Box &b, const Placed &k)
        {
            const float l = k.cx - k.halfW(), t = k.cy - k.halfH(), r = k.cx + k.halfW(), bo = k.cy + k.halfH();
            return b.valid ? Box{std::min(b.l, l), std::min(b.t, t), std::max(b.r, r), std::max(b.b, bo), true} : Box{l, t, r, bo, true};
        }

        // The keys an object may have: anything else is an error (a typo would silently do nothing otherwise).
        bool onlyKeys(const json::Value &v, std::initializer_list<const char *> keys, const std::string &where, std::string &error)
        {
            for (const auto &kv : v.obj)
            {
                bool known = false;
                for (const char *k : keys)
                    known = known || kv.first == k;
                if (!known)
                {
                    error = where + ": unknown key \"" + kv.first + "\"";
                    return false;
                }
            }
            return true;
        }

        bool readPos(const json::Value *v, Pos &p, const std::string &where, std::string &error)
        {
            if (!v || !v->isArray() || v->arr.size() != 2 || !v->arr[0].isString() || !v->arr[1].isNumber())
            {
                error = where + ": a position is [reference, offset]";
                return false;
            }
            p.ref = v->arr[0].str;
            p.offset = static_cast<float>(v->arr[1].num);
            return true;
        }

        bool edgeX(const std::string &r)
        {
            return r == "left" || r == "right" || r == "center" || r == "bar" || r == "picture_left" || r == "picture_right";
        }
        bool edgeY(const std::string &r) { return r == "top" || r == "bottom" || r == "center" || r == "picture_top" || r == "picture_bottom"; }

        // a position's reference: an edge, or a control laid out before `self` (-1 for a class override: any control)
        bool resolvePos(Pos &p, bool isX, const Schema &s, int self, const std::string &where, std::string &error)
        {
            if (isX ? edgeX(p.ref) : edgeY(p.ref))
                return true;
            p.control = s.control(p.ref);
            if (p.control < 0 || (self >= 0 && p.control >= self))
                return error = where + ": unknown reference \"" + p.ref + "\" (an edge or an earlier control)", false;
            return true;
        }
    }

    uint32_t padBit(const std::string &name)
    {
        for (const NamedBit &b : kBits)
            if (name == b.name)
                return b.bit;
        return 0;
    }

    const char *padBitName(uint32_t bit)
    {
        for (const NamedBit &b : kBits)
            if (bit == b.bit)
                return b.name;
        return "";
    }

    const char *extraId(Extra e)
    {
        static const char *const ids[] = {"sprint_toggle", "accelerator_lock", "look_latch", "double_tap_fire", "two_finger_aim", "weapon_swipe", "remap", "quick_buttons", "fast_button", "pedals", "button_opacity", "look_stick", "vehicle_stunts"};
        static_assert(sizeof ids / sizeof *ids == static_cast<size_t>(Extra::Count));
        const int i = static_cast<int>(e);
        return i >= 0 && i < static_cast<int>(Extra::Count) ? ids[i] : "";
    }

    uint64_t withRemap(uint64_t map, int index, int to)
    {
        const int shift = 4 * index;
        return (map & ~(15ull << shift)) | static_cast<uint64_t>(to & 15) << shift;
    }

    uint64_t cleanRemap(uint64_t map)
    {
        uint64_t out = kRemapNone;
        for (int from : kRemapButtons)
            for (int to : kRemapButtons)
                if (remapped(map, from) == to)
                    out = withRemap(out, from, to);
        return out;
    }

    uint32_t remapBits(uint64_t map, uint32_t bits)
    {
        if (map == kRemapNone)
            return bits;
        uint32_t out = 0;
        for (int i = 0; i < 16; ++i)
            if (bits & (i == 14 ? BIT_L2 : i == 15 ? BIT_R2 : 1u << i))
            {
                const int to = remapped(map, i);
                out |= to == 14 ? BIT_L2 : to == 15 ? BIT_R2 : 1u << to;
            }
        return out;
    }

    Glyph controlGlyph(uint32_t bits, bool stick)
    {
        if (stick)
            return Glyph::Stick;
        if (bits & (BIT_UP | BIT_DOWN | BIT_LEFT | BIT_RIGHT))
            return Glyph::Dpad;
        switch (bits)
        {
        case BIT_TRIANGLE: return Glyph::Triangle;
        case BIT_CIRCLE: return Glyph::Circle;
        case BIT_CROSS: return Glyph::Cross;
        case BIT_SQUARE: return Glyph::Square;
        case BIT_L1: return Glyph::L1;
        case BIT_L2: return Glyph::L2;
        case BIT_R1: return Glyph::R1;
        case BIT_R2: return Glyph::R2;
        case BIT_L3: return Glyph::L3;
        case BIT_R3: return Glyph::R3;
        case BIT_L2 | BIT_R2: return Glyph::L2R2;
        case BIT_START: return Glyph::Start;
        case BIT_SELECT: return Glyph::Select;
        default: return Glyph::None;
        }
    }

    const char *controlGlyphName(Glyph g)
    {
        static const char *const names[] = {"", "TRIANGLE", "CIRCLE", "CROSS", "SQUARE", "L1", "L2", "R1", "R2", "L3", "R3", "L2+R2", "DPAD",
                                            "START", "SELECT", "STICK"};
        const int i = static_cast<int>(g);
        return i >= 0 && i < static_cast<int>(sizeof names / sizeof *names) ? names[i] : "";
    }

    const std::string &ControlSpec::iconIn(int context) const
    {
        if (context >= 0 && context < static_cast<int>(contextIcons.size()) && !contextIcons[context].empty())
            return contextIcons[context];
        const std::string &name = labelIn(context);
        return icon.empty() || &name != &label ? name : icon; // a context's own label comes before the control's icon
    }

    const std::string &ControlSpec::labelIn(int context) const
    {
        if (context >= 0 && context < static_cast<int>(contextLabels.size()) && !contextLabels[context].empty())
            return contextLabels[context];
        return label;
    }

    int Schema::context(const std::string &id) const { return indexById(contexts, id); }
    int Schema::control(const std::string &id) const { return indexById(controls, id); }
    int Schema::group(const std::string &id) const { return indexById(groups, id); }
    int Schema::screenClass(const std::string &id) const { return indexById(classes, id); }

    int Schema::classFor(float w, float h, float u) const
    {
        if (classes.empty() || w <= 0.0f || h <= 0.0f)
            return -1;
        const float aspect = w / h, shortIn = std::min(w, h) / std::max(0.01f, u) / 135.0f;
        for (size_t i = 0; i < classes.size(); ++i)
        {
            const ScreenClassSpec &c = classes[i];
            if ((c.maxShortIn <= 0.0f || shortIn <= c.maxShortIn) && aspect >= c.minAspect && aspect < c.maxAspect)
                return static_cast<int>(i);
        }
        return static_cast<int>(classes.size()) - 1;
    }

    void Edits::fit(const Schema &s)
    {
        groups.resize(s.groups.size());
        controls.resize(s.controls.size());
        tops.resize(s.top.size());
    }

    float Edits::opacityOf(const Schema &s, size_t control) const
    {
        const float own = control < controls.size() ? controls[control].opacity : 1.0f;
        const int g = control < s.controls.size() ? s.controls[control].group : -1;
        return own * (g >= 0 && g < static_cast<int>(groups.size()) ? groups[g].opacity : 1.0f);
    }

    bool Edits::empty() const
    {
        for (const std::vector<Adjust> *l : {&groups, &controls, &tops})
            for (const Adjust &a : *l)
                if (!a.isDefault())
                    return false;
        return true;
    }

    void setFold(Screen &s, bool vertical, float gap)
    {
        const float g = std::max(0.0f, gap) * 0.5f;
        if (vertical)
            s.foldL = s.w / 2.0f - g, s.foldR = s.w / 2.0f + g, s.foldT = 0.0f, s.foldB = s.h;
        else
            s.foldL = 0.0f, s.foldR = s.w, s.foldT = s.h / 2.0f - g, s.foldB = s.h / 2.0f + g;
    }

    int Schema::topButton(const std::string &id) const { return indexById(top, id); }

    bool Schema::load(const std::string &text, std::string &error)
    {
        *this = Schema{};
        json::Value root;
        if (!json::parse(text, root, error))
            return false;
        if (!root.isObject())
            return error = "the layout is not an object", false;
        if (!onlyKeys(root, {"schema", "version", "fit_height", "margin", "slop", "hinge_margin", "edge_margin", "corner_radius", "defaults", "contexts", "context_sets",
                             "groups", "top_row", "controls", "screen_classes", "extras"},
                      "layout", error))
            return false;
        if (root.string("schema") != "sa-touch-layout")
            return error = "not a touch layout (\"schema\": \"sa-touch-layout\")", false;
        version = static_cast<int>(root.number("version", 0));
        if (version < 1 || version > kLayoutVersion)
            return error = "layout version " + std::to_string(version) + " is not supported (1 to " + std::to_string(kLayoutVersion) + ")", false;
        if (version == 1 && root.find("screen_classes"))
            return error = "screen_classes need layout version 2", false;
        fitHeight = static_cast<float>(root.number("fit_height", fitHeight));
        margin = static_cast<float>(root.number("margin", margin));
        slop = static_cast<float>(root.number("slop", slop));
        hingeMargin = static_cast<float>(root.number("hinge_margin", hingeMargin));
        edgeMargin = static_cast<float>(root.number("edge_margin", edgeMargin));
        cornerRadius = static_cast<float>(root.number("corner_radius", cornerRadius));

        if (const json::Value *d = root.find("defaults"))
        {
            if (!onlyKeys(*d, {"mode", "scale", "opacity", "hand", "haptics"}, "defaults", error))
                return false;
            const std::string mode = d->string("mode", "auto");
            defaults.mode = mode == "on" ? 1 : mode == "off" ? 2 : 0;
            defaults.scale = static_cast<int>(d->number("scale", defaults.scale));
            defaults.opacity = static_cast<int>(d->number("opacity", defaults.opacity));
            defaults.leftHanded = d->string("hand", "right") == "left";
            defaults.haptics = d->boolean("haptics", true);
        }

        auto extraOf = [](const std::string &id) {
            for (int e = 0; e < static_cast<int>(Extra::Count); ++e)
                if (id == extraId(static_cast<Extra>(e)))
                    return e;
            return -1;
        };
        if (const json::Value *x = root.find("extras"))
        {
            if (!x->isObject())
                return error = "extras: {name: on by default}", false;
            for (const auto &kv : x->obj)
            {
                const int e = extraOf(kv.first);
                if (e < 0)
                    return error = "extras: unknown \"" + kv.first + "\"", false;
                extras |= 1u << e;
                if (x->boolean(kv.first, false))
                    extrasOn |= 1u << e;
            }
        }

        const json::Value *ctxs = root.find("contexts");
        if (!ctxs || !ctxs->isArray() || ctxs->arr.empty() || ctxs->arr.size() > 32)
            return error = "contexts: a list of 1..32", false;
        for (const json::Value &c : ctxs->arr)
        {
            if (!onlyKeys(c, {"id", "name", "stick", "look", "symbols", "flick", "always"}, "context", error))
                return false;
            ContextSpec s;
            s.id = c.string("id");
            s.name = c.string("name", s.id);
            s.stick = c.boolean("stick", false);
            s.look = c.boolean("look", false);
            s.symbols = c.boolean("symbols", false);
            s.flick = c.boolean("flick", false);
            s.always = c.boolean("always", false);
            if (s.id.empty() || context(s.id) >= 0)
                return error = "context \"" + s.id + "\": empty or twice", false;
            contexts.push_back(s);
        }
        // named sets of contexts ("vehicle"), for "when" and "labels"
        std::vector<std::pair<std::string, uint32_t>> sets;
        if (const json::Value *cs = root.find("context_sets"))
            for (const auto &kv : cs->obj)
            {
                uint32_t mask = 0;
                for (const json::Value &n : kv.second.arr)
                {
                    const int c = context(n.str);
                    if (c < 0)
                        return error = "context_sets." + kv.first + ": unknown context \"" + n.str + "\"", false;
                    mask |= 1u << c;
                }
                sets.emplace_back(kv.first, mask);
            }
        auto contextMask = [&](const std::string &name) -> uint32_t {
            const int c = context(name);
            if (c >= 0)
                return 1u << c;
            for (const auto &s : sets)
                if (s.first == name)
                    return s.second;
            return 0;
        };

        const json::Value *gs = root.find("groups");
        if (!gs || !gs->isArray())
            return error = "groups: a list", false;
        for (const json::Value &g : gs->arr)
        {
            if (!onlyKeys(g, {"id", "name"}, "group", error))
                return false;
            GroupSpec s{g.string("id"), g.string("name", g.string("id"))};
            if (s.id.empty() || group(s.id) >= 0)
                return error = "group \"" + s.id + "\": empty or twice", false;
            groups.push_back(s);
        }

        if (const json::Value *t = root.find("top_row"))
        {
            if (!onlyKeys(*t, {"half_w", "half_h", "top", "gap", "buttons"}, "top_row", error))
                return false;
            topHalfW = static_cast<float>(t->number("half_w", topHalfW));
            topHalfH = static_cast<float>(t->number("half_h", topHalfH));
            topTop = static_cast<float>(t->number("top", topTop));
            topGap = static_cast<float>(t->number("gap", topGap));
            if (const json::Value *bs = t->find("buttons"))
                for (const json::Value &b : bs->arr)
                {
                    if (!onlyKeys(b, {"id", "action", "hold", "not_in", "extra"}, "top_row button", error))
                        return false;
                    TopButtonSpec s;
                    s.id = b.string("id");
                    const std::string a = b.string("action");
                    s.action = a == "toggle_controls" ? TopAction::ToggleControls
                               : a == "settings_menu" ? TopAction::SettingsMenu
                               : a == "trainer"       ? TopAction::Trainer
                               : a == "edit_layout"   ? TopAction::EditLayout
                               : a == "multiplayer"   ? TopAction::Multiplayer
                               : a == "quick_save"    ? TopAction::QuickSave
                               : a == "quick_load"    ? TopAction::QuickLoad
                               : a == "fast_forward"  ? TopAction::FastForward
                                                      : TopAction::None;
                    if (!a.empty() && s.action == TopAction::None)
                        return error = "top_row button \"" + s.id + "\": unknown action \"" + a + "\"", false;
                    if (b.find("hold") && !(s.hold = padBit(b.string("hold"))))
                        return error = "top_row button \"" + s.id + "\": unknown button", false;
                    if (const std::string x = b.string("extra"); !x.empty() && ((s.extra = extraOf(x)) < 0 || !(extras >> s.extra & 1u)))
                        return error = "top_row button \"" + s.id + "\": \"" + x + "\" is not one of the layout's extras", false;
                    if (s.id.empty() || topButton(s.id) >= 0)
                        return error = "top_row button \"" + s.id + "\": empty or twice", false;
                    if (const json::Value *n = b.find("not_in"))
                        for (const json::Value &c : n->arr)
                        {
                            const uint32_t mask = contextMask(c.str);
                            if (!mask)
                                return error = "top_row button \"" + s.id + "\": unknown context \"" + c.str + "\"", false;
                            s.notIn |= mask;
                        }
                    top.push_back(s);
                }
        }

        const json::Value *ks = root.find("controls");
        if (!ks || !ks->isArray() || ks->arr.empty())
            return error = "controls: a list", false;
        for (const json::Value &k : ks->arr)
        {
            ControlSpec c;
            c.id = k.string("id");
            const std::string where = "control \"" + c.id + "\"";
            if (!onlyKeys(k, {"id", "shape", "size", "buttons", "when", "side", "group", "label", "labels", "icon", "icons", "weapon", "latch", "symbol", "word",
                              "half", "clear_above", "arrow", "accent", "cluster", "x", "y", "modern", "pedals", "extra", "until", "stick_y", "remap"},
                          where, error))
                return false;
            if (c.id.empty() || control(c.id) >= 0)
                return error = where + ": empty or twice", false;
            const std::string shape = k.string("shape");
            // [sa] TOUCHNEON: version 3 has no pedals (a vehicle uses the PS2 face buttons); an older file's pedal is a disc
            if (shape == "pedal" && version >= 3)
                return error = where + ": the \"pedal\" shape was removed in layout version 3 (use a \"disc\" face button)", false;
            c.shape = shape == "disc" || shape == "pedal" ? Shape::Disc
                      : shape == "pill"                   ? Shape::Pill
                      : shape == "stick"                  ? Shape::Stick
                      : shape == "dpad"                   ? Shape::Dpad
                                                          : static_cast<Shape>(-1);
            if (static_cast<int>(c.shape) < 0)
                return error = where + ": unknown shape \"" + shape + "\"", false;
            c.size = static_cast<float>(k.number("size", 0.0));
            if (!(c.size > 0.0f))
                return error = where + ": size must be > 0", false;
            if (const json::Value *b = k.find("buttons"))
                for (const json::Value &n : b->arr)
                {
                    const uint32_t bit = padBit(n.str);
                    if (!bit)
                        return error = where + ": unknown button \"" + n.str + "\"", false;
                    c.bits |= bit;
                }
            c.stickY = static_cast<int>(k.number("stick_y", 0));
            if (k.number("stick_y", 0) != c.stickY || c.stickY < -1 || c.stickY > 1)
                return error = where + ": stick_y must be -1, 0 or 1", false;
            c.remap = k.boolean("remap", true);
            if (c.shape != Shape::Stick && !c.bits && !c.stickY)
                return error = where + ": no buttons", false;
            const json::Value *w = k.find("when");
            if (!w || !w->isArray() || w->arr.empty())
                return error = where + ": \"when\" lists its contexts", false;
            for (const json::Value &n : w->arr)
            {
                const uint32_t m = contextMask(n.str);
                if (!m)
                    return error = where + ": unknown context \"" + n.str + "\"", false;
                c.when |= m;
            }
            const std::string side = k.string("side", "left");
            if (side != "left" && side != "right")
                return error = where + ": side is left or right", false;
            c.side = side == "right" ? 1 : 0;
            c.group = group(k.string("group"));
            if (c.group < 0)
                return error = where + ": unknown group \"" + k.string("group") + "\"", false;
            c.label = k.string("label");
            c.icon = k.string("icon");
            c.weapon = k.boolean("weapon", false);
            for (const auto &[key, perContext] : {std::pair{"labels", &c.contextLabels}, std::pair{"icons", &c.contextIcons}})
            {
                perContext->assign(contexts.size(), "");
                const json::Value *ls = k.find(key);
                if (!ls)
                    continue;
                for (const auto &kv : ls->obj)
                {
                    const uint32_t m = contextMask(kv.first);
                    if (!m)
                        return error = where + ": " + key + " for unknown context \"" + kv.first + "\"", false;
                    for (size_t ci = 0; ci < contexts.size(); ++ci)
                        if (m >> ci & 1u)
                            (*perContext)[ci] = kv.second.str;
                }
            }
            c.latch = k.boolean("latch", false);
            if (const std::string x = k.string("extra"); !x.empty())
            {
                c.extra = extraOf(x);
                if (c.extra < 0 || !(extras >> c.extra & 1u))
                    return error = where + ": \"" + x + "\" is not one of the layout's extras", false;
            }
            if (const json::Value *un = k.find("until"))
                for (const json::Value &n : un->arr)
                {
                    const uint32_t bit = padBit(n.str);
                    if (!bit)
                        return error = where + ": unknown button \"" + n.str + "\"", false;
                    c.until |= bit;
                }
            c.symbol = k.boolean("symbol", false);
            c.word = k.boolean("word", false);
            c.half = k.boolean("half", false);
            c.clearAbove = k.boolean("clear_above", false);
            const std::string arrow = k.string("arrow");
            c.arrow = arrow == "left" ? -1 : arrow == "right" ? 1 : 0;
            const std::string accent = k.string("accent");
            c.accent = accent == "green" ? 0 : accent == "orange" ? 1 : -1;
            c.cluster = k.string("cluster");
            if (!readPos(k.find("x"), c.x, where + " x", error) || !readPos(k.find("y"), c.y, where + " y", error))
                return false;
            if (const json::Value *mv = k.find("modern"))
            {
                if (!onlyKeys(*mv, {"size", "x", "y"}, where + " modern", error) || !readPos(mv->find("x"), c.modernX, where + " modern x", error) ||
                    !readPos(mv->find("y"), c.modernY, where + " modern y", error))
                    return false;
                c.hasModern = true;
                c.modernSize = static_cast<float>(mv->number("size", c.size));
            }
            if (const json::Value *pv = k.find("pedals"))
            {
                if (!(extras & extraBit(Extra::Pedals)))
                    return error = where + ": \"pedals\" is not one of the layout's extras", false;
                if (!onlyKeys(*pv, {"shape", "size", "x", "y"}, where + " pedals", error) || !readPos(pv->find("x"), c.pedalsX, where + " pedals x", error) ||
                    !readPos(pv->find("y"), c.pedalsY, where + " pedals y", error))
                    return false;
                const std::string as = pv->string("shape");
                if (!as.empty() && as != "pedal")
                    return error = where + " pedals: the shape is \"pedal\" or the control's own", false;
                c.hasPedals = true;
                c.pedalsShape = as == "pedal" ? Shape::Pedal : c.shape;
                c.pedalsSize = static_cast<float>(pv->number("size", c.size));
            }
            const int self = static_cast<int>(controls.size()); // an earlier control only: laid out in order
            controls.push_back(c);
            if (c.hasModern && (!resolvePos(controls.back().modernX, true, *this, self, where, error) ||
                                !resolvePos(controls.back().modernY, false, *this, self, where, error)))
                return false;
            if (c.hasPedals && (!resolvePos(controls.back().pedalsX, true, *this, self, where, error) || !resolvePos(controls.back().pedalsY, false, *this, self, where, error)))
                return false;
            if (!resolvePos(controls.back().x, true, *this, self, where, error) || !resolvePos(controls.back().y, false, *this, self, where, error))
                return false;
        }
        // a cluster's members follow each other (it is clamped once its last member is placed)
        for (size_t i = 0; i < controls.size(); ++i)
            for (size_t j = i + 2; j < controls.size() && !controls[i].cluster.empty(); ++j)
                if (controls[j].cluster == controls[i].cluster && controls[j - 1].cluster != controls[i].cluster)
                    return error = "cluster \"" + controls[i].cluster + "\": its controls must follow each other", false;

        // screen classes: [{"id", "name", "min_aspect", "max_aspect", "max_short_in", "fit_height", "controls": {ID: {"size",
        // "x", "y"}}}], the first that matches a screen wins
        if (const json::Value *cl = root.find("screen_classes"))
        {
            if (!cl->isArray() || cl->arr.size() > 16)
                return error = "screen_classes: a list of up to 16", false;
            for (const json::Value &c : cl->arr)
            {
                ScreenClassSpec sc;
                sc.id = c.string("id");
                const std::string where = "screen class \"" + sc.id + "\"";
                if (!onlyKeys(c, {"id", "name", "min_aspect", "max_aspect", "max_short_in", "fit_height", "fit_width", "controls"}, where, error))
                    return false;
                if (sc.id.empty() || screenClass(sc.id) >= 0)
                    return error = where + ": empty or twice", false;
                sc.name = c.string("name", sc.id);
                sc.minAspect = static_cast<float>(c.number("min_aspect", 0.0));
                sc.maxAspect = static_cast<float>(c.number("max_aspect", 1e9));
                sc.maxShortIn = static_cast<float>(c.number("max_short_in", 0.0));
                sc.fitHeight = static_cast<float>(c.number("fit_height", 0.0));
                sc.fitWidth = static_cast<float>(c.number("fit_width", 0.0));
                if (const json::Value *ks = c.find("controls"))
                    for (const auto &kv : ks->obj)
                    {
                        const std::string w2 = where + " control \"" + kv.first + "\"";
                        ScreenClassSpec::Override o;
                        o.control = control(kv.first);
                        if (o.control < 0)
                            return error = w2 + ": unknown control", false;
                        if (!onlyKeys(kv.second, {"size", "x", "y"}, w2, error))
                            return false;
                        if (const json::Value *v = kv.second.find("size"))
                        {
                            o.hasSize = true;
                            o.size = static_cast<float>(v->num);
                            if (!(o.size > 0.0f))
                                return error = w2 + ": size must be > 0", false;
                        }
                        if (kv.second.find("x"))
                        {
                            o.hasX = true;
                            if (!readPos(kv.second.find("x"), o.x, w2 + " x", error) || !resolvePos(o.x, true, *this, o.control, w2, error))
                                return false;
                        }
                        if (kv.second.find("y"))
                        {
                            o.hasY = true;
                            if (!readPos(kv.second.find("y"), o.y, w2 + " y", error) || !resolvePos(o.y, false, *this, o.control, w2, error))
                                return false;
                        }
                        sc.overrides.push_back(o);
                    }
                classes.push_back(sc);
            }
        }
        return true;
    }

    // ------------------------------------------------------------------------------------------------------ layout

    void Layout::compute(const Schema &s, const Screen &sc, const std::vector<float> &offsets)
    {
        Edits e;
        e.fit(s);
        for (size_t g = 0; g < e.groups.size() && 2 * g + 1 < offsets.size(); ++g)
        {
            e.groups[g].dx = offsets[2 * g];
            e.groups[g].dy = offsets[2 * g + 1];
        }
        compute(s, sc, e);
    }

    void Layout::compute(const Schema &s, const Screen &sc, const Edits &editsIn)
    {
        schema = &s;
        screen = sc;
        Edits edits = editsIn;
        edits.fit(s);
        const float w = sc.w, h = sc.h, u = std::max(0.01f, sc.u);
        screenClass = sc.screenClass >= 0 && sc.screenClass < static_cast<int>(s.classes.size()) ? sc.screenClass : s.classFor(w, h, u);
        const ScreenClassSpec *cls = screenClass >= 0 ? &s.classes[screenClass] : nullptr;
        // the left-handed preset: laid out with the insets swapped, then mirrored
        const float inL = sc.leftHanded ? sc.insetR : sc.insetL, inR = sc.leftHanded ? sc.insetL : sc.insetR;
        const float fitH = cls && cls->fitHeight > 0.0f ? cls->fitHeight : s.fitHeight;
        // [sa] TOUCHGAP: fitted to the height the insets leave (not the whole screen): the clusters are kept inside the safe
        // area one by one, so a layout sized for the whole height squeezed into a shorter safe area ran into itself (L1 / L2
        // into the stick, R2 into Triangle on a phone whose system reported big top and bottom insets).
        // (Screen::oldInsets: the whole screen, as before)
        const float useH = sc.oldInsets ? h : std::max(1.0f, h - sc.insetT - sc.insetB);
        const float useW = sc.oldInsets ? w : std::max(1.0f, w - sc.insetL - sc.insetR);
        float fit = std::min(1.0f, useH / u / std::max(1.0f, fitH));
        if (cls && cls->fitWidth > 0.0f) // a narrow class: scaled down to its width as well
            fit = std::min(fit, useW / u / cls->fitWidth);
        d = u * sc.scale * fit;
        const float k = std::min(1.0f, fit + 0.2f);
        const float m = s.margin * u * k;
        const float cornerR = sc.touch ? (sc.cornerR > 0.0f ? sc.cornerR : s.cornerRadius * u * k) : 0.0f;
        // an edge's margin: the plain margin past the inset; [sa] a phone's edge also at least edgeMargin from the screen's
        // edge (the back gesture, the thumb's rest). TOUCHGAP: the larger of the two, not their sum, so a side with a cutout
        // is not pushed in twice and both clusters sit about as far from their edges.
        const float em = s.edgeMargin * u * k;
        auto edge = [&](float inset) {
            if (!sc.touch)
                return inset + m;
            return sc.oldInsets ? inset + std::max(m, em) : std::max(inset + m, em);
        };
        safeL = edge(inL);
        safeT = edge(sc.insetT);
        safeR = w - edge(inR);
        safeB = h - edge(sc.insetB);
        // the Debug button: a top corner of the safe area, below the pill the corner holds (the weapon and look buttons reach
        // 34 units down from the safe area's top). The side that has no LOOK_BACK_CAR under its pill: the left, and the right
        // when left-handed (everything is mirrored then).
        debugR = 9.0f * d;
        debugX = sc.leftHanded ? w - safeL - debugR : safeL + debugR;
        debugY = safeT + 47.5f * d;
        // the game's picture: given by the platform, or 4:3 in the middle
        if (sc.picR > sc.picL && sc.picB > sc.picT)
        {
            picL = sc.picL;
            picR = sc.picR;
            picT = sc.picT;
            picB = sc.picB;
        }
        else
        {
            const float pw = std::min(w, h * 4.0f / 3.0f), ph = pw * 3.0f / 4.0f;
            picL = (w - pw) / 2.0f;
            picR = picL + pw;
            picT = (h - ph) / 2.0f;
            picB = picT + ph;
        }
        // picture edges and bars in the unmirrored layout (the left-handed mirror comes after)
        const float upL = sc.leftHanded ? w - picR : picL, upR = sc.leftHanded ? w - picL : picR;
        const float barL = std::max(0.0f, upL), barR = std::max(0.0f, w - upR);

        // the top-centre row: its own size (u and its own setting, not the Size setting); split around a fold down the middle
        topHalfH = s.topHalfH * u * sc.topScale;
        topHalfW = s.topHalfW * u * sc.topScale;
        topY = sc.insetT + s.topTop * u + topHalfH;
        const float step = 2.0f * topHalfW + s.topGap * u * sc.topScale;
        tops.assign(s.top.size(), Placed{});
        off.assign(s.controls.size(), false);
        topsOff.assign(s.top.size(), false);
        for (size_t i = 0; i < off.size(); ++i)
            off[i] = edits.controls[i].off || (s.controls[i].extra == static_cast<int>(Extra::VehicleStunts) && !(sc.extras & extraBit(Extra::VehicleStunts)));
        const auto guest = [&](size_t i) { return s.top[i].action == TopAction::Multiplayer; }; // comes and goes while somebody plays
        const auto noButton = [&](size_t i) {
            return (sc.noTrainer && s.top[i].action == TopAction::Trainer) || (sc.noMultiplayer && guest(i)) || (s.top[i].extra >= 0 && !(sc.extras >> s.top[i].extra & 1u));
        };
        size_t inRow[2] = {}, placed[2] = {}; // the row is centred without the guest; [stories] an extra's buttons are a second row under it
        for (size_t i = 0; i < tops.size(); ++i)
            inRow[s.top[i].extra >= 0] += !noButton(i) && !guest(i);
        const bool foldDown = sc.hasFold() && !sc.foldFlat && sc.foldB - sc.foldT > sc.foldR - sc.foldL && sc.foldL < w / 2.0f && sc.foldR > w / 2.0f;
        for (size_t i = 0; i < tops.size(); ++i)
        {
            Placed &k = tops[i];
            const Adjust &a = edits.tops[i];
            topsOff[i] = a.off || noButton(i);
            k.shape = Shape::Pill;
            k.r = topHalfW * std::clamp(a.size, 0.5f, 2.0f);
            if (noButton(i))
                continue;
            const bool second = s.top[i].extra >= 0;
            const size_t nTop = inRow[second], at = placed[second]++;
            float x = w / 2.0f + (static_cast<float>(at) - (static_cast<float>(nTop) - 1.0f) / 2.0f) * step;
            if (foldDown) // the first half left of the fold, the rest right of it
            {
                const size_t leftN = (nTop + 1) / 2;
                const float gap = (sc.foldR - sc.foldL) / 2.0f + s.hingeMargin * u;
                x = at < leftN ? w / 2.0f - gap - topHalfW - static_cast<float>(leftN - 1 - at) * step
                               : w / 2.0f + gap + topHalfW + static_cast<float>(at - leftN) * step;
            }
            const float rowY = second ? topY + 2.0f * topHalfH + s.topGap * u * sc.topScale : topY;
            k.cx = std::clamp(x + a.dx * d, sc.insetL + k.halfW(), std::max(sc.insetL + k.halfW(), w - sc.insetR - k.halfW()));
            k.cy = std::clamp(rowY + a.dy * d, sc.insetT + k.halfH(), std::max(sc.insetT + k.halfH(), h - sc.insetB - k.halfH()));
        }

        controls.assign(s.controls.size(), Placed{});
        auto clamp = [&](size_t first, size_t last) { // controls first..last as one block
            Box b;
            for (size_t i = first; i <= last; ++i)
            {
                b = withControl(b, controls[i]);
            }
            float dx = 0.0f, dy = 0.0f;
            if (s.controls[first].half) // its half first, the safe area wins
            {
                if (s.controls[first].side == 0 && b.r > w / 2.0f)
                    dx = w / 2.0f - b.r;
                if (s.controls[first].side == 1 && b.l < w / 2.0f)
                    dx = w / 2.0f - b.l;
            }
            if (b.l + dx < safeL)
                dx = safeL - b.l;
            else if (b.r + dx > safeR)
                dx = safeR - b.r;
            if (b.t < safeT)
                dy = safeT - b.t;
            else if (b.b > safeB)
                dy = safeB - b.b;
            for (size_t i = first; i <= last; ++i)
            {
                controls[i].cx += dx;
                controls[i].cy += dy;
            }
        };
        // this class's changes to a control
        auto overrideOf = [&](size_t i) -> const ScreenClassSpec::Override * {
            if (cls)
                for (const ScreenClassSpec::Override &o : cls->overrides)
                    if (o.control == static_cast<int>(i))
                        return &o;
            return nullptr;
        };
        size_t clusterStart = 0;
        for (size_t i = 0; i < s.controls.size(); ++i)
        {
            const ControlSpec &c = s.controls[i];
            const ScreenClassSpec::Override *o = overrideOf(i);
            const bool pedals = c.hasPedals && (sc.extras & extraBit(Extra::Pedals)), modern = sc.modern && c.hasModern;
            const Pos &px = pedals ? c.pedalsX : o && o->hasX ? o->x : modern ? c.modernX : c.x, &py = pedals ? c.pedalsY : o && o->hasY ? o->y : modern ? c.modernY : c.y;
            Placed &k = controls[i];
            k.shape = pedals ? c.pedalsShape : c.shape;
            k.side = c.side;
            k.r = (pedals ? c.pedalsSize : o && o->hasSize ? o->size : modern ? c.modernSize : c.size) * d * std::clamp(edits.controls[i].size, 0.3f, 3.0f);
            const float ox = px.offset * d, oy = py.offset * d;
            if (px.control >= 0)
                k.cx = controls[px.control].cx + ox;
            else if (px.ref == "left")
                k.cx = safeL + ox;
            else if (px.ref == "right")
                k.cx = safeR + ox;
            else if (px.ref == "center")
                k.cx = w / 2.0f + ox;
            else if (px.ref == "picture_left")
                k.cx = upL + ox;
            else if (px.ref == "picture_right")
                k.cx = upR + ox;
            else // bar
                k.cx = (c.side == 0 ? barL / 2.0f : w - barR / 2.0f) + ox;
            if (py.control >= 0)
                k.cy = controls[py.control].cy + oy;
            else if (py.ref == "top")
                k.cy = safeT + oy;
            else if (py.ref == "bottom")
                k.cy = safeB + oy;
            else if (py.ref == "picture_top")
                k.cy = picT + oy;
            else if (py.ref == "picture_bottom")
                k.cy = std::min(picB, safeB - 286.0f * d) + oy; // a picture that reaches far down: still above the stick and the face buttons
            else
                k.cy = h / 2.0f + oy;
            if (c.cluster.empty() || i == 0 || s.controls[i - 1].cluster != c.cluster)
                clusterStart = i;
            const bool lastOfCluster = i + 1 == s.controls.size() || c.cluster.empty() || s.controls[i + 1].cluster != c.cluster;
            if (lastOfCluster && (!c.cluster.empty() || c.half)) // a single control is kept in with its group (below)
                clamp(clusterStart, i);
        }
        if (sc.leftHanded)
        {
            // mirrored; a cluster moves across as a block (the PS2 diamond keeps Square on the left, Circle on the right)
            std::vector<float> shift(controls.size(), 0.0f);
            for (size_t i = 0; i < controls.size(); ++i)
            {
                const std::string &cl = s.controls[i].cluster;
                if (cl.empty())
                {
                    shift[i] = w - 2.0f * controls[i].cx; // x -> w - x
                    continue;
                }
                float lo = FLT_MAX, hi = -FLT_MAX;
                for (size_t j = 0; j < controls.size(); ++j)
                    if (s.controls[j].cluster == cl)
                    {
                        lo = std::min(lo, controls[j].cx);
                        hi = std::max(hi, controls[j].cx);
                    }
                shift[i] = w - (lo + hi); // the cluster's centre c -> w - c
            }
            for (size_t i = 0; i < controls.size(); ++i)
            {
                controls[i].cx += shift[i];
                controls[i].side = 1 - controls[i].side;
            }
            const float l = safeL, r = safeR;
            safeL = w - r;
            safeR = w - l;
        }

        // the editor's moves of single controls, each kept in the safe area
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const Adjust &a = edits.controls[i];
            if (a.dx == 0.0f && a.dy == 0.0f)
                continue;
            Placed &k = controls[i];
            k.cx = std::clamp(k.cx + a.dx * d, safeL + k.halfW(), std::max(safeL + k.halfW(), safeR - k.halfW()));
            k.cy = std::clamp(k.cy + a.dy * d, safeT + k.halfH(), std::max(safeT + k.halfH(), safeB - k.halfH()));
        }

        // the groups: resized about their middle, then moved; each kept inside the safe area as a whole (moved or not):
        // first home (a group past an edge comes back in whole), then the moves from there
        auto shiftGroup = [&](size_t g, float dx, float dy) {
            for (size_t i = 0; i < controls.size(); ++i)
                if (s.controls[i].group == static_cast<int>(g))
                {
                    controls[i].cx += dx;
                    controls[i].cy += dy;
                }
        };
        for (size_t g = 0; g < s.groups.size(); ++g)
        {
            float gs = std::clamp(edits.groups[g].size, 0.3f, 3.0f);
            if (gs == 1.0f)
                continue;
            const Box b = groupBox(static_cast<int>(g), 0);
            if (!b.valid)
                continue;
            if (gs > 1.0f) // never larger than the safe area holds
                gs = std::max(1.0f, std::min({gs, (safeR - safeL) / std::max(1.0f, b.r - b.l), (safeB - safeT) / std::max(1.0f, b.b - b.t)}));
            const float mx = (b.l + b.r) / 2.0f, my = (b.t + b.b) / 2.0f;
            for (size_t i = 0; i < controls.size(); ++i)
                if (s.controls[i].group == static_cast<int>(g))
                {
                    controls[i].cx = mx + (controls[i].cx - mx) * gs;
                    controls[i].cy = my + (controls[i].cy - my) * gs;
                    controls[i].r *= gs;
                }
        }
        // [sa] How far a group must move in (dx, dy) so no control of it is under a rounded corner: a control's round end must
        // lie inside the circle of the corner's radius, as a coin pushed into the corner of a rounded tray.
        auto cornerPush = [&](size_t g, float &outX, float &outY) {
            const float R = cornerR;
            for (size_t i = 0; i < controls.size(); ++i)
            {
                if (s.controls[i].group != static_cast<int>(g))
                    continue;
                const Placed &k = controls[i];
                const float rho = std::min(k.halfW(), k.halfH());
                const float ex = k.halfW() - rho, ey = k.halfH() - rho; // a pill's straight part
                for (int cxn = 0; cxn < 2; ++cxn)
                    for (int cyn = 0; cyn < 2; ++cyn)
                    {
                        // the end of the control nearest this corner, as a distance from the corner
                        float qx = cxn == 0 ? k.cx - ex : w - (k.cx + ex), qy = cyn == 0 ? k.cy - ey : h - (k.cy + ey);
                        qx += outX * (cxn == 0 ? 1.0f : -1.0f);
                        qy += outY * (cyn == 0 ? 1.0f : -1.0f);
                        if (qx >= R || qy >= R)
                            continue;
                        const float vx = R - qx, vy = R - qy, dist = std::sqrt(vx * vx + vy * vy), fit = R - rho;
                        if (dist <= fit || dist <= 0.001f)
                            continue;
                        const float sc2 = fit > 0.0f ? fit / dist : 0.0f;
                        const float nx = R - vx * sc2 - qx, ny = R - vy * sc2 - qy; // inward shifts, both >= 0
                        outX += (cxn == 0 ? 1.0f : -1.0f) * nx;
                        outY += (cyn == 0 ? 1.0f : -1.0f) * ny;
                    }
            }
        };
        for (int pass = 0; pass < 2; ++pass)
            for (size_t g = 0; g < s.groups.size(); ++g)
            {
                float dx = pass == 1 ? edits.groups[g].dx * d : 0.0f, dy = pass == 1 ? edits.groups[g].dy * d : 0.0f;
                const Box b = groupBox(static_cast<int>(g), 0);
                if (!b.valid)
                    continue;
                if (b.l + dx < safeL)
                    dx = safeL - b.l;
                if (b.r + dx > safeR)
                    dx = safeR - b.r;
                if (b.t + dy < safeT)
                    dy = safeT - b.t;
                if (b.b + dy > safeB)
                    dy = safeB - b.b;
                shiftGroup(g, dx, dy);
                if (cornerR > 0.0f) // [sa] kept off the rounded corners
                {
                    float cx = 0.0f, cy = 0.0f;
                    cornerPush(g, cx, cy);
                    shiftGroup(g, cx, cy);
                }
            }

        // a fold: every group off it, to the side it is mostly on (the other side when that one has no room)
        if (sc.hasFold())
        {
            const float mg = s.hingeMargin * u;
            const float fl = sc.foldL - mg, fr = sc.foldR + mg, ft = sc.foldT - mg, fb = sc.foldB + mg;
            const bool across = sc.foldR - sc.foldL >= sc.foldB - sc.foldT; // a fold from left to right: move up / down
            for (size_t g = 0; g < s.groups.size(); ++g)
            {
                const Box b = groupBox(static_cast<int>(g), 0);
                if (!b.valid || b.r <= fl || b.l >= fr || b.b <= ft || b.t >= fb)
                    continue;
                if (across)
                {
                    const float up = ft - b.b, down = fb - b.t;
                    const bool upFirst = (b.t + b.b) / 2.0f < (ft + fb) / 2.0f;
                    const bool upFits = b.t + up >= safeT - 0.5f, downFits = b.b + down <= safeB + 0.5f;
                    shiftGroup(g, 0.0f, (upFirst && upFits) || !downFits ? up : down);
                }
                else
                {
                    const float left = fl - b.r, right = fr - b.l;
                    const bool leftFirst = (b.l + b.r) / 2.0f < (fl + fr) / 2.0f;
                    const bool leftFits = b.l + left >= safeL - 0.5f, rightFits = b.r + right <= safeR + 0.5f;
                    shiftGroup(g, (leftFirst && leftFits) || !rightFits ? left : right, 0.0f);
                }
            }
        }
        // [sa] Data-selected stock clusters can clear legacy anchors that shift with portrait picture bounds.
        // Never relocate a cluster the player adjusted, including a saved group move or scale.
        for (size_t first = 0; first < controls.size(); ++first)
        {
            const ControlSpec &spec = s.controls[first];
            if (!spec.clearAbove || spec.cluster.empty())
                continue;
            size_t last = first;
            while (last + 1 < controls.size() && s.controls[last + 1].cluster == spec.cluster)
                ++last;
            bool stock = spec.group < 0 || edits.groups[spec.group].isDefault();
            for (size_t i = first; i <= last; ++i)
                stock = stock && edits.controls[i].isDefault();
            if (!stock)
                continue;
            float shift = 0.0f;
            for (size_t pass = 0; pass < controls.size(); ++pass)
            {
                float next = shift;
                for (size_t i = first; i <= last; ++i)
                    for (size_t j = 0; j < controls.size(); ++j)
                    {
                        if ((j >= first && j <= last) || !(s.controls[i].when & s.controls[j].when))
                            continue;
                        const Placed &a = controls[i], &b = controls[j];
                        const float gap = 4.0f * d;
                        if (std::fabs(a.cx - b.cx) < a.halfW() + b.halfW() + gap &&
                            std::fabs(a.cy + shift - b.cy) < a.halfH() + b.halfH() + gap)
                            next = std::min(next, b.cy - b.halfH() - gap - a.cy - a.halfH());
                    }
                if (next == shift)
                    break;
                shift = next;
            }
            bool fits = true;
            for (size_t i = first; i <= last; ++i)
                fits = fits && controls[i].cy + shift - controls[i].halfH() >= safeT;
            if (fits)
                for (size_t i = first; i <= last; ++i)
                    controls[i].cy += shift;
            first = last;
        }
    }

    Box Layout::controlBox(int i) const // past the controls: the top buttons
    {
        const Placed &k = i < static_cast<int>(controls.size()) ? controls[i] : tops[i - controls.size()];
        return Box{k.cx - k.halfW(), k.cy - k.halfH(), k.cx + k.halfW(), k.cy + k.halfH(), true};
    }

    Box Layout::groupBox(int g, uint32_t mask) const
    {
        Box b;
        if (!schema)
            return b;
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const ControlSpec &c = schema->controls[i];
            if (c.group != g || (mask && !(c.when & mask)))
                continue;
            b = withControl(b, controls[i]);
        }
        return b;
    }

    bool Layout::contains(int i, float x, float y, float grow) const
    {
        const Placed &k = controls[i];
        const float dx = x - k.cx, dy = y - k.cy;
        if (k.round())
        {
            const float rr = k.r + grow;
            return dx * dx + dy * dy <= rr * rr;
        }
        return std::fabs(dx) <= k.halfW() + grow && std::fabs(dy) <= k.halfH() + grow;
    }

    bool Layout::shownIn(int i, int ctx) const
    {
        return schema && ctx >= 0 && ctx < 32 && (schema->controls[i].when >> ctx & 1u) && (showOff || (!off[i] && !(i < 64 && (away >> i & 1u))));
    }

    int Layout::hit(float x, float y, int ctx) const
    {
        int best = -1;
        float bestD = FLT_MAX;
        for (size_t i = 0; i < controls.size(); ++i)
        {
            const Placed &k = controls[i];
            if (!shownIn(static_cast<int>(i), ctx) || k.shape == Shape::Stick)
                continue;
            if (!contains(static_cast<int>(i), x, y, grow(k)))
                continue;
            const float nx = (x - k.cx) / k.halfW(), ny = (y - k.cy) / k.halfH();
            const float dd = nx * nx + ny * ny;
            if (dd < bestD)
            {
                best = static_cast<int>(i);
                bestD = dd;
            }
        }
        return best;
    }

    bool Layout::topShown(int i, int ctx) const
    {
        if (!schema || (topsOff[i] && (!showOff || tops[i].cx <= 0.0f)))
            return false;
        if (ctx >= 0 && schema->top[i].notIn >> ctx & 1u)
            return false;
        const bool ours = ctx >= 0 && (schema->contexts[ctx].id == "settings" || schema->contexts[ctx].id == "panel");
        return !ours || tops[i].cy <= topY + topHalfH;
    }

    float Layout::topRowBottom() const
    {
        float b = 0.0f;
        for (size_t i = 0; i < tops.size(); ++i)
            if (topShown(static_cast<int>(i), -1) && tops[i].cy <= topY + topHalfH)
                b = std::max(b, tops[i].cy + tops[i].halfH() + topHalfH * 0.5f);
        return b;
    }

    int Layout::topHit(float x, float y, int ctx) const
    {
        for (size_t i = 0; i < tops.size(); ++i)
            if (topShown(static_cast<int>(i), ctx) && std::fabs(x - tops[i].cx) <= tops[i].halfW() * 1.2f && std::fabs(y - tops[i].cy) <= tops[i].halfH() * 1.5f)
                return static_cast<int>(i);
        return -1;
    }

    uint32_t Layout::dpadBits(int i, float x, float y) const
    {
        const Placed &k = controls[i];
        const float dx = x - k.cx, dy = y - k.cy;
        if (std::hypot(dx, dy) < k.r * 0.22f)
            return 0;
        const double a = std::atan2(dy, dx) * 180.0 / 3.14159265358979; // 0 right, 90 down
        uint32_t b = 0;
        if (a > -67.5 && a < 67.5)
            b |= BIT_RIGHT;
        if (a > 22.5 && a < 157.5)
            b |= BIT_DOWN;
        if (a > 112.5 || a < -112.5)
            b |= BIT_LEFT;
        if (a > -157.5 && a < -22.5)
            b |= BIT_UP;
        return b & schema->controls[i].bits;
    }

    int Layout::stickSide() const
    {
        for (size_t i = 0; i < controls.size(); ++i)
            if (controls[i].shape == Shape::Stick)
                return controls[i].side;
        return screen.leftHanded ? 1 : 0;
    }
}
