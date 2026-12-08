-- settings-gauge (API 0.4): a speed gauge whose options are the mod's own settings page (F5 > Mods > this mod > Settings).
-- show, units, size and hotkey are declared in mod.ini ([settings]); "opacity" is declared here, in Lua. The game stores the values in
-- settings.ini in this folder, tells the script when one changes, and shows clashes of the hotkey on the Mod keys page.
settings.register{ key = "opacity", label = "Background", type = "number", min = 0, max = 255, step = 15, default = 150,
                   help = "How dark the box behind the number is (0 = none)." }

local shown = settings.get("show")                -- a boolean: the toggle
events.on("on_setting_changed", function(key, value)
  if key == "show" then shown = value end
  log("setting " .. key .. " = " .. tostring(value))
  hud.toast("settings-gauge: " .. key .. " = " .. tostring(value))
end)

events.on("key", function(k) -- the hotkey is a setting too: compare with whatever the player chose
  local want = settings.get("hotkey")
  if want ~= "" and string.lower(k) == string.lower(want) then
    settings.set("show", not settings.get("show")) -- fires on_setting_changed, saved like a change on the page
  end
end)

local speed = 0
events.on("frame", function()
  if not shown then return end
  local car = player.vehicle()
  if not car then speed = 0; return end
  speed = speed + (vehicle.speed(car) * 3.6 - speed) * 0.25
  local mph = settings.get("units") == "mph"
  local v = mph and speed * 0.621371 or speed
  local k = settings.get("size") / 100              -- a number setting is a number (an integer when its step is whole)
  hud.rect(620 - 150 * k, 428 - 62 * k, 150 * k, 62 * k, { 0, 0, 0, settings.get("opacity") }, { round = 6, anchor = "right" })
  hud.text(600, 428 - 58 * k, string.format("%d", math.floor(v + 0.5)), 28 * k, 0xE8A33D, { align = "right", anchor = "right" })
  hud.text(600, 428 - 28 * k, mph and "mph" or "km/h", 13 * k, 0xC8C8C8, { align = "right", anchor = "right" })
end)
