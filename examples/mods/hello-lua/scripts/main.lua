-- hello-lua: a small example of the mod script API (docs/MODS.md "Scripts").
--   F7  spawn an Infernus in front of the player
--   F6  speedometer toast on / off (while driving)
--   F9  give a pistol
-- Edit this file while the game runs: the mod reloads by itself.

local util = require("util")     -- scripts/util.lua

log("hello from " .. mod.name)
hud.toast("hello-lua loaded: F7 car, F6 speed, F9 pistol")

local INFERNUS = 411
local PISTOL = 22

keys.on("F7", function()
  local car, err = world.spawnVehicle(INFERNUS)
  if not car then
    hud.toast("Spawn failed: " .. tostring(err))
    return
  end
  vehicle.setColours(car, 1, 1)
  local x, y, z = vehicle.position(car)
  hud.toast(string.format("Infernus at %s", util.xyz(x, y, z)))
end)

keys.on("F9", function()
  local ok, err = player.giveWeapon(PISTOL, 60)
  hud.toast(ok and "Pistol given" or ("Weapon failed: " .. tostring(err)))
end)

local speedo = false
keys.on("F6", function()
  speedo = not speedo
  hud.toast(speedo and "Speedometer on" or "Speedometer off")
end)

-- a long-running thread: wait() hands the frame back to the game
thread(function()
  while true do
    if speedo then
      local car = player.vehicle()
      if car then hud.toast(string.format("%.0f km/h", vehicle.speed(car) * 3.6)) end
    end
    wait(3000)
  end
end)

-- remember how often the mod was started (save/ is the only folder a script may write)
local runs = tonumber(fs.read("save/runs.txt") or "0") + 1
fs.write("save/runs.txt", tostring(runs))
log("started " .. runs .. " time(s)")

events.on("unload", function() log("unloading") end)
