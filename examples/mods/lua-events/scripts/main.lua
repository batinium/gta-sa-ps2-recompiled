-- lua-events: shows the events, the getters and a hotkey. Everything it prints goes to `lua log lua-events`.
hud.toast("lua-events loaded (F8 = status)")

events.on("vehicle_enter", function(car)
  log(string.format("entered vehicle model %s, health %s", tostring(vehicle.model(car)), tostring(vehicle.health(car))))
  hud.toast("driving model " .. tostring(vehicle.model(car)))
end)

events.on("vehicle_exit", function(car)
  log("left the vehicle")
end)

events.on("weapon_change", function(now, before)
  log(string.format("weapon %d -> %d (ammo %s)", before, now, tostring(player.ammo(now))))
end)

events.on("wanted_change", function(now, before)
  hud.toast(string.format("wanted %d -> %d", before, now))
end)

events.on("money_change", function(now, delta)
  log(string.format("money %d (%+d)", now, delta))
end)

events.on("player_died", function() log("player died") end)

-- a hotkey: print the player's state
keys.on("F8", function()
  local x, y, z = player.position()
  hud.toast(string.format("%.0f %.0f %.0f  hp %d  armour %d  weapon %d",
    x, y, z, player.health(), player.armour(), player.weapon()))
end)

-- a periodic job on its own thread
thread(function()
  while true do
    wait(10000)
    local h, m = clock.get()
    log(string.format("game time %02d:%02d, frame %d", h, m, game.frame()))
  end
end)
