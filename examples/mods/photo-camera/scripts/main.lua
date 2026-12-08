-- photo-camera (API 0.3): Keypad 0 puts a fixed camera in front of the player looking at them, Keypad 0 again gives it back.
-- Keypad . lifts the camera a metre each press while it is on. The HUD text shows what is on.
local on, lift = false, 0

local function place()
  local px, py, pz = player.position()
  local cx, cy, cz = world.offsetFromPlayer(0, 6, 1.5 + lift)
  if not cx then return end
  camera.setFixed(cx, cy, cz, px, py, pz + 0.6) -- look at about chest height
end

keys.on("Keypad 0", function()
  on = not on
  if on then lift = 0; place() else camera.restore() end
  hud.toast(on and "photo camera on" or "photo camera off")
end)

keys.on("Keypad .", function()
  if not on then return end
  lift = (lift + 1) % 5
  place()
end)

events.on("frame", function()
  if on then hud.text(320, 20, "PHOTO CAMERA   Keypad 0 exit   Keypad . raise", 16, 0xFFFFFF, { align = "center" }) end
end)
