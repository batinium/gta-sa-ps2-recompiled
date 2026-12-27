-- Two sums about places: how far, and which way. No game calls in here.
local M = {}
function M.flat(a, b) return math.sqrt((b.x - a.x) ^ 2 + (b.y - a.y) ^ 2) end
-- the game's heading: 0 is north, 90 is west
function M.heading(a, b) return math.deg(math.atan(-(b.x - a.x), b.y - a.y)) % 360 end
return M
