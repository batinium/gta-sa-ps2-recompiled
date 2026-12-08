-- wanted-lock: F1 toggles. While on, the wanted level is held at the level it had when you switched on (0 if none).
local locked, level = false, 0

keys.on("F1", function()
  locked = not locked
  if locked then level = player.wanted() or 0 end
  hud.toast(locked and ("wanted locked at " .. level) or "wanted lock off")
end)

-- the event fires when the level changes; put it back (checked every 100 ms by the API)
events.on("wanted_change", function(now, before)
  if locked and now ~= level then
    player.setWanted(level)
    log(string.format("wanted %d -> %d, restored to %d", before, now, level))
  end
end)
