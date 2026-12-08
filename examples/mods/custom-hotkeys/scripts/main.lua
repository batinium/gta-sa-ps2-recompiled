-- custom-hotkeys: three ways to read the keyboard, plus events, with keys that nothing else uses.
--   keys.on("F11", fn)        one key
--   keys.down("Shift")        a modifier held at the moment of the press
--   events.on("key", fn)      every key; filter yourself
-- Keys the game uses (F2 settings, F3 overlay, F5 trainer, F8 shot, F9 bug capture, F10 report, F12 video, WASD...) are not
-- delivered to scripts or clash. F5 > Mods > Mod keys lists what the loaded mods bind.
local counter = 0

keys.on("F11", function()
  if keys.down("Shift") then counter = 0 hud.toast("counter reset") return end
  counter = counter + 1
  hud.toast("F11 pressed " .. counter .. "x (Shift+F11 resets)")
end)

-- a chord on the numpad: Keypad 1 + Keypad 2 together
keys.on("Keypad 2", function()
  if keys.down("Keypad 1") then hud.toast("chord 1+2") end
end)

-- every key press goes to the log
local off = events.on("key", function(k) log("key " .. k) end)
keys.on("Keypad 0", function() off(); hud.toast("key logging off") end)   -- events.on returns a function that removes it

events.on("vehicle_enter", function(car) hud.toast("entered model " .. tostring(vehicle.model(car))) end)
events.on("vehicle_exit", function() hud.toast("left the car") end)
events.on("unload", function() log("custom-hotkeys unloading, counter was " .. counter) end)
