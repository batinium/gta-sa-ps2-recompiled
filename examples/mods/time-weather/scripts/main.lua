-- time-weather: "-" moves the clock one hour on, "=" goes to the next weather type (0..19).
local wid = 0

keys.on("-", function()
  local h, m = clock.get()
  h = (h + 1) % 24
  clock.set(h, m)
  hud.toast(string.format("time %02d:%02d", h, m))
end)

keys.on("=", function()
  wid = (wid + 1) % 20
  weather.set(wid)
  hud.toast("weather " .. wid)
end)
