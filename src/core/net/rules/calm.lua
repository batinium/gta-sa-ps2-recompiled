-- Who among the others asks how much of this player. A game may be changed, or simply broken: whoever sends invitations without end must not use up what
-- this game may send itself (an answer goes out for each), and an invitation that was refused or taken back does not come again at once.
--   local calm = require("lib/calm")(game.ms)
local BURST, EVERY = 5, 2000 -- questions of one player at once, then one in so many ms
local RESTS = { 0, 5000, 15000, 30000, 60000, 120000, 300000 } -- ms without an invitation of theirs after the first, second ... that came to nothing; the first may have been a slip
local FORGOTTEN = 600000 -- ms

return function(ms)
  local M, of = {}, {}
  local function get(from)
    local p = of[from]
    if not p then p = { left = BURST, at = ms(), vain = 0, vain_at = 0, rest = 0 } of[from] = p end
    return p
  end
  function M.take(from) -- false: too much, no answer
    local p, now = get(from), ms()
    p.left, p.at = math.min(BURST, p.left + (now - p.at) / EVERY), now
    if p.left < 1 then return false end
    p.left = p.left - 1
    return true
  end
  function M.vain(from) -- an invitation of theirs came to nothing
    local p, now = get(from), ms()
    if now - p.vain_at > FORGOTTEN then p.vain = 0 end
    p.vain, p.vain_at = p.vain + 1, now
    p.rest = now + RESTS[math.min(p.vain, #RESTS)]
  end
  function M.rests(from) return ms() < get(from).rest end
  function M.line(from) -- a line for the log about them: nil when the last one is less than a minute old, else how many were left out since
    local p, now = get(from), ms()
    if p.line_at and now - p.line_at < 60000 then p.unsaid = p.unsaid + 1 return nil end
    local n = p.unsaid or 0
    p.line_at, p.unsaid = now, 0
    return n
  end
  function M.forget(from) if from then of[from] = nil else of = {} end end -- a game has begun with them, or they have left; nil: everybody
  return M
end
