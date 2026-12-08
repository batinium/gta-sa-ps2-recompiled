-- popup-menu: Keypad 5 opens a list menu (ui.menu, API 0.3). Up / Down and Enter choose, Backspace closes.
-- No .fxt is needed: the menu is drawn by the port. The same menu works with the D-pad and Cross / Circle.
local weather_id = 0

local actions = {
  function() world.spawnVehicle(411) end,                                  -- Infernus in front of you
  function() player.giveWeapon(31, 200); player.giveWeapon(22, 100) end,  -- M4 and pistol
  function() weather_id = (weather_id + 1) % 8; weather.set(weather_id) end, -- next weather type
  function() player.setHealth(100); player.addArmour(100) end,             -- full health and armour
}

local items = { "Spawn an Infernus", "M4 and pistol", "Next weather", "Full health and armour" }

keys.on("Keypad 5", function()
  if ui.isOpen() then return end
  ui.menu("Menu", items, function(i)
    actions[i]()
    hud.print("Done.", 1500) -- free text, no text key needed
    return i == 3            -- the weather entry keeps the menu open so you can step through the types
  end)
end)
