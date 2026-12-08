# photo-camera

Keypad 0 puts a fixed camera 6 m in front of you (1.5 m up) looking at you; walk around and the camera stays where it was
put. Keypad 0 again gives the camera back. Keypad . raises the camera by a metre (five steps, then back to the lowest).

How it works: `camera.setFixed(x, y, z, lookX, lookY, lookZ)` sets the game's fixed camera (the script commands
SET_FIXED_CAMERA_POSITION and POINT_CAMERA_AT_POINT); `camera.restore()` returns to the game camera behind the player.
`hud.text` shows the key hint each frame while it is on.

Needs a running game with a loaded save, and API 0.3. Not in 0.3: field of view, a camera that follows the player, camera shake.
