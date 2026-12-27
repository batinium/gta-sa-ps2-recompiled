// The words of the settings search (settings_search.h). One line for each thing a player may look for: how people say it, then the
// settings it means, the best one first. All three games are in one list; a key a game does not have is passed over. The label, the page
// and the help are searched anyway: a word that stands in the label needs no line here. The phrases are translated like every text of the
// menus (src/ui/lang): a language lists its own words, not a translation word for word.
#include "ui/gametext.h" // TR_NOOP
#include "ui/settings_search.h"

namespace ui::search
{
    const Words kWords[] = {
        // the buttons on the screen
        {TR_NOOP("move buttons, button position, edit buttons, customize controls, edit controls, drag buttons, touch layout, hide buttons"), "touch.edit game.edit_layout touch.layout touch.reset"},
        {TR_NOOP("buttons, button"), "touch.edit game.edit_layout touch.scale touch.mode touch.opacity controls.prompts"},
        {TR_NOOP("button size, bigger buttons, smaller buttons, buttons too small"), "touch.scale touch.edit game.edit_layout touch.top_scale"},
        {TR_NOOP("transparent buttons, button transparency, see through, hide buttons, buttons invisible"), "touch.opacity touch.mode touch.top_opacity"},
        {TR_NOOP("touch controls, touchscreen, virtual buttons, on-screen buttons, buttons are gone"), "touch.mode touch.scale touch.edit"},
        {TR_NOOP("left-handed, swap sides"), "touch.hand"},
        {TR_NOOP("joystick, thumbstick, analog stick"), "touch.stick_float pad.deadzone_left controls.foot_stick"},
        // the HUD
        {TR_NOOP("hud parts, move hud, move hud parts"), "display.radar display.hud_weapon display.hud_money display.hud_bars display.hud_clock display.hud_wanted display.hud_help display.hud_*"},
        {TR_NOOP("hud, hud size, interface position"), "display.hud_show display.hud display.hud_layout display.hud_corner_edges display.hud_reset"},
        {TR_NOOP("minimap, map position, move map, radar, radar position"), "display.radar controls.map_key bully.key_map"},
        {TR_NOOP("health, armour, life bar"), "display.hud_bars controls.aim_health_bar"},
        {TR_NOOP("ammo, gun icon"), "display.hud_weapon"},
        {TR_NOOP("stars, police"), "display.hud_wanted"},
        {TR_NOOP("cash, dollars"), "display.hud_money"},
        // speed
        {TR_NOOP("fps, frame rate, frames per second, fps limit, unlock fps, 60 fps, smooth"), "display.frame_cap display.fps bully.frame_rate display.fps_counter display.framegen display.lsfg"},
        {TR_NOOP("stats, statistics, performance overlay, fps counter, frame time"), "display.fps_counter display.fps_counter_style"},
        {TR_NOOP("lag, slow, performance, stutter, choppy, low fps, faster, runs badly, optimize"), "profile.level presets.fast graphics.look display.scale bully.resolution display.frame_cap display.fps bully.frame_rate display.render_pct display.upscaler graphics.draw_distance bully.draw_distance"},
        {TR_NOOP("hot, battery, overheating"), "display.hot_30 profile.level presets.fast display.frame_cap display.fps bully.frame_rate"},
        {TR_NOOP("tearing"), "display.vsync"},
        // the picture
        {TR_NOOP("blurry, blur, pixelated, sharp, resolution, bad quality, unclear"), "display.scale bully.resolution display.render_pct bully.upscaler_quality display.upscaler display.upscale_sharpness display.msaa bully.edge_smoothing graphics.motion_blur bully.depth_of_field enhance.reduce_postfx display.aniso"},
        {TR_NOOP("jagged edges, anti-aliasing, antialiasing"), "display.msaa bully.edge_smoothing"},
        {TR_NOOP("full screen, windowed, window mode, borderless"), "display.window bully.full_screen"},
        {TR_NOOP("black bars, stretch, widescreen, aspect ratio, 16:9, 4:3, fill screen, wide screen"), "display.aspect display.cutscene_bars display.hud"},
        {TR_NOOP("rotate screen, portrait, landscape"), "display.orientation"},
        {TR_NOOP("fog, far away, pop-in, view distance"), "graphics.draw_distance bully.draw_distance enhance.draw_distance bully.fog enhance.far_fog graphics.view_distance bully.view_distance"},
        {TR_NOOP("shadows, bloom, effects, filter, colours, orange"), "graphics.look graphics.glow enhance.reduce_postfx display.colour graphics.crt_filter"},
        // sound
        {TR_NOOP("sound, loud, quiet, mute, no sound, music"), "audio.volume bully.volume audio.music_volume audio.sfx_volume audio.movie_volume audio.output"},
        {TR_NOOP("radio, change station"), "controls.radio_wheel keys.drive_radio audio.music_volume audio.user_tracks audio.user_tracks_vc"},
        {TR_NOOP("own music, mp3"), "audio.user_tracks audio.user_tracks_vc"},
        // text
        {TR_NOOP("language, translation, subtitles, text language"), "ui.language game.language"},
        {TR_NOOP("subtitles, captions, text too small"), "display.hud_help game.language ui.scale"},
        {TR_NOOP("menu too small, menu size, font size, bigger text"), "ui.scale ui.menu_fit"},
        // the camera and aiming
        {TR_NOOP("invert camera, inverted, invert y, upside down, up and down swapped"), "pad.invert_y touch.look_invert controls.mouse_invert_y mouse.invert_y bully.mouse_upside_down pad.invert_x controls.gyro_invert_y"},
        {TR_NOOP("sensitivity, camera speed, turn speed, mouse speed, camera too fast, camera too slow"), "controls.mouse_sens mouse.sensitivity bully.mouse_speed touch.look_sens pad.camera_speed controls.gyro_sens bully.aim_speed mouse.car_sensitivity"},
        {TR_NOOP("auto aim, lock on, targeting, aim assist"), "controls.auto_lock controls.aim_mode bully.aim_mode bully.aim_style mouse.free_aim pad.free_aim"},
        {TR_NOOP("gyroscope, tilt, motion controls"), "controls.gyro_mode controls.gyro_sens"},
        // keys and controllers
        {TR_NOOP("controller, gamepad, joypad, xbox, playstation, dualshock, bluetooth"), "controls.pad_layout pad.layout controls.pad_roles controls.pad_slot1 controls.prompts enhance.prompts"},
        {TR_NOOP("keyboard, keys, key bindings, change keys, remap, rebind, wasd"), "controls.keymap controls.keymap_page keys.move_up bully.key_forward controls.k_* keys.* bully.key_* controls.padmap_*"},
        {TR_NOOP("vibration, vibrate, rumble, haptic"), "pad.vibration touch.haptics pad.driving_vibration"},
        {TR_NOOP("sprint, run, running"), "controls.k_sprint controls.sprint_hold keys.cross pad.cross bully.key_run touch.sprint_toggle controls.pad_l3"},
        {TR_NOOP("walk, slowly"), "controls.k_walk controls.walk_mode keys.walk bully.key_walk"},
        {TR_NOOP("button icons, button symbols, wrong buttons"), "controls.prompts enhance.prompts touch.icons"},
        {TR_NOOP("console icons, ps2 icons, original icons, playstation buttons"), "enhance.prompts controls.prompts touch.icons"},
        {TR_NOOP("two players, second player, split screen, coop"), "coop.start game.multiplayer_page controls.pad_slot2"},
        {TR_NOOP("online, play with friends, lan, network"), "game.multiplayer_page"},
        // the game
        {TR_NOOP("save, saving, load game, savegame, save slot, memory card"), "game.save_here game.saves_page save.auto game.load_page controls.quicksave_key controls.quickload_key save.mission save.before save.files"},
        {TR_NOOP("traffic, cars, number of cars"), "game.traffic_density enhance.traffic"},
        {TR_NOOP("people, pedestrians, crowds"), "game.ped_density enhance.peds"},
        {TR_NOOP("cheats, trainer, god mode"), "ui.trainer_menu controls.trainer_key game.typed_cheats"},
        {TR_NOOP("skip intro, logos, start faster"), "display.skip_intro env.*_SKIP_MOVIES game.fast_loading"},
        {TR_NOOP("mods, memory, ram, out of memory, crash"), "game.ram_mb game.limits graphics.model_memory graphics.model_memory_auto mods.fonts"},
        {TR_NOOP("trophies"), "game.achievements_page"},
        {TR_NOOP("film, clip, capture video"), "record.toggle controls.record_key"},
        {TR_NOOP("photo, take picture"), "controls.screenshot_key"},
        {TR_NOOP("close game, exit, leave"), "game.exit"},
        {TR_NOOP("factory settings, default settings, start over"), "advanced.reset_all"},
        {TR_NOOP("new missions, extra missions, wii, santa, classes"), "game.scholarship game.scholarship_unfinished"},
    };
    const size_t kWordsCount = sizeof kWords / sizeof *kWords;

    // Before the pages were put in order (0.1.3)
    const Old kOld[] = {
        {"touch.edit game.edit_layout", TR_NOOP("Edit layout"), TR_NOOP("Touch layout")},
        {"touch.reset", TR_NOOP("Reset layout"), TR_NOOP("Touch layout")},
        {"touch.layout", TR_NOOP("Load layout"), TR_NOOP("Touch layout")},
        {"touch.icons touch.icons_import", "", TR_NOOP("Touch layout")},
        {"touch.scale", TR_NOOP("Size"), "Controls, Touch"},
        {"touch.opacity", TR_NOOP("Opacity"), "Controls, Touch"},
        {"touch.style", TR_NOOP("Style"), "Controls, Touch"},
        {"touch.hand", TR_NOOP("Layout"), "Controls, Touch"},
        {"touch.top_scale touch.top_opacity", "", "Controls, Advanced, Touch"},
        {"touch.*", "", "Touch"},
        {"touch.double_tap_fire touch.two_finger_aim touch.weapon_swipe", "", TR_NOOP("Touch gestures")},
        {"display.hud", TR_NOOP("HUD"), "Display, Window"},
        {"display.fps_counter", TR_NOOP("Show FPS counter"), "Display, Window"},
        {"display.fps_counter_size", TR_NOOP("FPS counter size"), "Display, Advanced, Frame rate"},
        {"display.fps_counter_style", TR_NOOP("FPS counter text"), "Display, Advanced, Frame rate"},
        {"display.fps_counter_style", TR_NOOP("Details with the frame rate"), ""},
        {"display.hud_corner_edges", TR_NOOP("Corners at the picture's edges"), "Display, HUD"},
        {"display.radar display.hud_*", "", "Display, Advanced, HUD parts"},
        {"controls.walk* controls.k_walk controls.foot_stick", "", TR_NOOP("Walking")},
        {"keys.cam_*", "", "Camera keys"},
        {"keys.dpad_*", "", "D-pad keys"},
        {"pad.layout", "", "Pad buttons"},
        {"enhance.prompts", "", "General, Interface"},
        {"pad.vibration pad.driving_vibration", "", TR_NOOP("Vibration")},
        {"enhance.driveby_rate", "", "Combat"},
        {"ui.show_all_controls", TR_NOOP("Show all controls"), ""},
        {"env.*_SAVE_SHOTS env.*_EVEN_RUN", "", "Support, Overrides"},
    };
    const size_t kOldCount = sizeof kOld / sizeof *kOld;

    const char *const kCommon[] = {
        TR_NOOP("Move buttons"), TR_NOOP("Button size"), TR_NOOP("HUD"), TR_NOOP("Minimap"), TR_NOOP("Frame rate"), TR_NOOP("Resolution"), TR_NOOP("Full screen"),
        TR_NOOP("Volume"), TR_NOOP("Camera speed"), TR_NOOP("Invert camera"), TR_NOOP("Vibration"), TR_NOOP("Controller"), TR_NOOP("Keyboard"), TR_NOOP("Language"), TR_NOOP("Save"),
    };
    const size_t kCommonCount = sizeof kCommon / sizeof *kCommon;
}
