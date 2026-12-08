-- ped-escort: Page Up spawns an armed ped next to you that keeps close (it is moved, not AI-controlled);
-- Page Down sends it away. The API has no group or follow commands, so "following" is a teleport when it is far away.
-- Note: Page Up / Down are also the camera zoom keys; change them if that bothers you.
local MODEL, WEAPON = 102, 30   -- ped model id, weapon id (30 = AK-47)
local buddy

local function remove()
  if buddy then world.deletePed(buddy); buddy = nil end
end

keys.on("Page Up", function()
  remove()
  local p, err = world.spawnPed(MODEL, 4)
  if not p then hud.toast("spawn failed: " .. tostring(err)) return end
  buddy = p
  game.native("GIVE_WEAPON_TO_CHAR", p, WEAPON, 300)
  game.native("SET_CURRENT_CHAR_WEAPON", p, WEAPON)
  hud.toast("escort on")
end)

keys.on("Page Down", function() remove(); hud.toast("escort off") end)

thread(function()
  while true do
    if buddy then
      if ped.isDead(buddy) then buddy = nil
      else
        local px, py = player.position()
        local bx, by = ped.position(buddy)
        if (px - bx) ^ 2 + (py - by) ^ 2 > 15 * 15 then
          local x, y, z = world.offsetFromPlayer(2, -2, 0)
          ped.setPosition(buddy, x, y, z)
        end
      end
    end
    wait(500)
  end
end)

events.on("unload", function() log("escort unloading") end)
