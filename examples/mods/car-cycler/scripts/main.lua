-- car-cycler: [ and ] choose a model from the list, Home spawns it, End deletes the last spawned car.
local MODELS = {
  {411, "Infernus"}, {541, "Bullet"}, {451, "Turismo"}, {429, "Banshee"}, {560, "Sultan"},
  {475, "Sabre"}, {495, "Sandking"}, {420, "Taxi"}, {409, "Stretch"}, {522, "NRG-500"}, {462, "Faggio"},
}
local idx, last = 1, nil

local function show() hud.toast(string.format("car %d/%d: %s (%d)", idx, #MODELS, MODELS[idx][2], MODELS[idx][1])) end

keys.on("]", function() idx = idx % #MODELS + 1; show() end)
keys.on("[", function() idx = (idx - 2) % #MODELS + 1; show() end)

keys.on("Home", function()
  if last then world.releaseVehicle(last); last = nil end   -- hand the old one back to the game's traffic
  local car, err = world.spawnVehicle(MODELS[idx][1])
  if not car then hud.toast("spawn failed: " .. tostring(err)) return end
  last = car
  vehicle.setColours(car, math.random(0, 126), math.random(0, 126))
  show()
end)

keys.on("End", function()
  if last then world.deleteVehicle(last); last = nil; hud.toast("removed") end
end)

show()
