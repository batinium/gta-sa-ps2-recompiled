// See settings_layout.h.
#include "settings/settings_layout.h"
#include "util/env.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace settings::layout
{
    namespace
    {
        struct Row
        {
            const char *key, *cat, *sub, *group, *label;
            bool also = false;
        };
        // Table order is the menu order. A "Advanced" sub-category is closed by default; its group is the heading shown inside it.
        // ALSO: a second way to a row that has its home elsewhere in the table (the same setting, no state of its own).
#define R(key, cat, sub) {key, cat, sub, "", ""}
#define RL(key, cat, sub, label) {key, cat, sub, "", label}
#define A(key, cat, group) {key, cat, "Advanced", group, ""}
#define AL(key, cat, group, label) {key, cat, "Advanced", group, label}
#define ALSO(key, cat, sub) {key, cat, sub, "", "", true}
        const Row kRows[] = {
            // ---- Customize screen: everything on the screen a player moves or resizes; first in the menu ----
            RL("touch.edit", "Customize screen", "On-screen buttons", "Move and resize buttons"),
            RL("touch.scale", "Customize screen", "On-screen buttons", "Button size"),
            RL("touch.opacity", "Customize screen", "On-screen buttons", "Button opacity"),
            RL("touch.layout", "Customize screen", "On-screen buttons", "Load a button layout"),
            RL("touch.reset", "Customize screen", "On-screen buttons", "Reset the button layout"),
            RL("touch.hand", "Customize screen", "On-screen buttons", "Left- or right-handed"),
            RL("touch.style", "Customize screen", "Button look", "Button style"),
            R("touch.icons", "Customize screen", "Button look"), // [sa] TOUCHICONS
            R("touch.icons_import", "Customize screen", "Button look"),
            R("touch.top_scale", "Customize screen", "Button look"),
            R("touch.top_opacity", "Customize screen", "Button look"),
            R("display.radar", "Customize screen", "Move HUD parts"),
            R("display.hud_weapon", "Customize screen", "Move HUD parts"),
            R("display.hud_bars", "Customize screen", "Move HUD parts"),
            R("display.hud_clock", "Customize screen", "Move HUD parts"),
            R("display.hud_money", "Customize screen", "Move HUD parts"),
            R("display.hud_wanted", "Customize screen", "Move HUD parts"),
            R("display.hud_help", "Customize screen", "Move HUD parts"),
            R("display.hud_stats", "Customize screen", "Move HUD parts"),
            R("display.hud_corner_edges", "Customize screen", "Move HUD parts"),
            R("display.hud_reset", "Customize screen", "Move HUD parts"),
            R("display.hud_show", "Customize screen", "HUD"),
            RL("display.hud", "Customize screen", "HUD", "HUD position"),
            R("display.hud_layout", "Customize screen", "HUD"),

            // ---- Display: the window, the HUD, upscaling and frame generation ----
            R("display.window", "Display", "Window"),
            R("display.aspect", "Display", "Window"),
            R("display.orientation", "Display", "Window"), // [shared] a phone or tablet only (core/display/orientation.h)
            R("display.cutscene_bars", "Display", "Window"), // [sa] game/sa_display.cpp; Stories places its own row
            R("game.background", "Display", "Window"),
            R("display.vsync", "Display", "Window"),
            R("display.frame_cap", "Display", "Window"),
            R("display.fps_counter", "Display", "Frame rate"), // [shared] ui/stats_bar.h, the same three in every game
            R("display.fps_counter_style", "Display", "Frame rate"),
            R("display.fps_counter_size", "Display", "Frame rate"),
            // a second display's rows (ui/second_screen_page.cpp), there only with one; a game lists the parts only it has itself (setGameRows)
            R("display.second_screen", "Display", "Second screen"),
            R("display.second_layout", "Display", "Second screen"),
            R("display.second_side", "Display", "Second screen"),
            R("display.second_show_radar", "Display", "Second screen HUD"),
            R("display.second_show_weapon", "Display", "Second screen HUD"),
            R("display.second_show_bars", "Display", "Second screen HUD"),
            R("display.second_show_clock", "Display", "Second screen HUD"),
            R("display.second_show_money", "Display", "Second screen HUD"),
            R("display.second_show_wanted", "Display", "Second screen HUD"),
            R("display.second_show_fps", "Display", "Second screen HUD"),
            R("display.second_button_trainer", "Display", "Second screen buttons"),
            R("display.second_button_settings", "Display", "Second screen buttons"),
            R("display.second_button_multiplayer", "Display", "Second screen buttons"),
            R("display.second_button_achievements", "Display", "Second screen buttons"),
            R("display.second_button_quicksave", "Display", "Second screen buttons"),
            R("display.second_button_quickload", "Display", "Second screen buttons"),
            R("display.second_button_screenshot", "Display", "Second screen buttons"),
            R("display.second_button_fastforward", "Display", "Second screen buttons"),
            ALSO("display.hud_show", "Display", "HUD"),
            ALSO("display.hud", "Display", "HUD"),
            ALSO("display.hud_layout", "Display", "HUD"),
            R("display.upscaler", "Display", "Upscaling"),
            R("display.upscale_sharpness", "Display", "Upscaling"),
            R("display.render_pct", "Display", "Upscaling"),
            R("display.render_suggest", "Display", "Upscaling"),
            R("display.frame_interp", "Display", "Frame generation"),
            R("display.framegen", "Display", "Frame generation"),
            R("display.framegen_min_fps", "Display", "Frame generation"), // [sa] the base frame rate guard
            R("display.lsfg", "Display", "Frame generation"),
            R("display.lsfg_mult", "Display", "Frame generation"),
            R("display.lsfg_flow", "Display", "Frame generation"),
            R("lsfg.status", "Display", "Frame generation"),
            R("lsfg.pick", "Display", "Frame generation"),
            R("lsfg.remove", "Display", "Frame generation"),
            R("extfg.cap", "Display", "Frame generation"), // [sa] Android only: a frame generation app on top of the game
            R("extfg.hide_touch", "Display", "Frame generation"),
            R("extfg.apply", "Display", "Frame generation"),
            A("display.low_latency", "Display", "Frame rate"), // [sa] Windows, Vulkan renderer
            A("display.reflex", "Display", "Frame rate"),     // [sa] NVIDIA Reflex, Windows builds with Streamline
            A("display.hot_30", "Display", "Frame rate"),     // [sa] Android only

            // ---- Graphics: how the picture looks and what it costs ----
            R("graphics.look", "Graphics", "Quality and speed"), // [sa] settings/look.h
            R("profile.level", "Graphics", "Quality and speed"), // [sa] game/sa_profile.cpp: the three profiles as one choice
            R("display.scale", "Graphics", "Quality and speed"),
            R("display.msaa", "Graphics", "Quality and speed"),
            R("display.aniso", "Graphics", "Quality and speed"),
            R("display.colour", "Graphics", "Quality and speed"),
            R("graphics.draw_ahead", "Graphics", "Quality and speed"), // [sa] game/sa_pardraw.h, not in builds made with SA_PARDRAW_BUILD=0
            R("graphics.motion_blur", "Graphics", "Effects"),
            R("graphics.heat_haze", "Graphics", "Effects"),
            R("graphics.glow", "Graphics", "Effects"),
            R("graphics.film_grain", "Graphics", "Effects"),
            R("graphics.dither", "Graphics", "Effects"), // [shared] core/display/picture_rows.h
            R("graphics.grass", "Graphics", "Effects"),
            A("graphics.car_mods_look", "Graphics", "Mods"), // [sa] PCLOOK: game/sa_moddraw.cpp (Effects holds 8 rows at most)
            A("graphics.cold_breath", "Graphics", "Mods"), // [sa] game/sa_cold_breath.h
            R("graphics.crt_filter", "Graphics", "Effects"), // [shared] render/crt.h
            R("graphics.filter_strength", "Graphics", "Effects"),
            R("graphics.draw_distance", "Graphics", "Distance"), // [sa] stands for the three under Advanced
            R("graphics.light_distance", "Graphics", "Distance"),
            R("graphics.distant_lights", "Graphics", "Distance"),
            R("graphics.distant_light_count", "Graphics", "Distance"),
            A("graphics.lod_distance", "Graphics", "Draw distance"),
            A("graphics.view_distance", "Graphics", "Draw distance"),
            A("graphics.foliage_distance", "Graphics", "Draw distance"),
            A("graphics.model_memory", "Graphics", "Memory"),
            AL("graphics.model_memory_auto", "Graphics", "Memory", "Grow model memory when needed"),
            AL("display.gpu", "Graphics", "Hardware", "Graphics card"),
            A("display.renderer", "Graphics", "Hardware"), // [sa] builds with more than one renderer (Windows with Vulkan)

            // ---- Audio: no folds, a few plain rows ----
            RL("audio.volume", "Audio", "Sound", "Volume"),
            R("audio.movie_volume", "Audio", "Sound"),
            R("audio.output", "Audio", "Sound"),
            R("audio.trainer_beep", "Audio", "Sound"),

            // ---- Controls ----
            R("controls.keymap", "Controls", "Movement keys"),
            R("controls.k_forward", "Controls", "Movement keys"),
            R("controls.k_back", "Controls", "Movement keys"),
            R("controls.k_left", "Controls", "Movement keys"),
            R("controls.k_right", "Controls", "Movement keys"),
            R("controls.k_sprint", "Controls", "Movement keys"),
            R("controls.k_jump", "Controls", "Movement keys"),
            R("controls.k_crouch", "Controls", "Movement keys"),
            R("controls.k_walk", "Controls", "Movement keys"), // [sa] WALKKEY
            R("controls.walk_mode", "Controls", "Movement keys"),
            R("controls.k_use", "Controls", "Action keys"),
            R("controls.k_fire", "Controls", "Action keys"),
            R("controls.k_aim", "Controls", "Action keys"),
            R("controls.k_l1", "Controls", "Action keys"),
            R("controls.k_behind", "Controls", "Action keys"),
            R("controls.k_group_forward", "Controls", "Action keys"), // [sa] GANGKEYS
            R("controls.k_group_back", "Controls", "Action keys"),
            RL("controls.k_look_left", "Controls", "Action keys", "Weapon left (look left in a car)"),
            RL("controls.k_look_right", "Controls", "Action keys", "Weapon right (look right in a car)"),
            R("controls.k_air_primary", "Controls", "Aircraft keys"),
            R("controls.k_air_secondary", "Controls", "Aircraft keys"),
            R("controls.fly_mouse", "Controls", "Aircraft keys"),
            R("controls.k_handbrake", "Controls", "Vehicle keys"),
            R("controls.k_horn", "Controls", "Vehicle keys"),
            R("controls.k_submission", "Controls", "Vehicle keys"),
            R("controls.k_camera", "Controls", "Vehicle keys"),
            R("controls.k_veh_weapon_prev", "Controls", "Vehicle keys"),
            R("controls.k_veh_weapon_next", "Controls", "Vehicle keys"),
            R("controls.k_signal_left", "Controls", "Vehicle keys"),
            R("controls.k_signal_right", "Controls", "Vehicle keys"),
            R("controls.k_hazard", "Controls", "Vehicle keys"),
            R("controls.k_veh_stick_up", "Controls", "Vehicle stick keys"),
            R("controls.k_veh_stick_left", "Controls", "Vehicle stick keys"),
            R("controls.k_veh_stick_down", "Controls", "Vehicle stick keys"),
            R("controls.k_veh_stick_right", "Controls", "Vehicle stick keys"),
            R("controls.k_cam_up", "Controls", "Camera keys"),
            R("controls.k_cam_left", "Controls", "Camera keys"),
            R("controls.k_cam_down", "Controls", "Camera keys"),
            R("controls.k_cam_right", "Controls", "Camera keys"),
            R("controls.k_lean_forward", "Controls", "Vehicle stick keys"),
            R("controls.k_lean_back", "Controls", "Vehicle stick keys"),
            RL("controls.mouse_look", "Controls", "Mouse", "Mouse look"),
            R("controls.mouse_sens", "Controls", "Mouse"),
            R("controls.mouse_invert_y", "Controls", "Mouse"),
            R("controls.camera_centre", "Controls", "Mouse"), // [sa] CAMCENTRE
            RL("controls.radio_wheel", "Controls", "Mouse", "Mouse wheel changes radio"),
            R("controls.vehicle_weapon_keys", "Controls", "Mouse"),
            R("controls.mouse_recapture", "Controls", "Mouse"),
            R("controls.menu_mouse", "Controls", "Mouse"), // [sa] MENUMOUSE
            R("controls.menu_key", "Controls", "Menu and tool keys"),
            R("controls.trainer_key", "Controls", "Menu and tool keys"),
            R("controls.keymap_page", "Controls", "Menu and tool keys"),
            R("controls.quicksave_key", "Controls", "Menu and tool keys"),
            R("controls.quickload_key", "Controls", "Menu and tool keys"),
            R("controls.map_key", "Controls", "Menu and tool keys"),
            R("controls.screenshot_key", "Controls", "Menu and tool keys"),
            R("controls.record_key", "Controls", "Menu and tool keys"),
            R("controls.report_key", "Controls", "Menu and tool keys"),
            R("controls.key_layout", "Controls", "Mouse and keyboard"),
            R("controls.pad_layout", "Controls", "Gamepad"), // [sa] PADLAYOUT: the Modern layout
            R("controls.sprint_hold", "Controls", "Gamepad"), // [sa] SPRINTHOLD
            R("controls.pad_l3", "Controls", "Gamepad"),      // [sa] STICKSPRINT
            R("controls.foot_stick", "Controls", "Gamepad"),  // [sa] STICKWALK
            R("controls.pad_roles", "Controls", "Gamepad"),
            R("controls.prompts", "Controls", "Gamepad"),
            R("ui.pad_nav", "Controls", "Gamepad"),              // [sa] one pad map for every menu
            R("controls.pad_menu_chord", "Controls", "Gamepad"), // [sa] Select + Start opens the F5 menu
            R("controls.gyro_mode", "Controls", "Gyro aiming"),      // [sa] GYRO
            R("controls.gyro_sens", "Controls", "Gyro aiming"),
            R("controls.gyro_invert_y", "Controls", "Gyro aiming"),
            R("controls.pad_slot1", "Controls", "Players"), // [sa] PADASSIGN: which controller plays which player
            R("controls.pad_slot2", "Controls", "Players"),
            R("controls.pad_slot3", "Controls", "Players"),
            R("controls.pad_slot4", "Controls", "Players"),
            R("controls.pad_forget", "Controls", "Players"),
            R("coop.start", "Controls", "Players"),
            R("coop.end", "Controls", "Players"),
            // on-screen buttons: listed first on a phone or tablet, last and only with a touch screen on a computer (deviceOf)
            R("touch.mode", "Controls", "On-screen buttons"),
            ALSO("touch.edit", "Controls", "On-screen buttons"),
            ALSO("touch.scale", "Controls", "On-screen buttons"),
            ALSO("touch.opacity", "Controls", "On-screen buttons"),
            R("controls.kbm_phone", "Controls", "On-screen buttons"), // [shared] KBMPHONE: phones and tablets only
            R("touch.vehicle_stunts", "Controls", "On-screen buttons"), // [sa] [stories] contextual touch manoeuvre helpers
            R("touch.pedals", "Controls", "On-screen buttons"), // [stories] the games whose touch layout offers them (ui/touch_settings.cpp)
            R("touch.quick_buttons", "Controls", "On-screen buttons"),
            R("touch.fast_button", "Controls", "On-screen buttons"),
            R("touch.look", "Controls", "Touch camera"),
            R("touch.look_stick", "Controls", "Touch camera"),
            R("touch.look_sens", "Controls", "Touch camera"),
            R("touch.look_smooth", "Controls", "Touch camera"),
            R("touch.look_invert", "Controls", "Touch camera"),
            R("touch.look_fling", "Controls", "Touch camera"),
            R("touch.cam_follow", "Controls", "Touch camera"), // [sa] TOUCHCAM
            R("touch.haptics", "Controls", "Touch gestures and vibration"),
            R("touch.stick_float", "Controls", "Touch gestures and vibration"),
            ALSO("controls.foot_stick", "Controls", "Touch gestures and vibration"), // [sa] STICKWALK: the touch stick and a gamepad's
            R("touch.sprint_toggle", "Controls", "Touch gestures and vibration"),
            R("touch.accelerator_lock", "Controls", "Touch gestures and vibration"),
            R("touch.look_latch", "Controls", "Touch gestures and vibration"),
            R("touch.double_tap_fire", "Controls", "Touch gestures and vibration"),
            R("touch.two_finger_aim", "Controls", "Touch gestures and vibration"),
            R("touch.weapon_swipe", "Controls", "Touch gestures and vibration"),
            A("touch.remap_cross", "Controls", "Remap on-screen buttons"), // [stories]
            A("touch.remap_circle", "Controls", "Remap on-screen buttons"),
            A("touch.remap_square", "Controls", "Remap on-screen buttons"),
            A("touch.remap_triangle", "Controls", "Remap on-screen buttons"),
            A("touch.remap_l1", "Controls", "Remap on-screen buttons"),
            A("touch.remap_r1", "Controls", "Remap on-screen buttons"),
            A("touch.remap_l2", "Controls", "Remap on-screen buttons"),
            A("touch.remap_r2", "Controls", "Remap on-screen buttons"),
            A("touch.remap_l3", "Controls", "Remap on-screen buttons"),
            A("touch.remap_r3", "Controls", "Remap on-screen buttons"),
            A("touch.remap_select", "Controls", "Remap on-screen buttons"),
            A("touch.remap_start", "Controls", "Remap on-screen buttons"),
            A("controls.padmap_cross", "Controls", "Remap buttons"), // [sa] PADMAP
            A("controls.padmap_circle", "Controls", "Remap buttons"),
            A("controls.padmap_square", "Controls", "Remap buttons"),
            A("controls.padmap_triangle", "Controls", "Remap buttons"),
            A("controls.padmap_select", "Controls", "Remap buttons"),
            A("controls.padmap_start", "Controls", "Remap buttons"),
            A("controls.padmap_l3", "Controls", "Remap buttons"),
            A("controls.padmap_r3", "Controls", "Remap buttons"),
            A("controls.padmap_l1", "Controls", "Remap buttons"),
            A("controls.padmap_r1", "Controls", "Remap buttons"),
            A("controls.padmap_l2", "Controls", "Remap buttons"),
            A("controls.padmap_r2", "Controls", "Remap buttons"),
            A("controls.padmap_up", "Controls", "Remap buttons"),
            A("controls.padmap_down", "Controls", "Remap buttons"),
            A("controls.padmap_left", "Controls", "Remap buttons"),
            A("controls.padmap_right", "Controls", "Remap buttons"),
            A("controls.pad_chord_hold", "Controls", "Menu chord"), // [sa] PADCHORD2: the chord's two buttons
            A("controls.pad_chord_open", "Controls", "Menu chord"),
            A("controls.tool_keys", "Controls", "Tool keys"),
            A("controls.tool_chord", "Controls", "Tool keys"),
            AL("controls.dbg_key", "Controls", "Tool keys", "Debug overlay key"),
            A("controls.perf_key", "Controls", "Tool keys"),
            AL("controls.bugshot_key", "Controls", "Tool keys", "Bug capture key"),
            A("ui.menu_locks_input", "Controls", "Menus"),

            // ---- Gameplay ----
            R("game.traffic_density", "Gameplay", "Population"),
            R("game.ped_density", "Gameplay", "Population"),
            R("game.spawn_distance", "Gameplay", "Population"),
            R("game.realistic_spawning", "Gameplay", "Population"),
            R("game.fair_aim", "Gameplay", "Aiming and camera"), // [sa] FAIRAIM
            RL("controls.aim_mode", "Gameplay", "Aiming and camera", "Aim mode"),
            R("controls.auto_lock", "Gameplay", "Aiming and camera"),
            R("controls.aim_health_bar", "Gameplay", "Aiming and camera"),
            RL("controls.aim_bar_style", "Gameplay", "Aiming and camera", "Health bar style"), // [sa] AIMSTYLE
            R("controls.mouse_driveby", "Gameplay", "Aiming and camera"),
            R("controls.steady_camera", "Gameplay", "Aiming and camera"), // [sa] STEADYCAM
            R("vehicles.steering_wheel", "Gameplay", "Vehicles"),
            R("vehicles.lights", "Gameplay", "Vehicles"),
            R("vehicles.indicators", "Gameplay", "Vehicles"),
            R("vehicles.sirens", "Gameplay", "Vehicles"),
            R("vehicles.light_glow", "Gameplay", "Vehicles"),
            R("vehicles.fog_lights", "Gameplay", "Vehicles"),
            R("controls.bike_stick", "Gameplay", "Vehicles"), // [sa] BIKESTICK
            R("game.scene_skip", "Gameplay", "Missions and saves"), // [sa] SCENESKIP
            R("game.lowrider_timing", "Gameplay", "Missions and saves"), // [sa] LOWRIDERTIMING
            R("save.auto", "Gameplay", "Missions and saves"),
            R("save.mission", "Gameplay", "Missions and saves"),
            R("save.before", "Gameplay", "Missions and saves"),
            A("mods.hot_reload_world", "Gameplay", "Mods"), // [sa] data mods are read again while playing
            A("mods.fonts", "Gameplay", "Mods"),

            // ---- General: the menus, languages, profiles, recording, start-up, memory ----
            R("ui.scale", "General", "Interface"),
            RL("ui.menu_fit", "General", "Interface", "Menu row height"),
            R("ui.help_panel", "General", "Interface"),
            R("ui.trainer_menu", "General", "Interface"), // [sa] F5 / Insert / the pad chord / the touch button: the trainer menu on or off
            R("game.typed_cheats", "General", "Interface"), // [sa] TYPEDCHEATS: beside the trainer
            R("touch.menus", "General", "Interface"),
            R("game.language", "General", "Language"),
            R("ui.language", "General", "Language"), // [sa] the menus' language (ui/gametext.h)
            R("profiles.selected", "General", "Profiles"),
            R("profiles.load", "General", "Profiles"),
            R("profiles.save", "General", "Profiles"),
            R("profiles.new", "General", "Profiles"),
            R("profiles.default", "General", "Profiles"),
            R("advanced.reset_all", "General", "Profiles"),
            R("display.skip_intro", "General", "Start-up"),
            R("game.fast_loading", "General", "Start-up"),
            R("record.toggle", "General", "Recording"),
            R("record.open_folder", "General", "Recording"),
            RL("record.fps", "General", "Recording", "Video frame rate"),
            RL("record.size", "General", "Recording", "Video resolution"),
            RL("record.quality", "General", "Recording", "Video quality"),
            R("record.indicator", "General", "Recording"),
            RL("record.max_minutes", "General", "Recording", "Split files after"),
            R("record.encoder", "General", "Recording"),
            A("profiles.delete", "General", "Profiles"),
            A("profiles.export", "General", "Profiles"),
            A("profiles.import", "General", "Profiles"),
            A("profiles.restore", "General", "Profiles"),
            A("ui.menu_sheet", "General", "Interface"),
            A("ui.tune_chips", "General", "Interface"),

            // ---- Support: for bug reports and testing; last, folds closed ----
            R("limits.use.model_ids", "Support", "Capacity in use"),
            R("limits.use.txd_slots", "Support", "Capacity in use"),
            R("limits.use.col_slots", "Support", "Capacity in use"),
            R("limits.use.new_cars", "Support", "Capacity in use"),
            R("limits.use.new_objects", "Support", "Capacity in use"),
            R("limits.use.new_peds", "Support", "Capacity in use"),
            R("limits.use.extra_dir", "Support", "Capacity in use"),
            R("limits.use.ptr_single", "Support", "Capacity in use"),
            R("limits.use.ptr_double", "Support", "Capacity in use"),
            R("limits.use.visible", "Support", "Capacity in use"),
            R("limits.use.lod_list", "Support", "Capacity in use"),
            R("limits.use.rw_instances", "Support", "Capacity in use"),
            RL("limits.use.stream", "Support", "Capacity in use", "Model memory in use"),
            R("limits.use.archives", "Support", "Capacity in use"),
            R("limits.use.coronas", "Support", "Capacity in use"),
            R("limits.use.heap", "Support", "Capacity in use"),
            R("limits.use.pools", "Support", "Capacity in use"),
            R("bugshot.before", "Support", "Bug capture"),
            R("bugshot.after", "Support", "Bug capture"),
            R("bugshot.width", "Support", "Bug capture"),
            R("debug.button", "Support", "Bug capture"),
            R("debug.capture", "Support", "Bug capture"),
            R("debug.share", "Support", "Bug capture"),
            R("diag.error_limit", "Support", "Reports and debug"),
            R("diag.freeze_s", "Support", "Reports and debug"),
            R("graphics.perf_overlay", "Support", "Reports and debug"),
            R("debug.overlay_page", "Support", "Reports and debug"),
            R("env.SA_STREAM_CAP", "Support", "Overrides"),
            R("env.SA_HOST_TEX_DROP", "Support", "Overrides"),
            R("env.SA_TEX_ARENA", "Support", "Overrides"),
            R("env.SA_TEX_ARENA_STREAM", "Support", "Overrides"),
            R("env.SA_MEMPROBE", "Support", "Overrides"),
            R("env.SA_TXD_DEDUPE", "Support", "Overrides"),
            R("env.SA_NEWIDS_TXD_SHARE", "Support", "Overrides"),
            R("env.SA_ALPHA_EXTRA", "Support", "Overrides"),
            R("env.SA_MODDRAW_BUDGET_AUTO", "Support", "Overrides"),
            R("env.SA_MODDRAW_BUDGET_MB", "Support", "Overrides"),
            R("env.SA_MODDRAW_WORKERS", "Support", "Overrides"),
            R("env.SA_MODDRAW_MATLIT", "Support", "Overrides"),
            R("env.SA_MODDRAW_CHASSIS_VLO", "Support", "Overrides"),
            R("env.SA_MODDRAW_ENV_TME", "Support", "Overrides"),
            R("env.SA_MENU_COMPACT", "Support", "Overrides"),
        };
#undef R
#undef RL
#undef A
#undef AL
#undef ALSO

        const std::unordered_map<std::string, Place> &layoutTable()
        {
            static const std::unordered_map<std::string, Place> t = [] {
                std::unordered_map<std::string, Place> m;
                int rank = 0;
                for (const Row &r : kRows)
                {
                    if (r.also)
                    {
                        ++rank; // alsoTable() counts the same way
                        continue;
                    }
                    Place p;
                    p.cat = r.cat, p.sub = r.sub, p.group = r.group, p.label = r.label, p.rank = rank++, p.mapped = true;
                    m[r.key] = std::move(p);
                }
                return m;
            }();
            return t;
        }

        // the second places (ALSO), by key; the rank is the table's, as above
        const std::vector<std::pair<std::string, Place>> &alsoTable()
        {
            static const std::vector<std::pair<std::string, Place>> t = [] {
                std::vector<std::pair<std::string, Place>> v;
                int rank = 0;
                for (const Row &r : kRows)
                {
                    if (r.also)
                    {
                        Place p;
                        p.cat = r.cat, p.sub = r.sub, p.rank = rank, p.mapped = true;
                        v.emplace_back(r.key, std::move(p));
                    }
                    ++rank;
                }
                return v;
            }();
            return t;
        }

        // Which groups are about one kind of device (the sub-category, or the heading inside Advanced). A group that is not here is
        // always shown; tools/f2_layout_check.py asks for a line when a new group of Controls has none.
        const std::pair<const char *, Device> kDevices[] = {
            {"On-screen buttons", Device::Touch}, {"Button look", Device::Touch}, {"Touch camera", Device::Touch},
            {"Touch gestures and vibration", Device::Touch}, {"Remap on-screen buttons", Device::Touch},
            {"Movement keys", Device::Keys}, {"Action keys", Device::Keys}, {"Vehicle keys", Device::Keys}, {"Vehicle stick keys", Device::Keys}, {"Camera keys", Device::Keys}, {"Aircraft keys", Device::Keys}, {"Mouse", Device::Keys},
            {"Mouse and keyboard", Device::Keys}, {"Menu and tool keys", Device::Keys}, {"Tool keys", Device::Keys},
            {"Item keys", Device::Keys}, {"Riding keys", Device::Keys}, {"Camera and D-pad keys", Device::Keys},
            {"Gamepad", Device::Pad}, {"Players", Device::Pad}, {"Remap buttons", Device::Pad}, {"Menu chord", Device::Pad},
            {"Gamepad shortcuts (hold Back +)", Device::Pad}, {"Pad buttons", Device::Pad},
            {"Pad in vehicles (Triggers as pedals)", Device::Pad}, {"Sticks and triggers", Device::Pad},
        };

        std::unordered_map<std::string, Place> g_gameRows;
        std::vector<std::pair<std::string, Place>> g_gameAlso; // the second places a game names (GameRow::also)

        // an old page name -> its category (and the sub-category to open)
        struct PageAlias
        {
            const char *page, *cat, *sub;
        };
        const PageAlias kAliases[] = {
            {"Display", "Display", ""},       {"Image", "Graphics", ""},          {"Sound", "Audio", ""},
            {"Game", "Gameplay", ""},         {"Keyboard & mouse", "Controls", "Movement keys"},
            {"Controllers", "Controls", "Gamepad"}, {"Touch controls", "Controls", "On-screen buttons"},
            {"Interface", "General", "Interface"}, {"Language", "General", "Language"}, {"Profiles", "General", "Profiles"},
            {"System", "General", ""},        {"Recording", "General", "Recording"},
            {"Expert", "Support", ""},        {"Overrides", "Support", "Overrides"},
            {"Edit layout", "Customize screen", "On-screen buttons"}, {"Touch layout", "Customize screen", "On-screen buttons"},
            {"HUD", "Customize screen", "HUD"}, {"HUD parts", "Customize screen", "Move HUD parts"},
        };

        // the first page, in this order
        const std::vector<std::string> kCategories = {"Customize screen", "Display", "Graphics", "Audio", "Controls", "Gameplay", "General", "Support"};
    }

    const std::vector<std::string> &categories() { return kCategories; }

    void setGameRows(const std::vector<GameRow> &rows)
    {
        int rank = -static_cast<int>(rows.size());
        for (const GameRow &r : rows)
        {
            Place second;
            Place &p = r.also ? second : g_gameRows[r.key];
            p.cat = r.cat, p.sub = r.sub, p.group = r.group, p.label = r.label, p.rank = rank++, p.mapped = true;
            if (r.also)
                g_gameAlso.emplace_back(r.key, std::move(second));
        }
    }

    const Place &placeOf(const Spec &s)
    {
        if (const auto own = g_gameRows.find(s.key); own != g_gameRows.end())
            return own->second;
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
            it->second.cat = cat.empty() ? "General" : cat;
            it->second.sub = s.section.empty() ? "Other" : s.section;
            it->second.rank = 100000 + static_cast<int>(extra.size());
        }
        return it->second;
    }

    std::vector<Place> settingPlaces(const Spec &s)
    {
        std::vector<Place> v = {placeOf(s)};
        for (const auto *table : {&alsoTable(), &std::as_const(g_gameAlso)})
            for (const auto &[key, place] : *table)
                if (key == s.key)
                {
                    v.push_back(place);
                    v.back().label = v.front().label;
                }
        return v;
    }

    Device deviceOf(const Place &p)
    {
        for (const auto &[name, device] : kDevices)
            if ((p.sub == "Advanced" ? p.group : p.sub) == name)
                return device;
        return Device::Any;
    }
    const char *deviceTag(Device d) { return d == Device::Touch ? "touch" : d == Device::Keys ? "keys" : d == Device::Pad ? "pad" : ""; }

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
            if (!s.hidden && !layoutTable().count(s.key)) // a hidden row (a partner key, a control name) is never listed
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
