-- stunt-timer (API 0.5): the air time of a jump in a vehicle, and the best one. F8 resets the best.
-- Uses vehicle.isInAir (all four wheels off the ground) and timer.after / timer.every (0.5).
if game.api < "0.5" then hud.toast("stunt-timer needs API 0.5") return end

local best, shown = 0, nil          -- best air time (s); the last jump's text while it is on screen
local airSince, hideTimer = nil, nil
local MIN = 0.4                      -- a hop shorter than this is not a jump

keys.on("F8", function() best = 0; shown = nil; hud.toast("stunt timer: best reset") end)

-- look at the car 10 times a second (a timer, not a frame handler: a jump does not need more)
timer.every(100, function()
  local car = player.vehicle()
  local air = car ~= nil and vehicle.isInAir(car)
  if air and not airSince then airSince = game.ms() end
  if not air and airSince then
    local secs = (game.ms() - airSince) / 1000
    airSince = nil
    if secs >= MIN then
      if secs > best then best = secs end
      shown = string.format("Jump  %.1f s%s", secs, secs >= best and "  (best)" or "")
      if hideTimer then timer.cancel(hideTimer) end
      hideTimer = timer.after(4000, function() shown = nil; hideTimer = nil end) -- one call, 4 s later
    end
  end
end)

events.on("frame", function()
  if airSince then
    hud.text(320, 60, string.format("%.1f s", (game.ms() - airSince) / 1000), 30, 0xE8A33D, { align = "center" })
  elseif shown then
    hud.text(320, 60, shown, 24, 0xFFFFFF, { align = "center" })
  end
  if best > 0 then hud.text(20, 40, string.format("Best jump %.1f s", best), 16, 0xC8C8C8, { anchor = "left" }) end
end)
