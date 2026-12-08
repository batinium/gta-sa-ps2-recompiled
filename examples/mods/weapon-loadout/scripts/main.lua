-- weapon-loadout: End picks a set, Delete gives it. Weapon ids as in weapon.dat.
local SETS = {
  {name = "street",  {5, 1}, {22, 90}, {28, 200}},
  {name = "assault", {24, 70}, {25, 60}, {31, 400}},
  {name = "sniper",  {23, 60}, {29, 300}, {34, 40}},
  {name = "blast",   {26, 40}, {16, 8}, {30, 300}},
}
local cur = 1

keys.on("End", function()
  cur = cur % #SETS + 1
  hud.toast("set: " .. SETS[cur].name)
end)

keys.on("Delete", function()
  local set = SETS[cur]
  for _, w in ipairs(set) do
    local ok, err = player.giveWeapon(w[1], w[2])
    if not ok then log("giveWeapon " .. w[1] .. ": " .. tostring(err)) end
  end
  hud.toast("given: " .. set.name)
end)

events.on("weapon_change", function(now) log("holding weapon " .. now) end)
