# Icon packs for the touch buttons

You can replace the pictures on the touch buttons with your own.

## Use a pack

1. Get the pack's zip file onto your device.
2. Open the settings: *Customize screen > Button look > Import icon pack > Choose file*, and pick the zip.
3. The pack is used at once. *Button icons* switches between *Our icons*, *PS2 buttons* and your packs.

On a computer you can also put a folder of pictures into `icon_packs/<pack name>/` in the game's data folder
(beside `touch_controls.json`), then start the game again.

## Make a pack

Start from [icon-pack-template.zip](icon-pack-template.zip): it holds every built-in picture under the right name.
Replace the ones you want and zip them again. A pack may hold only a few pictures; the rest stay built-in.
The zip's inner folder name is the pack's name. Importing a pack with the same name replaces it.

| File | Button |
|---|---|
| `fire.svg` | attack, when no weapon picture fits |
| `fire_melee.svg`, `fire_gun.svg`, `fire_smg.svg`, `fire_shotgun.svg` | attack with a melee weapon, pistol, SMG, shotgun |
| `fire_rifle.svg`, `fire_sniper.svg`, `fire_heavy.svg`, `fire_thrown.svg`, `fire_spray.svg` | attack with a rifle, sniper rifle, heavy weapon, thrown weapon or spray can |
| `fire_knuckles.svg`, `fire_knife.svg`, `fire_cleaver.svg`, `fire_machete.svg`, `fire_katana.svg`, `fire_axe.svg`, `fire_hammer.svg`, `fire_shovel.svg`, `fire_baton.svg`, `fire_chainsaw.svg`, `fire_screwdriver.svg`, `fire_hook.svg`, `fire_flowers.svg` | attack with that very weapon |
| `fire_machinegun.svg`, `fire_minigun.svg`, `fire_flame.svg`, `fire_molotov.svg`, `fire_gas.svg`, `fire_mine.svg`, `fire_dynamite.svg` (satchels, firecrackers), `fire_detonator.svg` | machine gun, minigun, flamethrower, molotov, tear gas, land mine, explosives, detonator |
| `fire_extinguisher.svg`, `fire_camera.svg`, `fire_goggles.svg`, `fire_parachute.svg` | use the fire extinguisher, camera, goggles, parachute |
| `fire_slingshot.svg`, `fire_egg.svg`, `fire_marbles.svg`, `fire_stink.svg`, `fire_powder.svg`, `fire_potato.svg`, `fire_firework.svg`, `fire_brick.svg`, `fire_ball.svg` (any other thing to throw), `fire_football.svg`, `fire_soccer.svg`, `fire_frisbee.svg`, `fire_apple.svg`, `fire_banana.svg` | Bully: shoot or throw it |
| `fire_cricket.svg`, `fire_pipe.svg`, `fire_broom.svg`, `fire_pitchfork.svg`, `fire_umbrella.svg`, `fire_lid.svg`, `fire_flashlight.svg` | Bully: what is in the hand |
| `grab.svg`, `get_off.svg`, `pedal.svg`, `skateboard.svg`, `items.svg`, `tasks.svg`, `map.svg` | Bully: grab or use, get off and pedal a bicycle, skateboard, next item, tasks, map |
| `sprint.svg`, `jump.svg`, `crouch.svg`, `aim.svg`, `action.svg` | on foot |
| `enter.svg`, `exit.svg` | get into and out of a vehicle |
| `gas.svg`, `brake.svg`, `h_brake.svg`, `horn.svg`, `thrust.svg` | vehicles |
| `burnout.svg`, `wheelie.svg`, `stoppie.svg` | vehicle stunts |
| `lock.svg` | accelerator lock in Stories |
| `behind.svg`, `look_l.svg`, `look_r.svg`, `camera.svg` | looking around. The game mirrors `look_l.svg`, so draw both side views facing right |
| `weapon.svg`, `radio.svg`, `mission.svg`, `pause.svg` | weapon change, radio, side mission, pause |

Picture rules:

- SVG made of filled `<path>` shapes, with a `viewBox`. Convert lines (strokes), circles, rectangles, text and
  transforms to paths first ("Stroke to path" / "Object to path" in Inkscape).
- Colours are ignored: every picture is drawn white on the button.
- No background shape. A plain square behind the picture is left out; any other background hides the picture. At most 1 MB per picture and 32 MB per zip.

Share only pictures you are allowed to share, and credit their authors in the zip.
The template contains the original DiscTailor artwork and its `CREDITS.md`. It includes every shared
action icon. Each game uses the ones that match its controls. The movement stick, directional arrows and
controller symbols in menus and dance sequences are drawn separately and keep their usual shapes.
