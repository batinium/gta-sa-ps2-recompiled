# Controls

Keyboard, mouse and gamepad (anything SDL3 knows) drive one emulated PS2 DualShock 2 in analog mode. A gamepad maps
straight onto the PS2 pad (A / Cross = Cross ...). The keyboard and mouse use the **modern PC layout** below, which
depends on what CJ is doing: the game's pad has different jobs for the same buttons on foot and in a vehicle, so the
host reads the player's state from game memory (on foot / car / bike / boat / aircraft / menu) at every pad poll and
maps the keys to the right buttons. `SA_KEYMAP=legacy` (or Settings > Controls > Movement keys > Key layout) brings back the
old fixed mapping (see the end).

On a **phone or tablet** a USB or Bluetooth keyboard and mouse use the same layout; the on-screen controls hide while you use
them and a touch brings them back (Settings > Controls > On-screen buttons > Keyboard and mouse: Auto / On / Off; docs/ANDROID.md "Keyboard and mouse").
While you play with them the mouse aims freely, as on a computer, even with Auto lock-on On (the phone's default); a finger or a pad
brings the lock-on back.

## Modern PC layout (default)

| Key / mouse | On foot | In a vehicle (car, bike, boat, aircraft) | Menus (pause menu etc.) |
|---|---|---|---|
| W / S | move forward / back (left stick) | accelerate / brake, then reverse (Cross / Square; bike: pedal; heli: ascend / descend) | up / down |
| A / D | move left / right | steer (left stick X) | left / right |
| Shift | sprint (Cross), held or tapped ([Sprinting](#sprinting)); also skips [scenes](#skipping-scenes), as Enter and Space do | nothing | select (Cross) |
| Left Alt | walk slowly with the movement keys, while held ([Walking slowly](#walking-slowly)) | - | - |
| Space | jump / climb (Square) | handbrake (R1) | select (Cross) |
| F | enter a vehicle, use (Triangle) | get out (Triangle) | back (Triangle) |
| Mouse | camera (direct yaw / pitch) | camera: third-person view turns with the mouse (yaw and pitch), holds 2 s, then re-centres behind the vehicle; other views / turret: right stick | point at a row or a tab: the highlight follows (the cursor is shown) |
| Left mouse | punch / fire (Circle) | vehicle weapon (Circle) | select the row or tab under the pointer (Cross) |
| Right mouse | aim while held (R1; free aim with firearms; Settings: hold / toggle) | driving a car / bike with a pistol or SMG: free drive-by, aimed with the mouse (see below); otherwise L1 | back (Triangle); on the map screen the blip menu |
| Left Ctrl | same as left mouse | same as left mouse | - |
| Q / E | previous / next weapon (L2 / R2) | look left / right (L2 / R2) | - |
| Mouse wheel | previous / next weapon (L2 / R2) | radio station: up next, down previous (D-pad up / down) | up / down; on a row with a value (switches, volumes) and on the tabs: left / right |
| C | crouch (L3) | - | - |
| B, middle mouse | look behind (R3) | look behind (L2 + R2) | - |
| G | your gang: join me / follow (D-pad up; see [Your gang](#your-gang)) | - | - |
| H | your gang: wait here (D-pad down) | horn (L3) | - |
| 2 | - | vehicle mission / landing gear (R3): start / stop taxi, vigilante, paramedic, firefighter and other vehicle missions; toggle plane gear | - |
| X | L1 ("fire when targeting"; also needed for cheat codes) | next drive-by weapon (car, bike; `controls.k_veh_weapon_next`) | - |
| Z | - | previous drive-by weapon (car, bike; `controls.k_veh_weapon_prev`) | - |
| V | camera mode (Select) | camera mode (Select) | Select |
| Y / N | the game's yes / no questions: yes / no; without one, the answer to people who talk to CJ (see below) | - | the Yes / No (Save / Cancel) rows of a question page |
| Arrow keys | D-pad (gang commands, yes / no) | cars: D-pad radio up / down; in a jump, aircraft and bikes: lean forward / back (nose down / up, stoppie / wheelie). Keypad 8 / 2 also tilt in any vehicle | up / down / left / right |
| Enter | - | - | select (Cross); on the map screen: legend |
| M | map: opens the pause menu on the zoomed map | the same | on the map screen: closes the pause menu |
| the letters of a cheat word | the cheat (TRAINER.md "Typed cheat codes") | the same | - |
| Esc | Start (pause) | Start | Start (close the pause menu) |
| Backspace | - | - | back (Triangle) |
| I J K L | camera up / left / down / right | right stick: vehicle equipment, including hydraulics and the Hydra's nozzles | - |
| , / . / / | - | left signal / right signal / hazards in a car | - |
| Alt + Enter | full screen | | |

The letters of a cheat word keep their usual jobs while you type: an H or G on the way tells your gang to wait or to follow, and the seven words with
an M as first or second letter (MUNASEF, for one) open the map; close it with M and type on.

**Flying.** Plane: W thrust, S brake, Arrow down (or keypad 2) pulls the nose up, Arrow up (keypad 8) pushes it down, A / D roll, Q / E rudder. Helicopter: W up, S
down, the arrows tilt forward and back, A / D tilt to the sides, Q / E turn. Pad: Cross, Square, the left stick, L2 / R2. The same keys and the
aircraft touch buttons steer a **remote-controlled** vehicle (Zero's missions, such as Supply Lines), although CJ himself stands beside it;
`SA_REMOTE_KEYS=0` goes back to the on-foot keys there. The toy plane's guns are L1: right mouse as the game says, and left mouse too while it moves. At rest left
mouse is Circle, the game's self-destruct.
In **Modern PC**, press **X** for primary fire or **Shift** for secondary fire on aircraft with both weapons.
Set either key under **F2 > Controls > Aircraft keys**. **Default** keeps the existing Fire / attack or Aim binding alongside
the keyboard shortcut. Ctrl still works for primary fire. X and Shift yield to other aircraft bindings. **Fly with mouse** is off by default under the same group. Captured mouse movement
moves the aircraft's virtual stick. Hold **Look behind** (B by default, or middle mouse) to move the camera instead.
Keyboard, gamepad and touch controls remain available. Move the mouse back toward its starting position to center the stick.
For the flying school's barrel roll, keep accelerating and hold steer left after the first ring. The lesson still judges
the maneuver and the next ring.

The throttle help of "Supply Lines" also says how to climb; other toy planes, and your first planes and helicopters, show it as a message at the right.
**Tilting a bike or a car.** Arrow down (keypad 2) leans back for a wheelie, Arrow up (keypad 8) leans forward for a stoppie; in a jump the same keys tip a
car's nose. On the ground a car's Arrow up / down stay the radio. The flying, driving and bike schools name these keys in their lessons ("hold (Arrow
down)" instead of "pull back on the left analog stick").
A gun that CJ is fixed to (the minigun on the roof in "Air Raid") is aimed with the mouse or a drag on the touch screen (`SA_FPAIM_ATTACHED=0`: only
with the sticks).

After the dance, aim at the DJ and use the positive reply, **Y** by default. If Y is bound to another action, free it
under Controls first. The negative reply is N.

**Yes / no questions.** **Y** answers yes and **N** no to the game's own questions: the save, load, delete and new game
questions of the menus (Y picks Yes or Save Game, N picks No or Cancel), and help texts that name a button for each answer
("~>~ YES or ~<~ NO" in missions, "Buy / Back" in the clothes, food, tattoo and car shops, "Press ... to buy this property", where
N does nothing). On the keyboard those help texts say (Y) and (N) instead of the pad buttons; the pad buttons and the arrow keys
still work. Y and N are taken only while such a question shows, so a game key bound to them works the rest of the time.
On foot without such a question Y and N are the D-pad's right and left: the friendly and the unfriendly answer to people who talk to CJ. A key
you gave to something else keeps that job alone (`SA_TALK_KEYS=0`: arrow keys only). `SA_YESNO_KEYS=0` turns all of it off; not with the old key
layout.

### Changing the Modern keys

Open **F2 > Controls** and select a key row. The row shows the current binding. Press a new key to change it, or right-click the key box
to clear it. The **Keyboard map** under Menu and tool keys shows what uses a key now. The same controls are available from
F5 > Settings > Controls. Changes are saved in `sa.ini`.

- **Movement keys** contains forward, back, left, right, sprint, jump, crouch and walk. **Action keys** contains enter / exit,
  fire, aim, fire when targeting, look behind, weapon left / right and the two gang commands.
- **Vehicle keys** contains handbrake, horn / hydraulics switch, vehicle mission / landing gear, camera mode, previous / next
  drive-by weapon and the turn signals. **Vehicle stick keys** contains the four right-stick directions and lean forward / back.
- **Camera keys** contains the four on-foot camera directions. The mouse still turns the camera. The same default I/J/K/L keys
  can serve the separate vehicle right-stick actions. Lean defaults to Arrow up / down and is useful on keyboards without a number pad.
  Keypad 8 / 2 remain alternate tilt keys. In a car on the ground, the arrows still operate the radio.
- Menu arrows, Enter, Backspace and Esc have fixed navigation roles. The mouse wheel also changes weapons or radio stations in context.
  Dancing accepts arrows, movement keys or the D-pad, and the lowrider contest accepts arrows. Y/N answer game questions and
  on-foot conversation when available. Tool and map keys have their own rows. Some fixed aliases remain active after rebinding.
- **PS2 layout** locks the Modern action rows and uses the fixed layout below. Switch back to Modern PC to restore your saved bindings.
  `SA_BINDABLE_GAMEPLAY_KEYS=0` restores the previous fixed on-foot camera and vehicle tilt keys.

### Your gang

| | Keyboard | Pad, touch |
|---|---|---|
| Recruit | aim at a gang member (right mouse), press **G** | aim, D-pad up |
| Follow me | **G** without aiming | D-pad up |
| Wait here | **H** | D-pad down |
| Send them away | hold G or H for a second | hold D-pad up or down |

To change the keyboard keys, open **F2 > Controls > Action keys**. In **Modern PC**, bind **Gang: join me / follow** and **Gang: wait here** there.
The gang recruitment hint uses those bindings on the keyboard. Gamepads keep their D-pad prompts.
Tap the first while aiming to recruit, or without aiming to call your group. Tap the second to tell them to wait. Hold either key to send them away.
The arrow keys up and down do the same, in the PS2 key layout too. That layout shows fixed keys on the binding rows. Switch **Key layout** to
*Modern PC* to change them.

On a gamepad, *Classic* and *Modern* both use D-pad up and down. With **Key layout** set to *Modern PC*, open **F2 > Controls > Advanced > Remap buttons** and
set **Remap D-pad up** or **Remap D-pad down** to the pad button you want. These rows remap the PS2 buttons for the whole game, including other
uses such as radio and menu navigation. The touch controls keep their own buttons. There is no separate dismiss binding: hold the same direction.

Only members of your own gang join, and how many depends on CJ's respect. With free
aim (no lock-on) it is the Grove member under the crosshair with a firearm or empty hands (`SA_GANG_AIM=0`: only a locked target; `SA_GANG_RECRUIT=0`: firearm-only targeting). The second counts the same at every
frame rate (`SA_GANG_HOLD=0`: 30 frames, however short they are).

### Dancing and the lowrider contests

Dancing asks for the four PlayStation buttons. With a keyboard, an Xbox or a Nintendo pad the game shows arrows instead: up is Triangle, down Cross, left
Square, right Circle. The **arrow keys**, **W A S D** and the **D-pad** press them; the old keys and the pad's four buttons work as before. With a
PlayStation pad and on the touch screen you see the PlayStation buttons. The lowrider contest always showed arrows: it takes the arrow keys, I J K L, a flick
of the mouse, or the right stick. `SA_DANCE_ARROWS=0`: PlayStation pictures for everybody in the dance.

Every key in the first three groups is rebindable: Settings (F2) > Controls, or `controls.k_<action>=<key code>`
in `sa.ini` (`forward`, `back`, `left`, `right`, `sprint`, `jump`, `crouch`, `use`, `fire`, `aim`, `l1`, `behind`,
`look_left`, `look_right`, `handbrake`, `horn`, `submission`, `camera`, `veh_weapon_prev`, `veh_weapon_next`, `walk`, `group_forward`, `group_back`; 0 = unbound; mouse buttons are codes 400 left, 401 right, 402
middle). The game's own
controller page (pause menu > Controller) shows the same diagrams.

*Vehicle mission / landing gear* (`controls.k_submission`, default 2 in Modern PC, V in Legacy) starts or stops vehicle missions
and toggles a plane’s landing gear. The on-foot *Look behind* key also presses R3. If an existing `sa.ini` already uses 2
for a vehicle key, this action starts unbound. Set it in Settings (F2) > Controls > Vehicle keys.

### Keyboard map

Settings (F2) > Controls > Menu and tool keys > **Keyboard map** (Show) draws the keyboard with every key tinted by what uses it: game
controls (blue), the port's menu keys F2 / F5 / Insert / M / Esc (orange), the port's tool keys (teal: screenshot, bug capture,
recording, report page, F3 / F4), the keys the enabled mods' scripts react to (purple) and free keys. With **Tool keys** set to
*Chord* the tools sit on Ctrl+Shift + F8 (screenshot), + F9 (bug capture), + F12 (recording) and the plain F-keys show as free for
mods; *Plain F-keys* and *Off* show as set. The page reads your current bindings, so a rebound key shows where it went. Pick a key
(arrows, D-pad, click, tap) to see what it does and which mod uses it; Tab / Square / List switch to a list grouped by owner, which
a phone uses by itself. Esc, B / Circle and Start close it. A line under the tool-keys line names the pad's menu chord ("Pad: hold View,
press Menu opens the menu"; the buttons follow the pad in use). Mod keys come from the script scan, the mods' Settings pages and a
`keys =` line in the mod's `mod.ini` (docs/MODS.md "Mod keys"); each shows the mod that owns it, and a clash with a key of the port is
flagged. The pad moves from key to key with the D-pad or the left stick, L1 / R1 / L2 / R2 page the list and Square switches
picture and list. Details: docs/UX_MENUS.md section 3. `SA_KEYMAP_PAGE=0` removes it.

**Key names follow your keyboard layout.** Keys work by their place on the keyboard, but the menus, prompts and this map name the
letter, digit and punctuation keys as your layout types them: on a French AZERTY keyboard the key next to Tab reads A, on a German
one the key between T and U reads Z. The extra ISO key next to left Shift and the Japanese keys can be bound too. Switch the layout
while playing and the names follow. The question cards' Y and N are the keys that type Y and N. Saved keys and the key names mods
use stay the same on every keyboard. `SA_KEY_LAYOUT_NAMES=0` shows the US names everywhere.

### Controls page (F5 > Settings > Controls)

The same page rebinds too (F5 > Settings > **Controls (keys, mouse, pad)**, or F5 > Tools > Keyboard map): select a key and press Enter
(or click / tap it again) to give its action a new key, mouse button or wheel notch; **Actions** lists every key setting and the
mouse rows, **Controller** the pad's button remap (`controls.padmap_<button>`). These are the same settings as F2 > Controls, so
F2 shows the change at once. Esc / B cancels a wait; Delete / Triangle clears an optional key. `SA_CONTROLS_PAGE=0` keeps the page
read only. Details: docs/UX_MENUS.md "Controls page".

## Mouse

Click in the window: the mouse is captured (cursor hidden, raw relative motion). Esc, Alt+Tab / Cmd+Tab (focus loss), the
pause menu, the settings menu (F2) and every other overlay (trainer, Mod Bay, reports) release it. The mouse
buttons **and the wheel** only act while it is captured (the capturing click is not a shot).

**Taking the mouse back** (Settings > Controls > Mouse > Take the mouse back after menus, `controls.mouse_recapture`,
env `SA_MOUSE_RECAPTURE=0|1`, default On): when the menu / overlay closes or the window gets the focus back, the mouse is
captured again by itself, as soon as no mouse button is held (so nothing fires on its own). Esc gives it back only after the
pause menu it opened has closed; an Esc that opened nothing keeps the cursor free until a click. Off: the old behaviour, a
click is needed every time; until then the mouse does not turn the camera and the wheel does not change the weapon (the
"mouse stuck, the wheel works only after one shot" report of 2026-11-28: the cursor hides itself after 2 s, so nothing showed
that the mouse was free). Diagnostics: the control command `mouse capture` (and every bug capture's `state.txt`) shows
`want / captured / focused / menu`, the counts of click and automatic captures, `wheel_ignored` (wheel notches while not
captured) and the last 16 capture / release causes with their age (`menu@-5300ms,auto@-5200ms`). Checks:
`tools/mousecap_check.py` (the state machine, headless), `tools/weaponwheel_check.py` (hidden: every wheel notch changes the
weapon at the 30 fps cap, before and after a shot, with or without an animation mod).

On foot the mouse turns the camera directly (yaw and pitch of the game's camera, no stick in between; the camera holds
where you leave it instead of swinging back behind CJ). Holding the aim button (right mouse) with a firearm is free aim:
the game's auto lock-on is switched off for pistols, SMGs, shotguns, assault rifles, flamethrower and minigun (rifles and
launchers never locked), so the mouse aims; the lock-on search itself finds nothing, so no target marker shows, not even
for a frame (`SA_LOCK_SEARCH=1`: the older clear-after-the-fact). With free aim on, empty hands also keep the camera free of lock-on.

**Health bar on the aimed ped** (Settings > Gameplay > Aiming and camera > Health bar on aimed ped, `controls.aim_health_bar`, env `SA_AIM_HEALTHBAR=0|1`, On for a new install, Off for an existing sa.ini until chosen): the game only marks a lock-on target, so with free aim there was no feedback on who is hit. While the aim button is held on foot in free aim and the game holds no lock, the ped nearest to the line through the crosshair (a thin cone that widens with distance, the nearest one in front, alive, within the weapon's range or 15 metres with empty hands) gets a small arrow over its head, green to red with its health, or with `Aimed ped's health` on PS2 arrows three rotating health-coloured wedges around the target, or on Bar a bar in the look of the HUD's own health bar (armour above it when it has some). Mod peds work the same: the health comes from the ped itself. In multiplayer the bar over another player shows what that player's own game says, relative to their full health; the colour of the game's lock-on marker over them follows it too. The hidden-run command `aimbar` reports the target (model, name, source, health, armour, distance), the displayed fraction and whether the bar is visible. The host indicator waits for the native target marker to expire before appearing. Line of sight through walls is not tested.

**Auto lock-on** (Settings > Gameplay > Aiming and camera > Auto lock-on, `controls.auto_lock`, env `SA_AUTO_LOCK=0|1|2`) chooses
between that free aim and the game's lock-on. **Off**: the free aim above, the mouse aims. **On**: the game's own PS2 lock-on
for every weapon it normally locks with (pistols, SMGs, shotguns, assault rifles, flamethrower, minigun), exactly as with a
pad: the aim button picks the nearest target, the marker shows, the camera stays on the target. **Auto** (what an existing sa.ini keeps; a new install starts with Off on a computer, On on a phone or tablet): On while
the last input was a gamepad or the touch controls, Off once the keyboard or mouse was used last; it switches live, in the
middle of a fight too. While the game holds a lock the mouse / camera drag does not move the aim camera (as the right stick
does not on the console); let go of the aim button, or lose the target, and looking around works again. With no target in
range the aim is free: the mouse or the drag looks around as before. The touch controls' camera drag counts as touch input, so
on a phone or tablet Auto is On. The setting applies to the keyboard / mouse aim button; a pad's or the touch controls' R1
always uses the game's lock-on. `SA_FREEAIM` (above) still wins when set. In a
vehicle (car, bike, boat, helicopter, plane) the mouse turns the third-person camera directly in both axes (0.0025 rad
per count at sensitivity 5; pitch from straight down to low behind the vehicle, the game's own limits). The view stays
where the mouse leaves it for 2 s after the mouse stops (`SA_CAR_RECENTER_MS`, control command `carcam <ms>`; 0 = it
stays), then the game's own re-centring behind the vehicle takes over (only while moving; parked, the view stays) and
the view goes back to the game's over 0.3 s. While the mouse holds the view (on foot and in vehicles) the camera points
exactly where the mouse put it: the game's own per-frame pull on the angles (walking, re-centring, smoothing) no longer
shows as a wobble (`SA_CAM_EXACT=0`: the older behaviour, which wobbled; distance and collision stay the game's). On foot
the camera's wall collision is tested along that same view, so a camera held still near a wall stays still instead of
breathing in and out by a few centimetres at a varying frame rate (`SA_CAM_COLAIM=0` / control command `camcol 0`: as
before). Mouse counts are smoothed over about one frame: the counts of a frame go into a queue the camera takes from
smoothly, so a slow pan at a high frame rate does not step by whole counts (0.143 degrees) with empty frames between; it
adds about 5 ms of delay (`SA_MOUSE_SMOOTH=0` / control command `mouse smooth off`: raw counts; `SA_MOUSE_SMOOTH_MS` /
`mouse smooth <ms>`: a fixed time constant; touch drags are never smoothed). Starting to aim (on foot or the drive-by) keeps
the mouse's view from the very first frame: the game starts a new aim camera at CJ's (or the vehicle's) heading, and with the
view to the side, while walking one way and looking another, that one frame flashed a picture from behind him
(`SA_AIM_START_HOLD=0` / control command `aimstart 0`: as before). On foot the camera then eases to the aim's place and zoom in
a quarter of a second, and back when you let go, where the game cuts because CJ faces away from the view
(`SA_AIM_EASE=0` / control command `aimease 0`: the cut). The
other vehicle views (bonnet, bumper, turret) still drive the right stick. `SA_VEHICLE_MOUSE=0`: always the stick in
vehicles; `SA_VEHICLE_PITCH=0`: yaw only, as before. Settings: `controls.mouse_sens` (1-20, env `SA_MOUSE_SENS`, default 5 =
0.0025 rad per mouse count; where the stick is used, it tilts fully at 40 / sens counts per frame),
`controls.mouse_invert_y` (env `SA_MOUSE_INVERT_Y=1`; default off: mouse up looks up), `controls.radio_wheel` (env `SA_RADIO_WHEEL=0`
off: the wheel does nothing in vehicles; default on: wheel up = next station, down = previous, in cars, bikes, boats and
aircraft; at most one station per 180 ms, so a smooth-scrolling mouse or trackpad does not race through the stations,
`SA_RADIO_WHEEL_MS` sets that interval; with the aim button held in a car or on a bike the wheel changes the weapon in hand instead (pistol / SMG slots, `SA_CAR_WEAPON_WHEEL=0` off), and so does Shift + wheel without aiming, or the keys Previous / Next weapon (vehicle) (`controls.k_veh_weapon_prev` / `controls.k_veh_weapon_next`, default Z / X; Settings > Controls > Mouse > Change weapon in vehicles, `controls.vehicle_weapon_keys`, `SA_VEH_WEAPON_KEYS=0` = only aim + wheel; the `driveby` command's `wsteps=` counts the steps; a pad has no free button for it in a vehicle, so it is keyboard / mouse only); the game shows the name at once and tunes in about 1.3 s after the last step), `controls.mouse_look` (off: the mouse only shoots and aims; the sniper scope, the rocket launchers' first person views (also the heat-seeking one), the photo camera's viewfinder and the first-person camera turn with the mouse too, `SA_FPAIM_MOUSE=0` for the stick only (`SA_FPAIM_CAMERA=0`: only the photo camera and the heat-seeker), and a zoomed scope turns less per count),
`controls.aim_mode` (Settings > Gameplay > Aiming and camera > Aim mode: **Hold** (default) aims while the button is held and stops the
moment it is let go, for every weapon: free aim, sniper / rocket launcher first person, lock-on with fists, melee and
thrown weapons; **Toggle** (env `SA_AIM_TOGGLE=1`): on foot one press starts aiming and the next stops it, for mice and
trackpads that cannot hold the right button while the left one is pressed; the toggle is forgotten when the pause menu
or the settings menu opens, or CJ gets into a vehicle). The older `controls.aim_toggle` key is no longer read, so a saved
toggle is back to hold. `SA_MOUSELOOK=legacy` brings back the old
stick emulation with auto lock-on everywhere; `SA_FREEAIM=0` only the auto lock-on.

While the game has taken the controls away (cutscenes, and scripted scenes such as the drop-off in the alley at the start
of a new game, which use the ordinary follow camera) the mouse does not move the camera, as the right stick does not on the
console. `SA_MOUSELOOK_SCRIPTED=1`: the mouse turns the camera then too (the old behaviour).

## Menus with the mouse

The game's own menus take the mouse: the start menu, the pause menu and its pages (Game, Brief, Map, Stats, Controller, Audio,
Gallery, Display), the lists of save files and the yes / no cards. The cursor is free in a menu and the mouse buttons never
reach the game. Settings > Controls > Mouse > **Mouse in the game's menus** (`controls.menu_mouse`, env `SA_MENU_MOUSE=0|1`,
default On); Off leaves the keyboard and the pad as the only way through the menus.

| What | Mouse |
|---|---|
| Choose a row | point at it: the highlight goes there (in a page that is not entered yet, the first click enters it and chooses that row) |
| Open the row, change a switch, press Yes / No | left click (Cross) |
| Go back | right click (Triangle), one step as with the pad |
| Move up and down a list or a page (Stats, Brief) | wheel |
| Change a value (switches, the Audio volumes), go from tab to tab | wheel over the row, wheel over the tabs (left / right) |
| Go to a tab of the pause menu | left click on its name at the bottom: the game steps there with the D-pad, leaving an entered page first |

The keyboard and the pad work as before and win: the highlight follows the pointer again once the mouse moves. A touch is a
mouse (a tap is a click). The map screen keeps its own mouse (below); clicking a page's body that has no rows (Stats, Brief,
Map) presses Cross. Not done: dragging a volume bar (use the wheel or the arrows). When the menu closes, Settings > Controls >
Mouse > Take the mouse back after menus brings the camera mouse back as before. Control channel: `menumouse` (state: the
screen, the row, the tab; `menumouse rows` lists the rows and tabs with their boxes in the game's 640 x 448 picture); hidden
runs put the pointer there with `mapmouse X Y [buttons]`.

## Gyro aiming

Aim by turning the controller. Settings > Controls > Gyro aiming: **Gyro aiming** (Off, While aiming, Always; default Off),
**Gyro sensitivity** (1-20, default 5 = the camera turns as far as your hand, one to one) and **Invert gyro vertical** (the mouse's own
invert does not count for it). It works with the gyroscope of player 1's pad where SDL reports one (DualSense, DualShock 4, Switch Pro,
Steam Deck); with no such pad, on a phone or tablet, with its own gyroscope. While aiming means the aim held: on foot R1 (the touch AIM
button, the aim key), in a vehicle the drive-by aim. The turn goes into the same camera path as the mouse look, so **Mouse looks around**
(`controls.mouse_look`) must be on, as for the touch drag; the zoom scaling of a scope and the camera hold work as for the mouse, and the
right stick wins while it is pushed. The angle is rate times the time between the sensor's samples, so it is the same at any frame
rate; a turning rate under about 2 degrees a second (a pad's idle drift) counts as still.

Off means off: no sensor is opened. On a phone the sensor also stops while the app is in the background. Env: `SA_GYRO_MODE`
(0 / 1 / 2), `SA_GYRO_SENS`, `SA_GYRO_INVERT_Y`. Rules checked by `python3 tools/gyro_check.py`; a real pad and a phone's own sensor
are not checked yet.

## Steady camera

Settings > Gameplay > Aiming and camera > **Steady camera** (`controls.steady_camera`, env `SA_STEADY_CAMERA=1`; default off), for
players the camera's own movement makes sick. It works with keyboard / mouse, gamepad and touch. The third-person camera
(on foot, cars, bikes, boats, aircraft) then turns only when you turn it: it does not swing behind CJ or the vehicle, tilt
on slopes, roll, shake or widen its field of view at speed, and the idle camera never starts. It still follows your
position and stays out of walls. In a vehicle the look left / right / behind buttons work as before. After getting in or
out, aiming or a teleport the game frames the new view for one second. Cutscenes, scripted mission cameras and the other
vehicle views (bonnet, bumper, cinematic) are unchanged. Check: `tools/steadycam_check.py`.

## Free drive-by aiming

Driving a car or a motorbike with a pistol (9mm, silenced, Desert Eagle) or an SMG (Micro SMG, MP5, Tec-9) equipped: hold
the aim button (right mouse) and CJ leans out with the gun; a crosshair appears, the mouse (or the right stick) turns it all the way round (the arm animation follows: front, left, back, right)
and up / down, and the fire button (left mouse) shoots where the crosshair points. Let go and CJ sits back, the camera
goes on from there. Steering, throttle and the radio stay on their keys. Shotguns, rifles, heavy weapons and
throwables have no drive-by.

Settings > Gameplay > Aiming and camera > Free drive-by aiming (`controls.mouse_driveby`, env `SA_MOUSE_DRIVEBY=0`, live command
`driveby on|off`): on is the default. Off is the original PlayStation 2 drive-by: look left / right with L2 / R2 (Q / E)
and fire sideways, no aiming, and the aim button is the pad's L1 in vehicles. `SA_DRIVEBY_MOUSE=0` keeps the free
drive-by but turns its camera with the stick emulation.

With the mouse or touch the camera stays where the driving camera is while you aim: the same distance, height and field of
view, also as they change with the speed, so nothing zooms in when you press the aim button or out when you let go. Looking
up goes further than in the driving view (the view tilts). `SA_CARAIM_KEEP=0` (live command `caraim keep 0|1`) is the old
behaviour: the game's own drive-by camera, with a glide of 1.35 s in and out. An aim begun with a gamepad's L1 keeps that one.

The aim starts where you look: with the mouse camera turned to the side of or behind the vehicle, pressing aim starts the
aim at that heading (and CJ leans out to that side) instead of at the vehicle's front. `SA_CARAIM_CARRY=0` (live command
`caraim 0|1`) is the old behaviour: the aim always starts facing the front of the vehicle, with the drive-by camera.

The view stays where you aimed: letting go of the aim hands the heading back to the mouse camera, as if you had moved the
mouse there, instead of swinging the view back behind the vehicle; after the usual delay without mouse movement
(`SA_CAR_RECENTER_MS`, 2 s by default) the camera re-centres behind the vehicle as it always does (once the vehicle
moves; a parked vehicle's camera stays put, the game's own behaviour). Mouse / touch only;
with a pad the game's own behaviour stays. `SA_CARAIM_RETURN=0` (live command `caraim ret 0|1`) is the old behaviour.

How it works and the limits: the PS2 game's own driver drive-by is the fixed one and is unchanged and still works. The
free (aimed) drive-by is the game's gang drive-by, which the game gives the driver only while its "full weapon aiming while
driving" cheat is on; holding the aim button switches that cheat on and letting go switches it off and ends the drive-by (a
cheat typed in by the player is left on). The game's rules stay: the driver's seat only (not passengers), and only vehicles
the game allows (not helicopters, planes, boats or trains; there the button stays L1). The game's gate only looks at the
SMG slot, so with a pistol equipped and nothing in that slot, a placeholder sits there for the moment the drive-by starts
and is put back byte for byte. Aim with Toggle set still holds in vehicles.

## Map screen

Press **M** while playing, or pause (Esc), pick **Map** and press Enter (Cross): the zoomed map with the crosshair. M
closes it again. The game does the work; every device reaches its own buttons:

| What | Keyboard | Mouse | Gamepad | Touch |
|---|---|---|---|---|
| Move the crosshair / scroll | arrow keys or WASD | drag with the left button to move the crosshair under the pointer | D-pad or left stick | drag to move the crosshair |
| Zoom in / out | Q / E (or Page Up / Down) | wheel up / down | L2 / R2 | ZOOM IN / ZOOM OUT buttons |
| Marker on / off at the crosshair | Ctrl or C | a click puts the crosshair under the pointer and sets the marker there; with a marker already set, a click elsewhere moves it, a click on the marker removes it | Circle | tap the map; the Circle button |
| Legend on / off | Enter | middle button | Cross | the Cross button |
| Blip menu (pick which blips show) | B | right button | R1 | - (the zoom buttons show on the map screen; the blip menu has no touch button) |
| Back | F or Backspace | - | Triangle | the Triangle button |

The marker is the game's own waypoint (a coordinate blip, the red diamond): the radar points to it while you drive, and
F5 > Teleport > *Teleport to the map marker* takes CJ there (docs/TRAINER.md). A click is a press and release that
moved less than 5 picture pixels; a longer move is a drag and sets nothing. Set `SA_MAPMENU_DRAG_PAN=1` to drag the map
under the crosshair as before. The wheel steps the zoom a little at a time
(each notch holds L2 / R2 for five frames). `SA_MAPMENU=0`: none of this (the pad passes through as before; the
gamepad and the game's own buttons still work). Control channel: `map` (counters: clicks, drags, the last world position
a click set), `mapmouse X Y [buttons]` (a pointer in the game's 640 x 448 picture for hidden runs: left 1, right 2,
middle 4; no arguments gives the pointer back to the real mouse), then `press WheelUp` / `press Q` as usual.

## Two players

The game has a two-player mode. On the console you stand in a red two-player marker and press any button on the pad in
controller port 2; the second player appears beside CJ, the camera keeps both in view and player 2's weapon and health
show under player 1's. Ten markers exist from the start of a game (Los Santos: Idlewood and Commerce; Dillimore,
Montgomery, Garcia, downtown San Fierro, El Quebrados, Las Payasadas, the Royal Casino and east Las Venturas), more appear
later; the trainer's Teleport > Two-player markers goes to them.

On a PC the keyboard is one device and a gamepad another. **F2 > Controls > Gamepad > Controller mode** decides who plays whom:

| Mode | One gamepad | Two gamepads |
|---|---|---|
| **Auto** (default) | the pad plays player 1 together with the keyboard; it becomes player 2 while two players play, and while player 1 (driven from the keyboard) stands in a marker, so a press there starts the mode | pad 1 (+ keyboard) = player 1, pad 2 = player 2 |
| Shared | the pad plays player 1 with the keyboard (no player 2) | pad 1 (+ keyboard) = player 1, pad 2 = player 2 |
| Two players | keyboard and mouse = player 1, the pad = player 2 | the same (the second pad is not used) |
| Swapped | - | pad 2 (+ keyboard) = player 1, pad 1 = player 2 |

The current mode is shown in the title bar of the Controls category and on the trainer's Local 2
players page. When a gamepad is plugged in, a message says once what it plays and how to start two players; standing in
a marker, a message says which controller to press.

**Start co-op now** (F2 > Controls > Players, or F5 > Local 2 players) creates player 2 two metres to CJ's right with the game's own
script command (CREATE_PLAYER), without going to a marker; **End co-op** removes player 2 the way the game does when the
second player leaves. Start needs a gamepad, refuses during a mission and inside interiors. Ending a marker's
two-player game this way shows the game's "mission failed" text (the marker's script ends). Player 2 made by Start is
CJ's model (the markers' scripts let player 2 pick a character).

Starting a mission in the two-player mode can lose the second player (the game's own warning).

**Android** has the same modes, with the on-screen controls where the table says keyboard, and one difference: in *Two
players* mode the on-screen controls are player 1 only while there is a single pad; two pads play one player each, as in
Auto. A controller counts only once you press a button on it (see below), so player 2 is always a pad somebody has used. In Auto, a two-player marker takes
the first press of a second pad, or of the only pad when you walked in with the on-screen controls.

### Which controller is which player

Every controller the system reports is listed, in the order it was connected, and by default (Auto) on a computer the
first plays player 1 and the next player 2 (a phone goes by button presses, below). Some phones report more than one controller at once - a built-in "virtual" or "digital"
controller next to the gamepad you hold, or one pad as two devices - so the wrong one can end up as player 1. **F2 >
Controls > Players > Which controller** has one row per connected controller (up to four; *Controller 1* is the first
connected), each **Auto**, **Player 1**, **Player 2** or **Ignored** (never read: the virtual one). The row shows the
controller's name and what it plays now; its help shows its id. *Forget controller choices* puts every controller back
to Auto. The choice is kept by the controller's maker ids and name (`045e:02ea Xbox Wireless Controller`; a second
identical pad is `...#2`), not by its place in the list, so it holds after reconnecting, and is saved in `sa.ini` as
the line `controls.pad_choices`.

How a choice applies: a pad chosen as Player 1 plays player 1 whatever else is connected (Controller mode then decides
as before what player 1's pad does; on a phone the mode does not move a chosen pad at all); a pad chosen as Player 2
plays player 2; an ignored one is never read, also not by the menus. With nothing chosen, on a computer the first two
pads connected play player 1 and 2.

On a phone with nothing chosen:

- A pad gets a seat only after it presses a button (sticks and triggers do not count), so a controller the phone made up
  stays out. The same button on two controllers within 50 ms is one press: a pad listed twice is one player.
- The pad pressed last plays player 1; another pad that has pressed something plays player 2.
- Nothing changes hands during a two-player game, while player 1 stands in a two-player marker, or while one of this
  port's menus is open (either seated pad works the menu then). A free seat can still be taken.

Control channel (tests): `pads` lists them (`ok n=<listed> count=<read> choices=<text> | <n> <p1|p2|-> <choice> <id>`),
`pads set <n> p1|p2|ignore|auto`, `pads forget`, `pads choices <text>` (the saved line; refused when it is not valid).
`pad2 on` adds a stand-in controller to the list. The rules are plain C++ (`src/platform/pad_assign.h`), checked
without a game by `python3 tools/pad_assign_check.py`.

## Button prompts

In Automatic mode, tapping outside the touch controls keeps the current prompts. A real mouse click switches to keyboard prompts.

Tutorials follow the physical buttons assigned in **Remap buttons** on both Classic and Modern layouts.
For example, if R1 answers the phone, the hint shows R1 on a PlayStation pad and RB on an Xbox pad.
**Original PS2 icons** uses the artwork from the disc. On a touch screen the hint still follows the
on-screen button, even when you changed the layout of a separate controller.

The game's help texts, tutorials and menu prompts name DualShock 2 buttons with symbols. They follow the device in use:
Settings (F2) > Controls > Gamepad > Button prompts, environment `SA_PROMPTS` (0-5).

| Setting | Game text shows |
|---|---|
| Automatic (default) | the device used last: a key / mouse button (or the mouse moving) switches to the keyboard, a gamepad button, stick or trigger to the gamepad, a press on the on-screen touch controls to Touch; plugging a controller in switches to the gamepad at once (unplugging it back to the keyboard / touch), and a phone or tablet starts on Touch; the gamepad's maker (SDL's gamepad type) picks PlayStation, Xbox or Nintendo buttons, other gamepads get Xbox'. A gamepad's buttons are our own icons (below) |
| Original PS2 icons | the PS2 symbols from your disc, as on the console, whatever you play with (a keyboard has no such buttons) |
| Xbox | our icons: A B X Y for Cross / Circle / Square / Triangle, LB RB LT RT for L1 / R1 / L2 / R2, LS RS for L3 / R3 |
| Nintendo | our icons, by position, as SDL maps a Nintendo pad: B Cross, A Circle, Y Square, X Triangle, L R ZL ZR, LS RS |
| Touch controls | the PS2 symbols, unchanged: the on-screen buttons are drawn as those symbols (coloured face rings, L1 / R1 tabs), so a prompt names what the player sees. Our own menus call Start / Select `Pause` / `Camera` |
| Keyboard & mouse | the key that presses that button right now: your own bindings (this page), for what CJ is doing (on foot, in a vehicle, in a menu), e.g. `(Shift)` for Cross on foot, `(W)` in a car, `(Enter)` in the pause menu; "left analog stick" reads as your movement keys and "right analog stick" as "mouse". A button with no key in that context keeps its PS2 symbol |

**Our icons**: letters and shapes on round buttons and pills, drawn by the program for any picture size. They stand in the text where the
disc's own icon stands, as large as that, so boxes and line breaks are the game's own. They are in all of the game's texts (help boxes,
the pause menu, shops, the schools) and in the dancing and lowrider games. A mod that brings its own button pictures (the dictionary
`ps2btns`, or the arrows of a PC mod's `pcbtns`) wins over ours. *Original PS2 icons* brings the disc's back at once.
`SA_PAD_ICONS=0`: no icons of ours; a PlayStation pad shows the disc's and an Xbox or Nintendo pad's buttons are written as `(A)`, `(LB)`.

On a keyboard the D-pad arrows stay as they are (the arrow keys are the D-pad). In the pause menu, whose prompts sit
at fixed places, Triangle is named by the short *Enter / exit vehicle* key (F) rather than Backspace. The game measures, wraps and boxes the text with the keys' names in it, so a longer
key name makes the help box wider or taller instead of overflowing it. Our own menus (F2 settings, F5 trainer, the report page, the layout editor)
show their button hints in the same style: on a PlayStation pad the circled Cross / Circle / Square / Triangle in the
game's colours, on an Xbox or Nintendo pad coloured A / B / X / Y circles, on a keyboard key caps, and on a touch screen no
key or button prompts at all (tap and drag wording only). The look is one shared helper (`src/ui/prompts.h`, the hint lists
in `src/ui/prompts_menus.cpp`; the Mod Bay and the trainer's CLEO tab use it too, so a pad sees Cross / A, Start and the D-pad, a phone no key names, and only a keyboard sees key names in labels and chips); `python3 tools/ui_prompts_check.py` fails when a touch screen or a pad is told about a PC
key, and the control channel's `ui prompts [device]` prints every menu's hints for a device. `SA_GLYPHS=0` turns all of this off (PS2
symbols everywhere, keyboard hints in our menus). Control channel: `glyphs` (state), `glyphs on|off`, `glyphs last
keyboard|playstation|xbox|nintendo|touch` (what Auto saw last), `glyphs text <device> TEXT` (a text with that device's names written into it), `glyphs icons [on|off]` (our icons, and which are drawn), `glyphs sim mouse|pad` (one frame of mouse / gamepad use, for tests: `tools/glyphs_check.py`).

The setting, Auto and the pads' names are shared with Bully (`src/core/input/prompt_device.h`): the same row, the same Auto and the same
PlayStation / Xbox / Nintendo names in Bully's menu footers. What only San Andreas has is the text rewrite above (`src/game/sa_glyphs.cpp`,
the CFont hooks, the keys for what CJ is doing) and where our icons go (`src/game/sa_padicons.cpp`; the drawing is shared, `src/core/input/button_art.h`). Bully shows its keys as pictures in place of the game's button pictures while the prompts name the
keyboard (`prompts.cpp`; `BULLY_BUTTON_PICTURES=auto|keyboard|ps2` is another name of this setting, and an older settings.json's `button_pictures` is moved to it).

## Sprinting

On the PS2 a held Cross sprints, but tapping it fast is faster: every tap adds to a count that falls again, and a full count makes CJ up to 1.3
times as fast. On foot the held button also tires him twice as quickly as fast tapping does. With a gamepad that takes the right thumb off
the camera. **F2 > Controls > Gamepad > Sprint button** (`controls.sprint_hold`, `SA_SPRINT_HOLD=0|1|2`), for every device and both players:

| Setting | On foot, swimming, diving | On a bicycle |
|---|---|---|
| Tap (PS2) (0) | tap fast for full speed; a held button is slower | tap fast to sprint; a held button cruises and costs no stamina |
| **Hold** (1, default) | full speed while you hold it, with the stamina that fast tapping costs | as with Tap |
| Hold, also on bicycles (2) | as with Hold | full speed while you hold it; when he is tired he cruises on until you press again |

Tapping works with Hold as well. CJ still gets tired, and stamina and lung capacity still grow by using them. The game and its scripts see the
same buttons as before: only the count of taps is filled up.

**F2 > Gameplay > Vehicles > Easier bicycles** (`controls.bike_stick`, `SA_BIKE_STICK=0|1`, on by default): CJ stops pedalling when he leans far
forward, so on the PS2 a bicycle hardly moves with the stick pushed fully forward. On: while you pedal (Cross) with all wheels on the ground, the stick
counts as half forward at most. Leaning back, braking (the stoppie), hopping, the air and motorbikes stay as they are. Off: exactly the PS2.

**F2 > Controls > Gamepad > Left stick click on foot** (`controls.pad_l3`, `SA_PAD_L3=0|1`): *Crouch* (default) or *Sprint*. With Sprint a click
while CJ moves sprints at full speed until you let the stick go, click again or aim (R1). The click keeps its other jobs: standing still
it crouches, in a vehicle it is the horn, with the menu button (Select + L3) it saves, and together with another button that is already
down it goes to the game, so a mod's Cross + L3 works. The touch controls' crouch button always crouches.

## Skipping scenes

Cross (keyboard: Enter, Space or Shift; touch: the button that shows) gets you over every scene, also when you see it for the first time:

- **Cutscenes** and most long scenes in missions: the game skips them, as on the PS2.
- **The other scenes in missions** have no skip on the PS2. One press makes them run faster, up to 8 times, until they end; then everything has
  its normal speed again. The mission goes through all its steps, so nothing is missing afterwards. The sound is off meanwhile. How much faster depends on your device.

A small sign at the bottom right says which of the two a press does (5 seconds from the start of a scene). It never runs faster while you have the controls,
in schools, shops, dances and lowrider contests, or while other players are in the game. **F2 > Gameplay > Missions and saves > Fast forward in scenes**
(`game.scene_skip`, `SA_SCENE_SKIP=0`, on by default) switches it off, the sign and the extra keys too.

## Walking slowly

**Gamepad and touch stick.** The game reads how far the stick is pushed, as on the PS2: up to about a third nothing happens (the game's own dead
zone), up to about two thirds CJ walks (1.6 metres a second), further out he runs, faster the further you push (5.7 at the end). The port passes the
stick on as it is, in both gamepad layouts and at every frame rate. The D-pad does not move CJ, on the PS2 either.

**Keyboard.** Keys push the stick all the way. In **Modern PC**, hold **Left Alt** and the movement keys push it halfway: CJ walks. Change the binding
at **F2 > Controls > Movement keys > Walk slowly** (`controls.k_walk`). On the same page, **Walk key** (`controls.walk_mode`, `SA_WALK_TOGGLE=0|1`)
offers *Hold* (default) or *Toggle*, one press to walk
and the next to run again. The sprint key wins while it is down, and jumping works as always. While you aim, in vehicles, with the jetpack and while a script holds the
controls the key does nothing. A player whose own settings already use Alt for something else starts with the walk key unbound. The PS2 key layout
has no walk key. Switch **Key layout** to *Modern PC* to bind one. On a gamepad or touch screen, use a partial push of the left stick to walk.
On Linux some desktops move a window when you click it with Alt held; full screen, or another key here, avoids that.

**Stick response on foot** (F2 > Controls > Gamepad, on a phone also Touch gestures and vibration; `controls.foot_stick`, `SA_FOOT_STICK=0|1`) is for a gamepad and the touch stick:

| Share of the stick's way | PS2 (default): walks / runs / full speed | Easier walking: walks / runs / full speed |
|---|---|---|
| Straight | 34 % / 65 % / 100 % | 12 % / 70 % / 94 % |
| Diagonal | 48 % / 79 % / 100 % | 12 % / 70 % / 94 % |
| Worn stick, at its end after 70 % of the way | 24 % / 46 % / 70 % | 8 % / 49 % / 66 % |
| Touch stick | 39 % / 68 % / 100 % | 19 % / 72 % / 94 % |

With Easier walking a thumb that lands off the touch stick's middle walks until it moves, for 0.3 seconds at
most. Swimming, aiming, crouching, vehicles and menus read the
stick as before. After connecting a Nintendo
pad, push its stick once all the way round: until then it runs too early, with either setting.

## Gamepad: aim in a vehicle, button remap, menu chord

- **Aim and weapon in a car or on a bike**: hold **L1** (the gamepad's, or the touch controls' AIM button) with a pistol or SMG:
  the free drive-by, the right stick (touch: the camera drag) turns the aim and the game's own L1 is held back, so it only aims;
  Circle fires. With the aim held, **D-pad left / right change the weapon** (the PC's aim + wheel); up / down stay the radio.
  `SA_PAD_DRIVEBY=0` / `controls.mouse_driveby` Off: L1 is the game's own again.
- **Gamepad layout** (F2 > Controls > Gamepad; `controls.pad_layout`, `SA_PAD_LAYOUT=1`): *Classic* is the PS2's, *Modern* the one of
  newer GTA games: [the table](#gamepad-layout-modern). New installs use Modern. Existing settings retain their chosen or previous Classic layout.
- **Button remap** (F2 > Controls > Advanced > Remap buttons, one row per button; `controls.padmap_<button>`, `SA_PADMAP=0` off): one row per PS2 button
  (Cross ... R2) saying which button of your pad presses it (Default = the same one, *Nothing* = none). It applies to the real gamepad
  in the game and in the menus that read the PS2 report (F5 menu, pause menu); the on-screen touch controls keep their own meaning.
- **Opening the F5 menu (trainer) with the pad**: hold one button, press another (default hold Select / View, press Start / Menu;
  Select + R3 is Capture now, Select + L3 a quick save). Both buttons are rows on the same page (*Menu chord: hold*, *Menu chord: then press*: Select, Start,
  L3, R3, L1, R1, L2, R2); the pad tells the chord with the names of the pad in use.
- **Races** (while connected, [MULTIPLAYER.md](MULTIPLAYER.md#races)): the same held button and the D-pad: up opens the race menu, right is yes (held: back to the
  last checkpoint), left is no. The game does not get the D-pad then: no radio, no gang commands, no camera change.
  Finished before the others: a left click, Cross or a tap shows the next player who still races, the key that gets in and out of cars (F, Triangle) changes between them and your car. While the others are asked, up changes the car for everybody.

## Gamepad layout: Modern

What each button of the pad does with F2 > Controls > Gamepad > Gamepad layout on *Modern* (in brackets the PS2 button that the game gets).
Buttons that are not listed stay as they are: sprint, jump, get in and out, crouch, look behind, the camera, the D-pad and both sticks.

| | On foot, swimming | Car, motorbike, boat | Plane, helicopter, jetpack |
|---|---|---|---|
| LT / L2 | aim (R1) | brake, reverse (Square) | brake, down (Square) |
| RT / R2 | fire, hit, dive (Circle); B / Circle does too | gas (Cross) | thrust, up (Cross) |
| LB / L1 | weapon before; with a target locked the target before, with a scope zoom in (L2). Hold it: L1 | aim out of the window (L1), as with Classic | turn left, jetpack sidestep (L2) |
| RB / R1 | next weapon or target, zoom out (R2) | handbrake (R1), as with Classic | turn right, jetpack sidestep (R2) |
| A / Cross | sprint | look right (R2) | lock on, a plane's brakes on the ground, aim with the jetpack (R1) |
| X / Square | jump | look left (L2); with A look behind | the second weapon: machine guns, homing missiles (L1) |
| B / Circle | fire | fire, nitro, water cannon | fire (rockets) |

- **L1 on foot** fires while you aim: RT does that now. Its other jobs (your stats, the camera behind CJ) are a held LB, a quarter of a second. While
  a text on screen names L1 ("press ... to answer your phone", "to pick up this weapon", "to buy this property"), LB is L1 at once.
  Because of this a tap of LB changes the weapon when you let go.
- **Getting in**: RT and LT are gas and brake from the moment CJ goes for the door, so holding RT does not stop him; he drives off as soon as he sits.
  Any other button held while the situation changes keeps its job until you let it go: getting out with the gas held does not shoot.
- **Bicycles** keep the PS2's buttons (A / Cross pedals), and so do the menus and everything where the game takes the controls over: garages, shops,
  most minigames, cutscenes. Special vehicles need nothing else: the forklift's fork, the dozer's blade, the tow hook, the tank's gun, the water cannon and the
  hydraulics are on the right stick, the hydraulics' switch and the siren on L3, and the landing gear on R3. Toy cars and toy planes count as cars and planes.
- **Button prompts** name the button of the pad to press, and change with the situation. The pause menu's picture of the controls names them too, for driving and flying in turn.
- **Remap buttons** comes first: a row moves a button of your pad, then the layout gives it its job, and the prompts name the button you moved it to.
  With the triggers already remapped to Cross and Square, set those rows back to Default.
- A trigger is on or off, from about a third of its way: pads with digital triggers work the same. Player 1's gamepad only: player 2, the keyboard, the mouse
  and the on-screen controls stay as they are, and so does the old PS2 key layout.
- **Mods**: a CLEO script asks the game and gets the PS2 button, so "R1 is held" still means that CJ aims. A Lua mod's `pad.down("r2")` is the button of the
  pad itself, with both layouts, and `pad.label` its name.

## Touch controls

On a phone or tablet (Android, iPad) and on a computer's touchscreen the game draws on-screen controls over the picture.
They are one implementation for every platform (`src/platform/touch`, docs/PLATFORM_RULES.md): the layout is data
(`src/platform/touch/layouts/default.json`, versioned), SDL's touches drive a state machine, and the result reaches the
game as a virtual PS2 pad and camera drags through the same input path as a gamepad and the mouse - so the bindings,
the button prompts and every menu work unchanged, and a real gamepad works at the same time.

The buttons follow what CJ is doing (the controls context: on foot, car, bike, boat, aircraft, the pause menu). Each one
shows the PS2 button it presses (the job is listed here, in the button prompts and in the layout editor); the optional vehicle stunt helpers show action icons:

| | On foot | In a vehicle |
|---|---|---|
| The stick's half (left) | a touch starts the stick under the thumb: move | steer |
| The other half | drag: the camera (*Camera sensitivity* below: degrees per centimetre of finger travel) | drag: the camera |
| Action cluster (right, at the stick's height) | the PS2's diamond: enter (Triangle), fire (Circle), sprint (Cross), jump (Square) | - |
| Bottom-right corner | AIM (R1: a tap holds it, the next tap lets go), look behind (R3) | the same diamond under the thumb: accelerate (Cross; thrust in an aircraft), brake / reverse (Square), fire (Circle), get out (Triangle); the handbrake (R1) beside it; AIM (L1, car and bike: a tap holds it, the next lets go) for the free drive-by with a pistol or SMG, the camera drag turns the aim |
| Top corners | weapon previous (L2), action (L1); weapon next (R2) | look left (L2), action (L1); look right (R2), mission (R3), look behind (L2 + R2) |
| By the stick | crouch (L3) | horn (L3) |
| Under the stick | D-pad: gang commands, yes / no | D-pad: the radio |
| At the bottom, on both sides of the middle | Select (the camera) beside the D-pad, Start (the pause menu) beside the corner buttons | the same |

**Vehicle stunt buttons** (Settings > Controls > On-screen controls, on by default) adds three compact action icons beside the accelerator and brake cluster (mirrored with left-handed controls):
**BURNOUT** holds gas and brake together in a car or on a motorcycle; **WHEELIE** holds gas and leans back on a motorcycle or bicycle;
**STOPPIE** holds brake and leans forward on a motorcycle or bicycle, without adding gas. Hold a helper with one thumb and steer with the other.
Let go to release its inputs; balance, speed and timing remain yours, including in school tests. These send the game's normal
buttons and left-stick movement, without changing vehicle physics or automatically balancing. The helpers keep their named inputs
when individual touch buttons are remapped. A menu, focus loss, leaving the relevant vehicle or switching the helpers off releases them.
Burnout is unavailable on bicycles. Native PS2 control types 1–3 read gas and brake independently; type 4 uses opposite right-stick directions, so it cannot hold both together. These helpers do not change that native setting.
They are hidden on foot, in boats and aircraft. Move, resize or hide them in the layout editor's *Vehicle stunts* group;
turn *Vehicle stunt buttons* off to keep the previous layout. Stock saved layouts receive these positions automatically; saved group and individual adjustments are retained.

There are no pedals (layout version 3): a vehicle is driven with the PS2's buttons as on the console. Every control is
drawn as its PS2 button in a neon style, as vector shapes (no pictures), apart from the stunt action icons: the face buttons as a ring in their symbol's
colour with the symbol inside (a green triangle, a red circle, a blue cross, a pink square), the shoulder buttons as
rounded tabs marked L1 / L2 / R1 / R2 (a trigger, L2 / R2, has a second line along its top; L2 + R2 for look behind),
L3 / R3 as discs with their mark, the D-pad as a cross with four arrows, Start (pause, a right-pointing triangle) and
Select (camera, a flat bar) as small pills; every button has its own colour (L1 cyan, L2 violet, R1 lime, R2 yellow).

In the pause menu, the trainer (with its Mods and CLEO tabs) and the Mod Bay only the D-pad, the four face buttons, Start and Select are shown, with
their PS2 symbols, and a drag never turns the camera or starts the stick; while the settings menu is open only the top
row. A touch that lands on no control (in a menu, say) goes to the menus (below). A finger can slide from one button to its neighbour (Square to Cross, Gas to Brake), several fingers work at
once, and AIM lets go by itself when CJ gets into a vehicle or a menu opens. The top-centre row: hide / show the
controls, the settings menu (the gear), the trainer (the spark) and, only while you play with others, the [Multiplayer page](MULTIPLAYER.md#on-a-phone-or-with-a-controller) (two people, at the right
end, so the others stay where they are).

**What they show.** By default each button shows what it does right now: a fist to attack, a runner to sprint, a car
door to get in, a speedometer to accelerate. The attack button shows the weapon in hand; in a vehicle it shows a gun. The get-in button is
there only when it has a use: a vehicle within about 10 m, a help box on screen, aiming, or while the game has taken
over the controls. The buttons also sit where phone games usually put them (attack or accelerate big at the bottom
right, the others around it). The pictures are white; the ring keeps a faded tint of the PS2 button's colour. Menus keep
the PS2 symbols. *Settings > Customize screen > Button look > Button icons > PS2 buttons* brings back the symbols and their old places.
Only picture and place change: each button sends the same pad button either way. You can use your own pictures:
[ICON_PACKS.md](ICON_PACKS.md). Select *Our icons* to use the built-in [DiscTailor artwork](../src/platform/touch/icons/CREDITS.md).
An update keeps your selected pack, button positions and sizes.

**How they look.** Every control is drawn as anti-aliased vector shapes at the screen's own pixel density, in a scalable
font (a system sans where there is one), with the PlayStation symbols as drawn paths; a control is the same physical
size under the thumb on every screen (layout units of about 1/135 inch), and every touch target (the drawn shape and the
slop around it) is at least 9 mm on phones and tablets at 100 %. *Style*: **Neon** (the default: dark translucent glass
with a glowing outline in the button's own colour), **Minimal** (faint glass, thin lines, no glow), **Outline** (the
neon lines only, no fill - the most of the picture shows). A `touch_controls.json` that says "classic" (version 2) gets
Neon. Idle controls are faint (the *Opacity* setting), a held one fills with its colour, its line goes white-hot and it
sinks a little, and fades back when let go. The stick shows its base,
the travel ring and a small dead-zone ring (a resting thumb sends nothing); the knob follows the thumb.

**Any screen shape.** The layout picks a *screen class* from the screen's shape and size: **Phone** (wide, 16:9 to 21:9),
**Tablet** (4:3 to 16:10, iPad), **Unfolded / square** (an unfolded foldable, about 0.8:1 to 1.25:1, or a split-screen
window), **Upright** (taller than wide: the picture at the top, the shoulder buttons under it, scaled to the screen's width -
a small phone held upright too) and **Small screen** (sideways, a short side under 2.2 inches: scaled to its height). Controls sit in the black bars beside the game's picture where there is
room and over the picture where the screen is too square. A fold (a foldable's hinge, opened past 30 degrees) is kept
clear: a group on it moves to the side it is mostly on, the top row splits around a fold down the middle while
the device is half open, and stays together when it lies flat (from 165 degrees). When the
screen changes while playing - folding or unfolding, split screen, turning the device - the layout re-flows at once (no
restart) and uses that screen class's own changes, so a foldable keeps one layout folded and another unfolded.

**Turning the device.** The window may change shape at any time (a phone turned, a foldable opened, split screen). The
swapchain follows the window's size every frame, the game keeps running, and the picture is fitted again at once
(`present::fitRect`): on a touch screen taller than wide the picture sits at the top at the display aspect (with *Match
window* it is 3:4 at the narrowest, narrower screens letterbox the 3:4 picture) and the controls fill the space under it;
otherwise the picture is centred as on a desktop. Landscape screens are drawn exactly as before. The HUD and the radar
are part of the picture, so they move with it; the menus and the touch controls keep out of the safe area (notch, rounded
corners, the home indicator) and re-read it, and the display scale, on every change. Each screen class has its own layout
and its own editor changes (the upright class puts the shoulder buttons under the picture, the face buttons and the stick
at the bottom), saved per class: turning back finds the landscape layout as it was. The editor (Settings > Customize
screen > Move and resize buttons) works in every class.

Tests: `touch viewport <w> <h>` (control channel, `tools/gamectl.py`) or `SA_TEST_VIEWPORT_SCRIPT="390x844@5;844x390@10"`
resizes the window of a hidden run on a timetable (`[viewport]` lines in the log); `tools/game_rotate_check.py` runs
phone, tablet and fold sizes, checks the picture's rectangle, the HUD, the frame gaps at each switch and that the game
survives, and keeps screenshots. `PS2X_CAPTURE_STRETCH=1` brings back the old 960x672 screenshot size for small windows.

**The camera drag** turns the camera by *Camera sensitivity* x 2.5 degrees per centimetre of finger travel (8: 20
degrees per cm), the same on every screen density and at every frame rate (30 and 120 fps give the same turn for the
same drag; the mouse keeps its own *Mouse sensitivity*), and none of a drag is lost between frames (a 2 cm drag turns
40 degrees, measured in game at 30 and 60 fps). A finger that lands and rests (under half a millimetre) does
not nudge the camera. *Camera smoothing* (0 off, the default, to 10: 15 ms steps) spreads each drag over a few frames
without changing how far it turns; *Invert up / down*; *Fling* (off by default) keeps the camera turning for a moment
after a quick flick, and a touch stops it. In vehicle views where the drag acts as the right stick it is scaled to the
frame time as well.

**The camera stays where the drag leaves it** (on foot, the touch controls in use). The PS2 camera, made for a pad,
swings behind the player by itself while walking, so walking sideways with the stick turned the view on its own. With
the touch controls it now behaves as the mouse on a computer: the view only moves when you drag (or the game cuts to
another view). *Camera follows the player* (Settings > Controls > Touch camera, `touch.cam_follow`, env
`SA_TOUCH_CAM_FOLLOW=0|1`, Off by default) On brings the PS2 swing back. It applies only while the touch controls were
the input used last: a physical gamepad (its right stick) keeps the PS2 camera, and with *Drag to look around* Off the
camera follows the player as on the PS2 (nothing else could turn it). In a vehicle nothing changes: the view stays where
the drag left it for 2 s, then re-centres behind the vehicle, as with the mouse. The drive-by aim camera is held as with
the mouse. `SA_TOUCH_CAM_HOLD=0` switches the hold off whatever the setting says (the old behaviour). The control
command `mlook` reports `held=` (the touch / mouse look held the camera in the last update), `touchhold=` and how long ago
the touch controls, a gamepad and the keyboard / mouse were last used (`touch_ms=`, `pad_ms=`, `kbm_ms=`). A finger resting
on the stick or a button counts as touch use once it presses the button or tilts the stick.

**Hydraulics and the lowrider contests** (Cesar Vialpando, the challenge at Unity Station). In a lowrider fitted with hydraulics, press **H**
(**Horn / hydraulics switch**) and move the right stick to hop. On the Modern PC layout the right-stick keys are I (up), J (left), K (down), L (right),
two of them together for a diagonal. Change them in **Settings > Keyboard & mouse > Vehicles** under **Right stick**. The PS2 keyboard layout uses
C for the switch and keeps I/J/K/L fixed. While a contest runs, the arrow keys also move the right stick. A flick of the mouse, or of a finger anywhere on the
touch screen, does the same: flick in the arrow's direction and rest for a moment before the next one. *Drag to look around* and the other camera
settings of the touch controls do not matter for it. `SA_HOP_DRAG=0`: mouse and finger move the stick as they move a camera (the old behaviour, up and down swapped).

**The touch buttons in a contest and while dancing.** Only what works there is shown, clear of the arrows: in a contest a pause button (top right)
and **GIVE UP** (top left; it ends the contest with no points), while dancing the PS2's four buttons as a diamond, as the arrows show them, and the
pause button (Triangle held for a second asks whether to quit, as on the PS2: Cross quits, Triangle goes on). They come and go by themselves. The layout you made in the editor is for the other
buttons and stays as it is; size, opacity and the left-handed layout count here too. `SA_TOUCH_GAMES=0`: the buttons for driving and walking stay.

**Skip in cutscenes.** While a cutscene, a scene in a mission or a movie at the start can be skipped, the touch screen shows one large button,
**Skip** (Cross, as on the PS2), at the bottom right (left-handed: bottom left; upright: under the picture) and the small buttons at the top.
The buttons for walking or driving come back when the scene ends. Where the game itself allows no skip, the button says **Fast forward** ([Scenes](#skipping-scenes)). It also shows
when you have hidden the on-screen controls or switched them off on a phone or tablet. With a gamepad or a keyboard in use it stays away until
you touch the screen during the scene. A touch beside it does nothing. The layout you made in the editor stays as it is; size, opacity and the
left-handed layout count here too. `SA_TOUCH_SKIP=0`: the buttons for walking and driving stay, as before. Check: `tools/touch_skip_check.py`.

**Settings** (F2) > Customize screen has the look and the places of the buttons, Controls > On-screen buttons, Touch camera and Touch gestures and vibration what they do: *On-screen controls* Auto (on a phone or tablet unless a gamepad is connected; on a
computer once its touchscreen is touched) / Always on / Off, *Left- or right-handed* (Right-handed puts the stick on the left), *Button size* 70-140 %,
*Button opacity* 30-100 %, *Button style*, *Vibrate on press*, *Drag to look around* (Off: a drag on a free part of the screen does
nothing; the camera and look-behind buttons still work), *Camera sensitivity*, *Camera smoothing*, *Invert up / down*,
*Fling*, *Camera follows the player* (above), *Touch-friendly menus* (below), *Move and resize buttons*, *Reset the button layout* and *Load a button layout*. They are kept with the layout
in `touch_controls.json` in the data folder (version 3: the editor's changes per hand and per screen class, your saved
layouts (up to eight, with names; the old three Custom slots are read as Custom 1-3); a version 1 file's moves are read into every screen class; a version 2 file's changes to the pedals and the vehicle buttons (GAS, BRAKE, FIRE_CAR, EXIT) go to the vehicle diamond's buttons (CROSS_CAR, SQUARE_CAR, CIRCLE_CAR, TRIANGLE_CAR), and the file is written as version 3 at the next save; a file of a newer version is not read and not overwritten; *Touch-friendly menus* in `sa.ini`); test
runs never write it.

**Extras a game may offer.** A layout file can name an `"extras"` object, `{"<name>": <on at first>}`; a game whose file has none (San Andreas, Bully)
has no rows for them, saves nothing of them, and its buttons work as described above. The names (`touch_layout.h` `Extra`): `sprint_toggle` (a control with
`"extra": "sprint_toggle"` stays held after a tap on foot), `accelerator_lock` (its control is there only while the row is on; with `"latch": true`),
`look_latch` (a tap under a quarter of a second holds its control), `double_tap_fire`, `two_finger_aim`, `weapon_swipe` (`touch_gestures.h`; the game says
where its HUD shows the weapon and when a scene has the controls, `touch::GameState`), `remap`, `quick_buttons` and `fast_button` (buttons of the top row
with `"extra"` in the file: quick save, quick load, fast forward, which the game does itself, `input::Request`), `pedals` (a control's `"pedals": {"shape", "x", "y",
"size"}` is where and what it is while the row is on), `look_stick` (a finger on the camera's side is a stick that appears under it and pushes the right stick, no drag)
and `button_opacity` (no row: the layout editor's tools get a button for the opacity of the picked button, 100, 75, 50 or 25 %, saved behind its size). `"until": ["SQUARE"]` on a control: a press of
a button that holds one of these lets go of what a tap holds there. They are kept in `touch_controls.json` as `"extras"` and `"remap"`. The game in the
repository that uses them: GTA Stories. Tests: `touch extra <name> on|off`, `touch remap <BUTTON> <BUTTON>|off`.

**Edges and corners.** On a phone or tablet every control keeps at least `edge_margin` (20 units, about 3.8 mm) from the safe area's edge (clear of the system's back gesture and the rounded corners' bevel), and a control's round end never sits under a rounded corner (`corner_radius`, 30 units unless the platform reports the display's own: `touch::Host::cornerRadius`, which Android 12+ fills from `Display.getRoundedCorner`; iOS uses the 30 units); a moved group or control is kept to the same rules. A layout file may put a button of the top row on `"edit_layout"`, which opens the layout editor (`touch::openEditor()`); none of the three games does. Profiles carry the layout file, so each profile has its own layouts.

**The layout editor** (*Customize screen > Move and resize buttons*, by touch alone; a mouse works too) works on the buttons themselves: tap one to pick it (an
orange frame), drag it to move it, pinch with two fingers to resize it. Around that there are only three things
(`src/platform/touch/touch_editor.h`; every button a full touch target; a tap acts when let go on the button it went down on):

- **The bar**, one slim line at the bottom or the top, where it covers none of the controls: the buttons shown (On foot, Car, Bike,
  Boat, Aircraft, Menus, then whatever else the layout has buttons of its own for: San Andreas' lowrider contest and dancing, Bully's small games and classes), *undo*, *more* (the sliders) and *Done*. Drag it anywhere else by its dots or any part of it.
- **The tools** of the picked button, beside it and never over it; gone while a finger moves something: - / + for its size
  (50-200 %), *group* (the four dots: lit, a drag and a resize change the button's whole group; else the one button), *off / on* (the eye: the
  button is not drawn and takes no touch; the editor keeps it, faint), where the game's layout offers it *see-through* (this button's own opacity) and *back home* (the round arrow: its place and size as they were laid out).
- **The sheet** behind *more*, closed by a tap outside it: every button's *Size* and *Opacity*, *Snap to grid* (moves in steps of 8
  units, about 1.5 mm, sizes in 5 % steps; the grid shows while dragging), *Undo all changes* (everything as it was when the editor
  was opened), *Reset all* (this screen class; asks for a second tap) and *Saved layouts*: a tap on one loads it. The presets **Default**,
  **Left-handed**, **Compact** (80 %), **Large** (125 %) and your own, up to eight: *Save as new* makes one (**Custom 1-8** until you name
  it); for the one you picked there are *Save* (into it), *Rename* (a text field with the on-screen keyboard, 20 letters) and *Delete* (asks
  for a second tap).

*Undo* takes back moves, sizes, switches, loaded layouts and *Reset all*, one by one, until the editor is closed; what was saved into or
deleted from your saved layouts stays so. Nothing can be dragged off the screen or onto a fold: a group or a control
pushed past an edge stays at the edge. Changes are saved at once, for the screen class in use. The small buttons at the top
(hide, settings, trainer, multiplayer) are picked, moved, resized and switched off the same way. Moved away from the top they are not drawn
over the settings and trainer menus. Start and settings cannot both be switched off: one of them has to open a menu. On a phone or tablet the settings button always stays (it can be moved): there is no key that could open the settings instead.

### Menu keys

| Key | Opens | Notes |
|---|---|---|
| F2 | the settings menu | rebindable: F2 > Controls > Menu and tool keys (`controls.menu_key`); also the Settings tab's *All settings* |
| F5 / Insert (F5 rebindable: F2 > Controls > Menu and tool keys, `controls.trainer_key`) | the trainer menu with the tab list (rail) focused, the cursor on the tab used last; nothing is entered yet. The one menu key: Mods, CLEO, the tuning garage, teleports, Tools and Settings are its tabs | the touch controls' trainer button does the same; a pad: hold Select, press Start (below) |
| M | the map ([Map screen](#map-screen)); again closes it | rebindable, or cleared to give the key to a mod: F2 > Controls > Menu and tool keys (`controls.map_key`); a game action bound to the same key keeps it |
| F6 | quick save ([SAVES.md](SAVES.md#quick-saves-and-autosaves)) | rebindable, or cleared to give the key to a mod: F2 > Controls > Menu and tool keys (`controls.quicksave_key`); a pad: hold Select, press L3; touch: the gear > Saves > Quick save now |
| F7 | quick load: press it twice within 4 seconds | `controls.quickload_key`, the same page; a pad or a finger: F2 > Saves |
| Ctrl+Shift+F3 | the debug overlay: each press shows the next page (off, performance, target, info, boxes, off) | a new install; plain F3 in the old Plain F-keys mode; phones and pads: F2 > Support > Reports and debug > Debug overlay (`SA_DBG_PAGE`); see "Debug overlay (Ctrl+Shift+F3)" |
| F10 | *Report a problem* (the report page) | no key on a new install (F5 > Tools); an sa.ini from before `defaults.version` 5 keeps F10. Bind one: F2 > Controls > Menu and tool keys > Report a problem page (`controls.report_key`; Delete or a right click on the key box clears it) |
| Numpad | the menus' arrow keys: **8 / 2 / 4 / 6** move, **5** (and Enter) selects, **0** back, **+ / -** the next / previous page or tab | F2 and the F5 menu; `ui/key_repeat.h` |

#### Tool keys

The tools' keys are read in ONE place (`src/core/input/tool_keys.*`) in one of three modes (F2 > Controls > Advanced > Tool keys,
`controls.tool_keys`, `SA_TOOL_KEYS`): **Chord** (a new install): **Ctrl+Shift** plus the key - **F8** screenshot, **F9** bug capture,
**F12** video, **F3** debug overlay, **F4** performance log; the plain F-keys are free for mods (CLEO / Lua scripts do not see a
tool key while its chord is held). **Plain F-keys** (what an sa.ini from before `defaults.version` 5 keeps): the key alone, as before,
and a mod on the same key reacts too. **Off**: no direct tool keys; F5 is the way. *Tool keys chord* picks Ctrl+Shift, Alt+Shift or
Ctrl+Alt. Each tool's key is its own setting (Menus: Screenshot, Bug capture, Record video, Debug overlay, Performance log, Report a
problem page); clear one to turn the key off. Esc, the settings and trainer menu keys (F2, F5) and Insert are never handed to a mod script, in any mode.

**Screenshots** (F8 / Ctrl+Shift+F8) save the game's picture alone, with its HUD: no black bars, whatever the window's size or
shape, at the game's render size shown at its aspect (640x480 for 4:3 at Render scale 1x, 1280x960 at 2x; a 16:9 picture
is as tall and wider). What the port draws over the picture is in it too; menus beside it are not. `PS2X_SHOT_WINDOW=1`
saves the whole window as shown instead, bars included, at the window's size.

Every tool is also a row of the **Tools** tab (F5 > Tools), so a pad or a phone reaches it without a chord: *Report a problem*, *Capture
now*, *Screenshot* (the menu closes first, so the picture shows the game), *Record video* / *Stop recording* (with the time while it
runs), *Debug overlay*, *Performance log*. Each row shows the key it has now ("Ctrl+Shift+F9", "F9", nothing with no key) and starts
the tool exactly as that key does. The same page has the choices behind the keys - *Tool keys*, *Tool keys chord*, *Pad menu chord* -
a *Keys* page (the keys of the tools and menus and the keys mods claim, with the mod that owns each) and the *Keyboard map*.

Mods' own hotkeys (CLEO / Lua scripts) and the ones that clash with the keys above or with a control binding: F5 > Mods > **Mod keys**
(docs/MODS.md "Mod keys").

### A mod's own keys
Some mods listen to keys of their own. F5 > Mods > the mod > **Keys** lists them (all mods: F5 > Mods > Mod keys), marks the ones that are also a game control or
another mod's key ("Also used by: Horn"), and lets you **choose another key** (or a pad button combination) for any of them, **press** one for the script (pad and phone
players: it closes the menu and presses the key for a moment) or **reset** it. The game's own keys are not touched. Details: docs/MODS.md "Changing a mod's keys".

### Opening the menus with a pad

A computer has F2 and F5; a pad did not open any menu before. **Hold Select, then press Start** (View + Menu on an Xbox pad, Create +
Options on a PlayStation pad, - and + on a Switch pad; the first time a pad is used in a run a toast names the pair) and the F5 menu
opens on its tab list; **Select + R3** is *Capture now*. Select is the modifier of a small layer: the game does not see it while it
is down. A short press with nothing else (under 0.25 s) is handed to the game when you let go (the camera button and the map screen
work as before, one tap later); a longer press, or a press with another button, is the layer. Start alone is the game's pause. A menu the
pad opened owns the whole pad (the game sees a neutral pad, CJ does not run while you browse), and Start that closes it does not
pause the game behind it. F2 (all settings) is the Tools / Settings tab's *All settings* row. Off: F2 > Controls > Gamepad > *Open the menus
with the pad* (`controls.pad_menu_chord`, `SA_PAD_CHORD=0`) or F5 > Tools > *Pad menu chord*. With *Trainer menu (F5)* switched off (F2 > General > Interface, `ui.trainer_menu`) the chord opens F2 instead, so a pad can still reach the settings and switch the trainer back on; F5, Insert and the touch spark do nothing then. Code: `src/game/sa_padchord*`; hidden
runs: `padchord hold <report bits>` (`tools/menu_deadend_check.py --only chord`). The feel on real hardware (the Select tap's one-tap
delay, the button names per pad) is judged by playing, not by the checks.

### Pad navigation

One pad map for every menu (`src/ui/pad_nav_core.h`, `ui.pad_nav`, `SA_PAD_NAV=0` for each menu's older map): the F5 menu, F2, the
keyboard map, the report page and the exit rules read the same acts.

| Pad | Act |
|---|---|
| D-pad, left stick (past half way; the longer axis) | move; Left / Right change a value; Left on a first page: the tab list |
| Cross / A | enter, toggle, run |
| Circle / B | back one level; from the tab list: close |
| Triangle / Y | the help card |
| L1 / R1 | the previous / next tab (F5) or page (F2), from anywhere, even inside a page; on the tab list it moves the tab |
| L2 / R2 | page up / down a long list; on a page with category chips, the previous / next category |
| Select / Back | the tab list (F5), the page list (F2) |
| Start | close the whole menu |
| Square / X | the keyboard map's view switch (picture, list, and on the Controls page actions, controller) |

The buttons a footer names follow the pad in use (PlayStation, Xbox, Nintendo). Typing: where a menu needs text (the Mods tab's
rename and find, the report's note) a pad gets the letter picker of `src/ui/pad_typer.h`: Left / Right walk a row of characters,
Up / Down change its set, Cross adds, Circle erases, Square adds a blank, Start saves, Select cancels. A key binding row still needs
a keyboard ("press the new key"); the choice rows (Tool keys, the chord) do not.

In the unified menu the menu opens on the **tab list** (Player, Vehicle, Weapons ...) with no page entered. Up / Down (mouse
wheel, D-pad up / down) move over the tabs; Enter / Right / Cross (or a click or tap) enters the tab. Inside a page Up / Down
move over the rows, Enter / Cross run, Left / Right change a value; on a first page with nothing to change Left (D-pad left) goes
straight back to the tab list. Backspace / Esc / Circle go back one level (sub page -> its parent -> the tab list -> out of
the menu); Tab / L2 / R2 change a list's category (L1 / R1 switch the tab). Key map before / after: docs/UX_MENUS.md.
Inside a page the tab list is hidden (compact pages: the page and the description panel move to the left edge, so the game stays more
visible); Back / Esc / Circle, Left on a first page or the back button in the page's header bring the tab list back.
`SA_MENU_COMPACT=0` keeps the tab list beside the page.
See docs/TRAINER.md.

### Touch in the menus

The settings menu (F2) and the unified trainer menu (F5: the trainer with its tuning garage and Experimental pages,
the Mods tab and the CLEO tab; the separate Mod Bay card page when you open Mod Bay (card view)) take a finger the same way, from one shared piece of code (`src/ui/menu_touch.*`):

| Touch | Does |
|---|---|
| Drag up / down | scrolls the list under the finger, pixel by pixel (no snapping to rows, no inertia); the settings menu's rows, the trainer's page and its tab rail (and the category chips, sideways), the Mod Bay's cards and details and the CLEO tab all scroll this way, from one shared piece of code (`src/ui/list_scroll.*`). A drag never changes or runs anything, wherever it starts |
| Tap a row | selects (highlights) it - nothing else. A tap is a touch let go within a few points of where it went down, in under a second |
| The row's left / right arrows | step a choice, number or slider one value down / up (the only way a finger changes a value) |
| The row's switch | turns an on / off setting on or off (a tap on the label does not) |
| A row that opens a page (chevron) | opens with one tap; the header's back button returns |
| A row that does something (spawn, teleport, start co-op, a cheat, a list entry, Apply) | first tap selects it and shows a Go button; a second tap on the row or a tap on Go runs it |
| Header | back (on a sub-page) and close (X) buttons |
| Category chips (trainer lists, the Mods tab) | a tap picks the category; a sideways drag scrolls the strip |
| Mod Bay | a tap selects a card, only the card's switch turns the mod on / off; a tap on a category chip filters, a sideways drag scrolls the chips; drag scrolls the cards or the details |

With touch the rows are at least 44 points high (never under about 6 mm on the screen), every value row shows its
arrows and the panel shows as many rows as fit on the screen. The text size follows the screen and General > Interface > Menu size
(docs/SETTINGS.md "Menu size": also A- / A+ in a menu's header, or L3 / R3 on a pad); a long label ends in an ellipsis before the row's controls (mod names wrap instead). *Touch-friendly menus*: Auto (on a phone or tablet, and on
a computer while a finger is used), Always, Off. The mouse follows the same rules (hovering selects, so one click runs a
selected row; the arrows show on the hovered row; a click on a value's text changes nothing); the keyboard and the
gamepad are unchanged. Without a keyboard: the top row's gear opens the settings, the spark the trainer, and the
trainer's Misc page has *Mod Bay* and *CLEO scripts*.

`python3 tools/menu_touch_check.py` checks the rules on the desktop (taps, drags, flings, what a tap on each part of each
kind of row does, touch target sizes); in a hidden run `touch down|move|up` drives the menus (below), and
`python3 tools/touch_menus_live.py --port PORT [--game] [--shots DIR]` runs the whole check on a running game: label taps
change nothing, an arrow steps once, the switch toggles, a drag scrolls without selecting, changing or running anything,
an action needs its second tap, the header buttons, Mod Bay / CLEO opened from the trainer, and the camera drag on / off
(and never under an open menu). `python3 tools/pages_touch_live.py --port PORT` works in all three games, started as a phone: every
page takes the fingers, closes by a tap on its X, also after the system took a finger away, and is not drawn over the button editor.

**Move and resize buttons**: tap a button to pick it, drag to move it, pinch to resize it ("The layout editor" above). Groups stay inside the
screen's safe area. On a computer the mouse drags too.

**Layout**: sizes are physical (a unit of about 1/135 inch from the screen's density), so a button is the same size under
the thumb on every screen; a short screen scales the layout down. On a wide screen the stick and the action cluster sit
in the black bars beside the 4:3 picture. Nothing is placed under a notch, punch hole or rounded corner (the window's
safe area; on Android the display cutout only, not the system's gesture zones, which the edge margin already keeps
clear; the layout is fitted to the height the insets leave, and both clusters sit at their own edge's margin;
`SA_TOUCH_OLD_INSETS=1` = the whole safe area and the old fit). The drawing and the hit test use the same shapes. `SA_TOUCH_LAYOUT=<file>` loads another layout file for a
run (same format; an unknown key or version is refused and the built-in one is used); `SA_TOUCH_CORE=0` turns the
touch controls off entirely (SDL's own touch-to-mouse instead).

**Tests**: `python3 tools/touch_check.py` builds the core with this computer's compiler and checks the layout on phone,
tablet and iPad sizes (both hands, sizes 80-120 %, cutouts, moved groups: nothing overlaps, everything in the safe
area and on its half, touches hit what is drawn) and the touch handling (buttons, slides, the stick, the camera, the
latch, the top row, contexts, the editor: on every screen class its bar covers no control, its tools stay on the screen and off the
picked control, every action is reachable). In a hidden run the `touch` command injects SDL touches (below).

## Leaving a screen

A phone or tablet has no function keys and a pad has no Escape, so every screen the game draws over the picture can be left
by touch and by a controller, the same way (`src/ui/overlay_exit.h`):

- a visible, finger-sized button at the header: **Back** (an arrow at the left, one level up) on a sub page, **Close** (the X at the
  right) on the top level;
- **B / Circle** goes one level up and closes from the top level; **Escape** (and Android's Back) the same; **Start** closes the
  whole screen from any level. On a phone the on-screen Circle and the pause button do the same as a pad's;
- the game gets none of these presses: the screen owns the input until every key and button is let go, so Start that closed a
  menu does not open the pause menu behind it.

| Overlay (`id`) | Opens with | Back / Close button | B / Circle | Start | Escape |
|---|---|---|---|---|---|
| Settings menu (`settings`) | F2, the touch row's gear, F5 > Settings > All settings (a pad: hold Select, press Start for F5) | Back (sub page) and X | one level up, then closes | closes | closes |
| Settings search (`settings_search`) | F2 > Search settings, F (a pad: Square) in the settings menu | Back (to the settings menu) and X (closes both) | back to the settings menu; while letters are picked with a pad: erases one | closes both; ends the letters | back to the settings menu |
| Trainer menu and its pages (`trainer`) | F5, the touch row's spark | Back and X | one level up, then closes | closes | one level up, then closes |
| Mod Bay card page (`modbay`) | F5 > Mods > Mod Bay (card view) | X | clears the search / category, then closes | closes | the same as B |
| Text form (`textform`) | F5 > Mods > a mod > Rename / Edit author and description, Find a mod, Install from a path | Save and Cancel (a pad: Start saves, Select cancels) | erases a character on a pad, else cancels | saves on a pad, else cancels | cancels |
| Report page (`report`) | F5 > Tools > Report a problem (F10 or its chord when you bound a key) | X | closes | closes | closes |
| Keyboard map / Controls page (`keymap`) | F2 > Controls > Menu and tool keys > Keyboard map, F5 > Settings > Controls, F5 > Tools > Keyboard map | X | cancels a key wait, else closes (back to F2 / the F5 tab) | closes | closes |
| Achievements page (`achievements`) | F2 > Achievements, F5 > Achievements (Enter on the tab) | X | closes the sign-in box first (a pad types in it: B erases a letter, Select cancels), else closes (back to F2 / the F5 tab) | closes | closes the box first, else closes |
| Multiplayer page (`multiplayer`) | F2 > Multiplayer, F5 > Link > Multiplayer, the two people of the touch controls (a second tap closes) | X, an arrow back on the pages behind a row | closes a text box first, then one level up, then closes | closes | the same as B |
| Saves page (`saves`) | F2 > Saves, F5 > Saves (Enter on the tab) | X | closes (back to F2) | closes | the same as B |
| Debug capture window (`debugcap`) | the Debug button after a capture | Close | closes | closes | closes |
| Layout editor (`touch_editor`) | Move and resize buttons (F2 > Customize screen; also Controls > On-screen buttons) | Done | leaves | leaves | leaves |

Prompts on top of a screen (the Mod Bay's install path) cancel with Escape, Start or a tap outside the box. The bug capture shows
a toast, not a screen: nothing to leave. The game's own pause menu is the PS2's: Circle goes back, Start resumes; its map screen
too. `tools/overlay_exits_check.py` reads the source tree and fails when an overlay is added without a declaration, the shared
keys and a Back / Close button; `tools/overlay_exits_live.py` opens every declared overlay in a hidden run and closes it by a
tap on its X, by B, by Start and by Escape (`overlay list|state|open|close|press` on the control channel).

**Leaving the game.** The settings menu's page list ends with a *Session* group: the game's other pages
and **Exit to launcher** (asks for a second tap). With a pad: hold Select and press Start
(the menu chord) for the F5 menu, then Settings > **Quit the game** (or *Exit to launcher*) at its end; a card asks first, D-pad right says yes (on a keyboard: **Y** or Enter yes, **N** or Backspace no)
(`SA_F5_QUIT=0` drops that row). Exit ends the game as a closed
window does (the run log is finished, settings are already saved; the game's own save is the pause menu's) and then, per platform:

| | What *Exit* does |
|---|---|
| Android | the game's activity finishes (its process ends with it) and the launcher's comes to the front |
| iPhone / iPad | the launcher shares the app's process and cannot be entered twice, so the item reads **Quit the game (reopen the app to return to the launcher)** and closes the app cleanly |
| Windows / macOS / Linux | the window closes. A launcher that started the game (`SA_LAUNCHER_EXE`, `SA_LAUNCHER_PID` in its environment) that is still running takes the window's place at once, on Home; one that quit when the game started (*When the game starts: Close*) is started again. A game started by hand has no launcher: the item reads **Quit the game** |

On the touch controls the top row (hide, the gear, the spark, the two people) is drawn also while the controls are hidden
(a little fainter), unless the player switched a button off in the layout editor; the first time a touch device plays for a few seconds a toast says *Tap the gear at
the top for settings. Customize screen moves the buttons.* (kept in `sa.ini` as `touch.hint_seen`; `SA_TOUCH_HINT=1` shows it again).
While the layout editor is open the game takes no input, and Escape, B or Start leave it as Done does.

### Questions over the game
A small card that asks something (*Mission failed, go back to before it?*, *Quit the game?*) is answered with **Y** or Enter for yes and **N** or
Backspace for no, a tap or a click on its buttons, or D-pad right (yes) and D-pad left (no) on a pad. Esc is not an answer: it stays the pause menu's. While
a card is up those keys belong to it and the game does not see them; the card shows the names of the keys or buttons you use. The card for *Mission failed* also takes the Quick load key (F7) as yes.

## Legacy layout (`SA_KEYMAP=legacy`)

WASD left stick (always), I J K L right stick, arrows D-pad, Shift = Cross, Space = Square, F = Triangle, Ctrl / left
mouse = Circle, E / right mouse = R1, Q = L1, 1 / Z = L2, 3 / X = R2, C = L3, V = R3, Enter = Start, Backspace = Select.
No mouse look. Fine on foot, wrong in vehicles (W does not drive, Shift is accelerate).
While it is on, Settings > Controls shows these fixed keys on the binding rows (greyed out, they cannot be rebound);
switching Key layout back to Modern PC shows your own bindings again.

## Camera photos

The Camera weapon (weapon 43, the film is its ammo) takes a real picture: each time you press the shutter, the game
saves the frame exactly as the screenshot key does (Ctrl+Shift+F8 on a new install), as `camera_<date>_<time>.png`, and a "Photo saved" popup follows.
The folder is `photos` next to `sa.ini` (the folder `screenshots` lives in); `SA_PHOTO_DIR` moves it. `SA_PHOTO_SAVE=0` turns
the pictures off. The picture is the game's picture, like a screenshot (the viewfinder and the HUD are in it, no black bars). The
game's own gallery is not touched.

## Bug capture (Ctrl+Shift+F9)

Saw something wrong (a flicker, a missing model, a wrong colour)? Press **Ctrl+Shift+F9** (**F9** with *Tool keys* = Plain F-keys; F5 > Tools has the same *Capture now*). The game keeps running; a moment later a
popup says `Captured to <folder>`. The folder, `captures/<YYYYmmdd-HHMMSS>/` next to `sa.ini` (`SA_BUGSHOT_DIR`: another
place), holds:

- `frame_000.png` ...: the frames from just **before** the press (the last 12 game frames, 0.4 s at 30 fps: you notice
  a bug and then press) and the 24 game frames after it, one picture per game frame, as they were on screen: HUD, menus and overlays included, at most 1280
  pixels wide (never wider than the window). Going through them one by one shows a flicker. A frame identical to the one
  before it is not saved again.
- `frames.txt`: which file is which (before / after the press, milliseconds from the press, size, repeated pictures).
- `state.txt`: the build (version, commit, build type), platform and window; the game clock, the area (interior) and
  the position; the player's ped and vehicle (address and model); pools and heap (`limits`: in use / most seen / size,
  heap free); `timing` and `perf`; CLEO scripts, Lua scripts and mods loaded / running (`cleo list`, `lua list`, `mods
  list`), population, draw distance, distant lights and new IDs; the playing sounds with their positions and volumes
  (`audio3d all`, docs/AUDIO.md); the settings that are not at their default (and
  which are set by an environment variable); every `SA_`, `PS2X_` and `SDL_` environment variable; the last 200 lines
  of the log.

Attach the folder (or a zip of it) to a bug report. The frames are about 0.8 MB each, a capture 25-35 MB.

The key is in Settings (F2) > Controls > Advanced > Bug capture key (`controls.bugshot_key`, unbound = off; the chord: *Tool keys*, above). The capture never opens a screen; to zip it for a report open F5 > Tools (*Report a problem*, below). Expert >
Bug capture sets how many frames before (`bugshot.before`: off / 6 / 12 / 24, `SA_BUGSHOT_BEFORE`) and after
(`bugshot.after`: 12 / 24 / 48, `SA_BUGSHOT_FRAMES`) and the width (`bugshot.width`: 640 - 1920, `SA_BUGSHOT_WIDTH`).

How it works: while you play, each new frame is also drawn, at the capture size, into one of 12 pictures kept on the
video card in turn (no copy back to the CPU, so no wait): about 10-20 microseconds of CPU and a GPU cost lost in the noise
(under 0.1 ms a frame, measured on an Apple silicon Mac at 1280x896). The press keeps the next 24 frames the same way, then
reads all of them back at once (one wait of about 80-95 ms, the only hitch) and writes the PNGs and `state.txt` on
threads of their own (2-4 s). A press while one is being written is ignored (the log says so). With
`bugshot.before` off only the frames after the press are saved and nothing is kept while playing.

The log tail comes from the run log (`docs/REPORTING.md`): every line, C++ streams included. With the run log off
(`SA_RUNLOG=0`): when the game's output goes to a file (the launcher's `launcher_game.log`, `tools/run.py`), its
last lines are read from there; in a terminal (macOS, Linux) the game keeps its last lines as they are printed
(`SA_BUGSHOT_LOG=0`: not); on Windows with a console window the log tail is left out.

Bully has the same capture (its bug capture key `controls.bugshot_key`, the same Expert > Bug capture rows, `SA_BUGSHOT_*` variables and `bugshot` command; the code is shared, `src/core/capture/problem_capture.cpp`): the frames, `frames.txt`, `device.json` and `state.txt` (Bully's own sections: game, settings, environment, computer, log) plus `screen.png`, in `captures/` of its data folder. Only San Andreas adds `jitter_history.csv` and the command answers.

To send it: `python3 tools/bugreport.py` zips the newest capture (or crash report) with the run log and `sa.ini`,
scrubbed of your home folder and disc path (`docs/REPORTING.md`).

## Debug overlay (Ctrl+Shift+F3)

Ctrl+Shift+F3 (**F3** with *Tool keys* = Plain F-keys; its key is `controls.dbg_key`, the performance log's `controls.perf_key`) steps through the debug pages: off, **Performance** (the frame-time panel and graph; F4 records a CSV), **Target**, **Info**,
**Boxes**, off. Without an F3 key (a phone, a pad) Settings (F2) > Support > Reports and debug > *Debug overlay* picks the page; it is not
saved, the overlay is off at every start. The panels use the menus' text size (Menu size) and stay inside the safe area; the
footer names the key or the settings path for the device in use.
- **Target**: the ped, vehicle or object the crosshair points at (the aim crosshair in free aim, else the middle of the picture; the
  player and the car CJ drives are skipped): model name and id, where the model comes from (`disc`, a mod's name, or `replaced by
  <mod>`), position, distance, health (peds: health, maximum, armour; vehicles: health of 1000, speed, driver). Its box is drawn.
  A small cross marks the crosshair (green when something is hit). What is picked, in order: the ped or car the aim locked on;
  else what the crosshair points at beyond CJ (peds and vehicles before objects; a box the camera is inside, or one between the
  camera and CJ, is skipped); else the ped or car nearest to the crosshair on the picture. The last line says which
  (`SA_INSPECT_PICK=0`: the nearest box from the camera on, as before). The boxes of this page and of Boxes, and the aim health bar,
  are drawn where the picture shows the car or ped (the game time of the frame on screen, `SA_OVERLAY_SYNC=0`: the live state).
  The disc's object names are not kept in the game's memory: an object shows its id, and a name only for a mod's new model.
  The third-person camera usually looks down at CJ, so a ped or car out on the horizon is above the middle of the picture: tilt the
  camera up. With nothing hit, the page says how far the nearest ped or vehicle is off the middle (degrees right and up).
- **Info**: the player (position, heading, interior, speed, vehicle), the entity pools against their limits (peds, vehicles, objects,
  buildings, dummies; amber from 90 %), the active mods, the running CLEO and Lua scripts, the model memory in use against its
  budget and the EE RAM size.
- **Boxes**: 3D boxes and short labels (name, model id, distance) over the peds (green, grey when dead) and vehicles (orange) near
  the camera, up to 24 of each.

Hidden runs: `dbg f3 [off|perf|target|info|boxes|0-4]` sets the page (no argument = one press of the debug overlay key), `dbg state` answers with the
text of the page as the last frame drew it, `dbg only ADDR` limits the Target page to one entity. `tools/dbgoverlay_check.py`
runs it all in a hidden game and saves a picture of each page at 16:9 and at a phone's shape.

## Report a problem (F5 > Tools)

One page for what went wrong, in four steps: **1 Capture** (*Capture now*, or the bug capture key you pressed earlier: the page says how long ago),
**2 What happened?** (Picture glitch / Crash or freeze / Sound / Mod problem / Controls / Other, and a one-line note if you like),
**3 Make the report** (a scrubbed zip of the capture, the log's end, `sa.ini` and `category.txt`; a capture under 5 minutes old is
reused, else a new one is taken) and **4 Send it** (*Share* on a phone, *Show in folder* on a computer, *Copy summary*). Below it: the
plugins' health (on / off / switched off after errors; errors, refusals, notes, the last message), the run log's name, how the last run
ended, a switch for safe mode at the next start and a button that saves a crash-style report folder now. Esc, B / Circle, Start or
the X in its header close it; the game gets no input while it is open. No key by default; bind one in Settings (F2) > Controls >
Menu and tool keys > Report a problem page (`controls.report_key`). `docs/REPORTING.md`.

Hidden test runs: `tools/gamectl.py bugshot` presses it and answers when the folder is written (`ok <folder>
frames=<n> files=<n> before=<n> mb=<size> write_ms=<ms>`); `press F9` works too; `bugshot status` shows the settings,
the frames kept so far and the mean CPU time per kept frame.

## Recording video (Ctrl+Shift+F12)

**Ctrl+Shift+F12** (**F12** with *Tool keys* = Plain F-keys) starts recording a video of the game, F12 again stops it: the window as you see it (HUD, menus, overlays) and
the game's sound, as an `.mp4` in `recordings/` in the data folder. A red dot with the time and size shows at the top
while it runs (not in the video). Nothing is recorded unless you press it. Folder, frame rate, size, quality, file
splitting and the encoder: Settings (F2) > General > Recording; the key: Controls > Menu and tool keys > Record video
(`controls.record_key`). Everything else - limits, formats, privacy: docs/RECORDING.md.

## Automated runs

`tools/gamectl.py` (`PS2X_CONTROL=1`, always on in hidden runs) presses keys, takes screenshots and prints performance
counters (`gamectl.py --help`). Controls testing: `ctx` (`ok <foot|car|bike|boat|aircraft|menu> <ped> <vehicle>`),
`pad` (the last report the game read: context, button word active low, sticks in percent), `mouse <dx> <dy>
[polls]` (counts per pad poll for the next polls; hidden runs have no real mouse; the camera is held by the mouse for a few
seconds after), `mlook` (what the direct look last wrote: camera mode, yaw, pitch x1000, lock-ons cleared), `driveby` (mouse drive-by
state, whether the drive-by task runs, camera mode, radio wheel steps) and
`padhold <hex mask>` (report bits held down on top of the keys, 0 releases).

Touch controls: `touch` (state: mode, what is shown, context, the pad they send, layout size), `touch on|off|auto` (the
mode for this run), `touch down|move|up|cancel <finger> <target>` (a synthetic touch through SDL's finger events;
target `@CROSS`, `@STICK+60,0` - UI coordinates from a control's middle -, `@top:settings` (`hide`, `trainer`, `multiplayer`), or `fx fy` as fractions of the
window), `touch edit on|off`, `touch context <on_foot|car|aircraft|menu...>` (what the editor shows), `touch page contexts|more|layouts|off` (its sheet), `touch undo`, `touch hand
left|right`, `touch scale <70-140>`, `touch opacity <30-100>` (the top row has its own size and opacity: F2 > Customize screen > Button look, `touch.top_scale` 60-140, `touch.top_opacity` 20-100), `touch look on|off|<1-20>` (drag to look around, its
speed). Hidden runs read the touch pad although they ignore the physical one; a synthetic touch on no control reaches
the menus as a finger (`menu state` and `trainer menu` tell what is selected).
