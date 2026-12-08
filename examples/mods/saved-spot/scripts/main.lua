-- saved-spot: "," saves the position, "." goes back to it. The spot is a file, so it survives a restart.
local FILE = "save/spot.txt"

keys.on(",", function()
  local x, y, z = player.position()
  local h = player.heading()
  fs.write(FILE, string.format("%f %f %f %f", x, y, z, h))
  hud.toast(string.format("saved %.0f %.0f %.0f", x, y, z))
end)

keys.on(".", function()
  local text = fs.read(FILE)
  if not text then hud.toast("no saved spot yet") return end
  local x, y, z, h = text:match("(%S+) (%S+) (%S+) (%S+)")
  x, y, z, h = tonumber(x), tonumber(y), tonumber(z), tonumber(h)
  if not (x and y and z) then hud.toast("saved spot is damaged") return end
  -- in a vehicle the vehicle moves, on foot the player does; teleport() loads the area first
  local car = player.vehicle()
  if car then vehicle.setPosition(car, x, y, z + 1.0) else player.teleport(x, y, z + 1.0) end
  if h and not car then player.setHeading(h) end
  hud.toast("teleported")
end)
