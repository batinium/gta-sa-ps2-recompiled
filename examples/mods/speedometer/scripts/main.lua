-- speedometer (API 0.3): a gauge at the bottom right of the picture while you drive. F7 on/off, F4 km/h <-> mph.
local on, mph = true, false
local MAX = 220 -- km/h at the end of the bar

keys.on("F7", function() on = not on; hud.toast(on and "speedometer on" or "speedometer off") end)
keys.on("F4", function() mph = not mph; hud.toast(mph and "mph" or "km/h") end)

local speed = 0 -- smoothed km/h

events.on("frame", function()
  if not on then return end
  local car = player.vehicle()
  if not car then speed = 0; return end
  local kmh = vehicle.speed(car) * 3.6              -- metres per second to km/h
  speed = speed + (kmh - speed) * 0.25               -- a little smoothing, the raw value jitters
  local v = mph and speed * 0.621371 or speed
  local frac = math.min(1, speed / MAX)
  local colour = frac < 0.6 and 0x59D96B or (frac < 0.85 and 0xE8A33D or 0xE0483E)
  -- anchored to the right edge: in a wide picture with "Screen edges" the gauge sits at the corner
  hud.rect(470, 366, 150, 62, { 0, 0, 0, 150 }, { round = 6, anchor = "right" })
  hud.text(600, 370, string.format("%d", math.floor(v + 0.5)), 28, colour, { align = "right", anchor = "right" })
  hud.text(600, 400, mph and "mph" or "km/h", 13, 0xC8C8C8, { align = "right", anchor = "right" })
  hud.rect(480, 418, 130, 5, { 60, 60, 60, 200 }, { anchor = "right" })           -- the bar's track
  hud.rect(480, 418, 130 * frac, 5, colour, { anchor = "right" })                   -- the bar
end)
