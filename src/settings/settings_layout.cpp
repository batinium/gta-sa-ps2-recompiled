// See settings_layout.h.
#include "settings/settings_layout.h"
#include "util/env.h"

#include <algorithm>
#include <unordered_map>

namespace settings::layout
{
    namespace
    {
        struct Row
        {
            const char *key, *cat, *sub, *group, *label;
        };
        // Table order is the menu order. A "Advanced" sub-category is closed by default; its group is the heading shown inside it.
#define R(key, cat, sub) {key, cat, sub, "", ""}
#define RL(key, cat, sub, label) {key, cat, sub, "", label}
#define A(key, cat, group) {key, cat, "Advanced", group, ""}
#define AL(key, cat, group, label) {key, cat, "Advanced", group, label}
        const Row kRows[] = {
            // ---- Display: the window and what is shown on it ----
            R("display.window", "Display", "Window"),
            R("display.aspect", "Display", "Window"),
            RL("display.hud", "Display", "Window", "HUD position"),
            R("display.hud_show", "Display", "Window"),
            R("display.hud_layout", "Display", "Window"),
            R("game.background", "Display", "Window"),
            R("display.hud_corner_edges", "Display", "HUD"),
            R("display.radar", "Display", "HUD"),
            R("display.hud_weapon", "Display", "HUD"),
            R("display.hud_bars", "Display", "HUD"),
            R("display.hud_clock", "Display", "HUD"),
            R("display.hud_money", "Display", "HUD"),
            R("display.hud_wanted", "Display", "HUD"),
            R("display.hud_reset", "Display", "HUD"),
            R("display.vsync", "Display", "Frame rate"),
            R("display.frame_cap", "Display", "Frame rate"),
            R("display.low_latency", "Display", "Frame rate"), // [sa] Windows, Vulkan renderer
            R("display.reflex", "Display", "Frame rate"),     // [sa] NVIDIA Reflex, Windows builds with Streamline
            R("display.hot_30", "Display", "Frame rate"), // [sa] Android only
            R("display.fps_counter", "Display", "Frame rate"),
            R("display.fps_counter_size", "Display", "Frame rate"),
            R("display.fps_counter_style", "Display", "Frame rate"),
            R("display.upscaler", "Display", "Upscaling"),
            R("display.upscale_sharpness", "Display", "Upscaling"),
            R("display.render_pct", "Display", "Upscaling"),
            R("display.render_suggest", "Display", "Upscaling"),
            R("display.framegen", "Display", "Frame generation"),
            R("display.framegen_min_fps", "Display", "Frame generation"), // [sa] the base frame rate guard
            R("display.frame_interp", "Display", "Frame generation"),
            R("display.lsfg", "Display", "Frame generation"),
            R("display.lsfg_mult", "Display", "Frame generation"),
            R("display.lsfg_flow", "Display", "Frame generation"),
            R("lsfg.status", "Display", "Frame generation"),
            R("lsfg.pick", "Display", "Frame generation"),
            R("lsfg.remove", "Display", "Frame generation"),

            // ---- Graphics: how the picture looks and what it costs ----
            RL("presets.authentic", "Graphics", "Presets", "Original (PS2) look"),
            RL("presets.balanced", "Graphics", "Presets", "Balanced look"),
            R("display.scale", "Graphics", "Quality"),
            R("display.msaa", "Graphics", "Quality"),
            R("display.aniso", "Graphics", "Quality"),
            R("graphics.motion_blur", "Graphics", "Quality"),
            R("graphics.heat_haze", "Graphics", "Quality"),
            R("display.colour", "Graphics", "Quality"),
            R("graphics.lod_distance", "Graphics", "Draw distance"),
            R("graphics.view_distance", "Graphics", "Draw distance"),
            R("graphics.foliage_distance", "Graphics", "Draw distance"),
            R("graphics.model_memory", "Graphics", "Draw distance"),
            R("graphics.light_distance", "Graphics", "Lights"),
            R("graphics.distant_lights", "Graphics", "Lights"),
            R("graphics.distant_light_count", "Graphics", "Lights"),
            RL("profile.battery", "Graphics", "Performance", "Performance: battery"),
            RL("profile.balanced", "Graphics", "Performance", "Performance: balanced"),
            RL("profile.high", "Graphics", "Performance", "Performance: high"),
            AL("graphics.model_memory_auto", "Graphics", "Memory", "Grow model memory when needed"),
            AL("display.gpu", "Graphics", "Hardware", "Graphics card"),

            // ---- Audio ----
            RL("audio.volume", "Audio", "Volume", "Volume"),
            R("audio.movie_volume", "Audio", "Volume"),
            R("audio.output", "Audio", "Volume"),

            // ---- Controls ----
            R("controls.keymap", "Controls", "Movement keys"),
            R("controls.k_forward", "Controls", "Movement keys"),
            R("controls.k_back", "Controls", "Movement keys"),
            R("controls.k_left", "Controls", "Movement keys"),
            R("controls.k_right", "Controls", "Movement keys"),
            R("controls.k_sprint", "Controls", "Movement keys"),
            R("controls.k_jump", "Controls", "Movement keys"),
            R("controls.k_crouch", "Controls", "Movement keys"),
            R("controls.k_use", "Controls", "Action keys"),
            R("controls.k_fire", "Controls", "Action keys"),
            R("controls.k_aim", "Controls", "Action keys"),
            R("controls.k_l1", "Controls", "Action keys"),
            R("controls.k_behind", "Controls", "Action keys"),
            R("controls.k_look_left", "Controls", "Action keys"),
            R("controls.k_look_right", "Controls", "Action keys"),
            R("controls.k_handbrake", "Controls", "Vehicle keys"),
            R("controls.k_horn", "Controls", "Vehicle keys"),
            R("controls.k_submission", "Controls", "Vehicle keys"),
            R("controls.k_camera", "Controls", "Vehicle keys"),
            R("controls.k_veh_weapon_prev", "Controls", "Vehicle keys"),
            R("controls.k_veh_weapon_next", "Controls", "Vehicle keys"),
            R("controls.k_signal_left", "Controls", "Vehicle keys"),
            R("controls.k_signal_right", "Controls", "Vehicle keys"),
            R("controls.k_hazard", "Controls", "Vehicle keys"),
            RL("controls.mouse_look", "Controls", "Mouse", "Mouse look"),
            R("controls.mouse_sens", "Controls", "Mouse"),
            R("controls.mouse_invert_y", "Controls", "Mouse"),
            RL("controls.radio_wheel", "Controls", "Mouse", "Mouse wheel changes radio"),
            R("controls.vehicle_weapon_keys", "Controls", "Mouse"),
            R("controls.mouse_recapture", "Controls", "Mouse"),
            R("controls.pad_roles", "Controls", "Gamepad"),
            R("controls.pad_menu_chord", "Controls", "Gamepad"), // [sa] Select + Start opens the F5 menu
            R("controls.pad_chord_hold", "Controls", "Gamepad"), // [sa] PADCHORD2: the chord's two buttons
            R("controls.pad_chord_open", "Controls", "Gamepad"),
            R("ui.pad_nav", "Controls", "Gamepad"),             // [sa] one pad map for every menu
            R("controls.prompts", "Controls", "Gamepad"),
            R("coop.start", "Controls", "Gamepad"),
            R("coop.end", "Controls", "Gamepad"),
            R("controls.pad_slot1", "Controls", "Players"), // [sa] PADASSIGN: which controller plays which player
            R("controls.pad_slot2", "Controls", "Players"),
            R("controls.pad_slot3", "Controls", "Players"),
            R("controls.pad_slot4", "Controls", "Players"),
            R("controls.pad_forget", "Controls", "Players"),
            R("controls.padmap_cross", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_circle", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_square", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_triangle", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_select", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_start", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_l3", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_r3", "Controls", "Pad buttons"), // [sa] PADMAP
            R("controls.padmap_l1", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_r1", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_l2", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_r2", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_up", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_down", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_left", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("controls.padmap_right", "Controls", "Pad shoulders and D-pad"), // [sa] PADMAP
            R("touch.mode", "Controls", "Touch"),
            R("touch.hand", "Controls", "Touch"),
            R("touch.scale", "Controls", "Touch"),
            R("touch.opacity", "Controls", "Touch"),
            R("touch.style", "Controls", "Touch"),
            R("touch.haptics", "Controls", "Touch"),
            R("touch.stick_float", "Controls", "Touch"),
            R("touch.look", "Controls", "Touch camera"),
            R("touch.look_sens", "Controls", "Touch camera"),
            R("touch.look_smooth", "Controls", "Touch camera"),
            R("touch.look_invert", "Controls", "Touch camera"),
            R("touch.look_fling", "Controls", "Touch camera"),
            R("touch.cam_follow", "Controls", "Touch camera"), // [sa] TOUCHCAM
            R("touch.edit", "Controls", "Touch layout"),
            R("touch.reset", "Controls", "Touch layout"),
            R("touch.layout", "Controls", "Touch layout"),
            R("controls.keymap_page", "Controls", "Menu keys"),
            R("controls.menu_key", "Controls", "Menu keys"),
            R("controls.trainer_key", "Controls", "Menu keys"),
            R("controls.screenshot_key", "Controls", "Tool keys"),
            R("controls.record_key", "Controls", "Tool keys"),
            R("controls.bugshot_key", "Controls", "Tool keys"),
            R("controls.report_key", "Controls", "Tool keys"),
            R("controls.tool_keys", "Controls", "Tool keys"),
            R("controls.tool_chord", "Controls", "Tool keys"),
            R("controls.dbg_key", "Controls", "Tool keys"),
            R("controls.perf_key", "Controls", "Tool keys"),
            A("ui.menu_locks_input", "Controls", "Menus"),

            // ---- Gameplay ----
            R("game.traffic_density", "Gameplay", "Population"),
            R("game.ped_density", "Gameplay", "Population"),
            R("game.spawn_distance", "Gameplay", "Population"),
            R("game.realistic_spawning", "Gameplay", "Population"),
            R("controls.steady_camera", "Gameplay", "Camera"), // [sa] STEADYCAM
            R("controls.auto_lock", "Gameplay", "Aiming"),
            RL("controls.aim_mode", "Gameplay", "Aiming", "Aim mode"),
            R("controls.aim_health_bar", "Gameplay", "Aiming"),
            R("controls.mouse_driveby", "Gameplay", "Aiming"),
            R("vehicles.steering_wheel", "Gameplay", "Vehicles"),
            R("vehicles.lights", "Gameplay", "Vehicles"),
            R("vehicles.indicators", "Gameplay", "Vehicles"),
            R("vehicles.sirens", "Gameplay", "Vehicles"),
            R("vehicles.light_glow", "Gameplay", "Vehicles"),
            R("vehicles.fog_lights", "Gameplay", "Vehicles"),
            R("mods.hot_reload_world", "Gameplay", "Mods"), // [sa] data mods are read again while playing
            A("trainer.lock_weather", "Gameplay", "Trainer state"),
            A("trainer.lock_time", "Gameplay", "Trainer state"),
            A("trainer.no_fade", "Gameplay", "Trainer state"),

            // ---- Interface ----
            R("ui.scale", "Interface", "Menus"),
            R("ui.menu_fit", "Interface", "Menus"),
            R("ui.help_panel", "Interface", "Menus"),
            R("touch.menus", "Interface", "Menus"),
            R("audio.trainer_beep", "Interface", "Menus"),
            A("ui.menu_sheet", "Interface", "Menus"),
            A("ui.tune_chips", "Interface", "Menus"),

            // ---- Language ----
            R("game.language", "Language", "Game language"),

            // ---- Profiles ----
            R("profiles.selected", "Profiles", "Profiles"),
            R("profiles.load", "Profiles", "Profiles"),
            R("profiles.save", "Profiles", "Profiles"),
            R("profiles.new", "Profiles", "Profiles"),
            R("profiles.default", "Profiles", "Profiles"),
            A("profiles.delete", "Profiles", "Manage"),
            A("profiles.export", "Profiles", "Manage"),
            A("profiles.import", "Profiles", "Manage"),
            A("profiles.restore", "Profiles", "Manage"),

            // ---- System ----
            R("display.skip_intro", "System", "Start-up"),
            R("game.fast_loading", "System", "Start-up"),
            R("game.ram_mb", "System", "Memory and limits"),
            R("game.limits", "System", "Memory and limits"),
            R("record.toggle", "System", "Recording"),
            R("record.open_folder", "System", "Recording"),
            R("record.fps", "System", "Recording"),
            R("record.size", "System", "Recording"),
            R("record.quality", "System", "Recording"),
            R("record.indicator", "System", "Recording"),
            A("record.max_minutes", "System", "Recording"),
            A("record.encoder", "System", "Recording"),
            A("limits.use.model_ids", "System", "Capacity in use"),
            A("limits.use.txd_slots", "System", "Capacity in use"),
            A("limits.use.col_slots", "System", "Capacity in use"),
            A("limits.use.new_cars", "System", "Capacity in use"),
            A("limits.use.new_objects", "System", "Capacity in use"),
            A("limits.use.new_peds", "System", "Capacity in use"),
            A("limits.use.extra_dir", "System", "Capacity in use"),
            A("limits.use.ptr_single", "System", "Capacity in use"),
            A("limits.use.ptr_double", "System", "Capacity in use"),
            A("limits.use.visible", "System", "Capacity in use"),
            A("limits.use.lod_list", "System", "Capacity in use"),
            A("limits.use.rw_instances", "System", "Capacity in use"),
            A("limits.use.stream", "System", "Capacity in use"),
            A("limits.use.archives", "System", "Capacity in use"),
            A("limits.use.coronas", "System", "Capacity in use"),
            A("limits.use.heap", "System", "Capacity in use"),
            A("limits.use.pools", "System", "Capacity in use"),
            A("bugshot.before", "System", "Bug capture"),
            A("bugshot.after", "System", "Bug capture"),
            A("bugshot.width", "System", "Bug capture"),
            A("debug.button", "System", "Bug capture"),
            A("debug.capture", "System", "Bug capture"),
            A("debug.share", "System", "Bug capture"),
            A("diag.error_limit", "System", "Reports"),
            A("diag.freeze_s", "System", "Reports"),
            A("graphics.perf_overlay", "System", "Debug"),
            A("debug.overlay_page", "System", "Debug"),
            A("advanced.reset_all", "System", "Defaults"),
            A("env.SA_RAM_MB", "System", "Overrides"),
            A("env.SA_STREAM_CAP", "System", "Overrides"),
            A("env.SA_HOST_TEX_DROP", "System", "Overrides"),
            A("env.SA_TEX_ARENA", "System", "Overrides"),
            A("env.SA_TEX_ARENA_STREAM", "System", "Overrides"),
            A("env.SA_MEMPROBE", "System", "Overrides"),
            A("env.SA_TXD_DEDUPE", "System", "Overrides"),
            A("env.SA_NEWIDS_TXD_SHARE", "System", "Overrides"),
            A("env.SA_ALPHA_EXTRA", "System", "Overrides"),
            A("env.SA_MODDRAW_BUDGET_AUTO", "System", "Overrides"),
            A("env.SA_MODDRAW_BUDGET_MB", "System", "Overrides"),
            A("env.SA_MODDRAW_WORKERS", "System", "Overrides"),
            A("env.SA_MODDRAW_MATLIT", "System", "Overrides"),
            A("env.SA_MODDRAW_CHASSIS_VLO", "System", "Overrides"),
            A("env.SA_MODDRAW_ENV_TME", "System", "Overrides"),
            A("env.SA_MENU_COMPACT", "System", "Overrides"),
        };
#undef R
#undef RL
#undef A
#undef AL

        const std::unordered_map<std::string, Place> &layoutTable()
        {
            static const std::unordered_map<std::string, Place> t = [] {
                std::unordered_map<std::string, Place> m;
                int rank = 0;
                for (const Row &r : kRows)
                {
                    Place p;
                    p.cat = r.cat, p.sub = r.sub, p.group = r.group, p.label = r.label, p.rank = rank++, p.mapped = true;
                    m[r.key] = std::move(p);
                }
                return m;
            }();
            return t;
        }

        // an old page name -> its category (and the sub-category to open)
        struct PageAlias
        {
            const char *page, *cat, *sub;
        };
        const PageAlias kAliases[] = {
            {"Display", "Display", ""},       {"Image", "Graphics", ""},          {"Sound", "Audio", ""},
            {"Game", "Gameplay", ""},         {"Keyboard & mouse", "Controls", "Movement keys"},
            {"Controllers", "Controls", "Gamepad"}, {"Touch controls", "Controls", "Touch"},
            {"Profiles", "Profiles", ""},     {"Expert", "System", "Advanced"},   {"Recording", "System", "Recording"},
            {"Overrides", "System", "Advanced"},
        };
    }

    const std::vector<std::string> &categories()
    {
        static const std::vector<std::string> c = {"Display", "Graphics", "Audio",   "Controls", "Gameplay",
                                                   "Interface", "Language", "Profiles", "System"};
        return c;
    }

    const Place &placeOf(const Spec &s)
    {
        const auto &t = layoutTable();
        if (auto it = t.find(s.key); it != t.end())
            return it->second;
        // a setting the table does not know: its old page's category, its old section, after everything mapped
        static std::unordered_map<std::string, Place> extra;
        auto [it, fresh] = extra.try_emplace(s.key);
        if (fresh)
        {
            std::string sub;
            const std::string cat = categoryForPage(s.page, sub);
            it->second.cat = cat.empty() ? "System" : cat;
            it->second.sub = s.section.empty() ? "Other" : s.section;
            it->second.rank = 100000 + static_cast<int>(extra.size());
        }
        return it->second;
    }

    std::string pageOf(const Spec &s) { return placeOf(s).cat; }
    std::string sectionOf(const Spec &s) { return placeOf(s).sub; }

    std::string labelOf(const Spec &s)
    {
        const Place &p = placeOf(s);
        return p.label.empty() ? s.label : p.label;
    }

    std::string categoryForPage(const std::string &name, std::string &sub)
    {
        for (const std::string &c : categories())
            if (c == name)
            {
                sub.clear();
                return c;
            }
        for (const PageAlias &a : kAliases)
            if (name == a.page)
            {
                sub = a.sub;
                return a.cat;
            }
        sub.clear();
        return {};
    }

    std::vector<std::string> unmapped()
    {
        std::vector<std::string> out;
        for (const Spec &s : all())
            if (!layoutTable().count(s.key))
                out.push_back(s.key);
        return out;
    }

    int movedCount()
    {
        int n = 0;
        for (const Spec &s : all())
        {
            std::string sub;
            if (categoryForPage(s.page, sub) != placeOf(s).cat)
                ++n;
        }
        return n;
    }
}
