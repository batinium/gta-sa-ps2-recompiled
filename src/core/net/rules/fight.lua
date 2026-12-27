-- The fight itself: who takes part, who got whom, when it ends. Like race.lua: this file talks to the other games and does not touch the world;
-- fights.lua looks at `phase` and does what it says.
--
--   free -> asking (I proposed it) ----------> placing -> ready -> countdown -> fighting -> over -> free
--        -> asked (somebody else did) -> joined ---^                    ^
--        -> asked, M.late (a fight goes on) -> placing -----------------'
--
-- Whoever proposed it decides who starts and when; after that nobody decides for anybody, so a fight goes on when its maker leaves. Each game tells
-- one thing about its own player only: "I am down, and this one did it". Nobody can give themselves a point; everybody counts the same.
local words = require("words")
local calm, greets = require("lib/calm")(game.ms), require("lib/calm")(game.ms) -- apart: whoever greets often may still invite
local T, K = words.text, words.key -- only for this player's screen: a message to the others is numbers, never a text
local M = { phase = "free", people = {}, has = {} }

local CHANNEL = multiplayer.channel("multiplayer-fight 1") -- the 1 is the version of these messages, not of the mod
local ASK, START, LOST = 25000, 20000, 60000 -- ms: to answer; to get to the place; nothing heard from the maker
M.SAFE = 2000 -- ms: nobody can hurt who has just stood up, until they shoot
local COUNT, AFTER, AGAIN = 3000, 1500, 1500 -- the countdown; news that was on its way when it ended still counts; nobody falls twice within this
M.COUNT, M.MOST = COUNT, 8
M.HERE = 0 -- the place: 0 is where the maker stood, else the number of a ready one
M.GOALS = { { K"First to %d kills", 5 }, { K"First to %d kills", 10 }, { K"First to %d kills", 20 }, { K"%d minutes", 5, true }, { K"%d minutes", 10, true } }
M.ARMS = { K"Pistols", K"Mixed weapons", K"Heavy weapons", K"Fists" }
M.places = 0 -- how many ready places there are (arena.lua)

local function int(v, low, high) return math.type(v) == "integer" and v >= low and v <= high end
local function me() return M.me or multiplayer.id() or 1 end
local function say(text) hud.toast(text) end
function M.name(n)
  if n == me() then return T"You" end
  local p = multiplayer.player(n)
  return p and p.name ~= "" and p.name or M.people[n] and M.people[n].name or T("Player %d", n)
end
function M.goal_text(goal) return T(M.GOALS[goal][1], M.GOALS[goal][2]) end
function M.limit() local g = M.GOALS[M.goal] return not g[3] and g[2] or nil, g[3] and g[2] * 60000 or nil end -- kills, or ms

local function reset()
  if M.phase == "asked" then calm.vain(M.owner) end -- refused, taken back, or begun without an answer
  M.phase, M.owner, M.id, M.goal, M.arms, M.place, M.x, M.y, M.z, M.people = "free", nil, nil, nil, nil, nil, nil, nil, nil, {}
  M.goAt, M.until_, M.gone, M.over, M.late, M.me, M.heard = nil, nil, nil, nil, nil, nil, nil
end
local function stop(why)
  if why then say(why) end
  reset()
end
M.leave = stop
local function add(n) M.people[n] = { kills = 0, deaths = 0, fell = -AGAIN, name = n ~= me() and M.name(n) or nil } end
local function mine() return M.owner == me() end
function M.others() -- who this player fights with
  local l = {}
  for n = 1, M.MOST do if n ~= me() and M.people[n] and not M.people[n].out then l[#l + 1] = n end end
  return l
end

-- ---- the maker's side ----
local function lineup()
  local l = {}
  for n = 1, M.MOST do
    if M.people[n] and not M.people[n].waiting then l[#l + 1] = n; M.people[n].slot = #l else M.people[n] = nil end
  end
  if #l < 2 then
    CHANNEL.send("stop", M.id)
    return stop(T"Nobody joins: no fight")
  end
  CHANNEL.send("lineup", M.id, table.unpack(l))
  M.phase, M.until_ = "placing", game.ms() + START
end
local function invite(to) CHANNEL.sendTo(to, "invite", M.id, M.goal, M.arms, M.place, M.x, M.y, M.z) end

function M.propose(goal, arms, place, x, y, z) -- x, y, z: where this player stands
  local l = {}
  for _, p in ipairs(multiplayer.players()) do if not p.me and M.has[p.id] then l[#l + 1] = p.id end end
  if #l == 0 then return say(T"There is nobody to fight") end
  reset()
  M.me = multiplayer.id()
  M.owner, M.id, M.goal, M.arms, M.place, M.x, M.y, M.z = me(), math.random(1, 2000000000), goal, arms, place, x, y, z
  add(me())
  M.phase, M.until_ = "asking", game.ms() + ASK
  for _, n in ipairs(l) do add(n); M.people[n].waiting = true; invite(n) end
end
function M.start_now() if M.phase == "asking" then lineup() end end
function M.cancel() -- for everybody
  if not mine() then return end
  CHANNEL.send("stop", M.id)
  if M.phase == "fighting" then M.finish(game.ms()) else stop(T"The fight is off") end
end

-- ---- everybody ----
function M.answer(yes)
  if M.phase ~= "asked" then return end
  if M.late then
    if not yes then return reset() end
    M.me = multiplayer.id()
    add(me())
    M.phase, M.until_ = "placing", game.ms() + START
    return
  end
  CHANNEL.sendTo(M.owner, "answer", M.id, yes and 1 or 0)
  if yes then M.me, M.phase, M.until_ = multiplayer.id(), "joined", game.ms() + LOST else reset() end
end

function M.give_up()
  if M.phase == "free" or M.phase == "over" then return end
  if M.phase == "asking" then return M.cancel() end
  CHANNEL.send("out", M.id)
  stop(T"You are not in the fight any more")
end

function M.in_place() -- fights.lua: this player stands there with the weapons
  if M.phase ~= "placing" then return end
  if M.late then
    M.phase, M.heard = "fighting", game.ms() + 5000
    return CHANNEL.send("enter", M.id)
  end
  M.phase = "ready"
  if mine() then M.people[me()].ready = true else CHANNEL.sendTo(M.owner, "ready", M.id) end
  if M.gone then M.phase, M.goAt = "countdown", M.gone + COUNT end
end

function M.finish(now)
  if M.phase == "fighting" then M.phase, M.over = "over", now end
end
local function counts(now) return M.phase == "fighting" or M.phase == "over" and now < M.over + AFTER end
local function fell(n, by, now)
  local p, killer = M.people[n], M.people[by]
  p.deaths, p.fell = p.deaths + 1, now
  if killer and by ~= n then
    killer.kills = killer.kills + 1
    local most = M.limit()
    if most and killer.kills >= most then M.finish(now) end
  end
end
function M.down(by) -- this player has fallen; by: who did it, 0: nobody
  if M.phase ~= "fighting" then return end
  CHANNEL.send("died", M.id, M.people[me()].deaths + 1, by)
  fell(me(), by, game.ms())
end

function M.protected(yes) -- this player, from now on or not any more
  if M.phase == "fighting" then CHANNEL.send("safe", M.id, yes and 1 or 0) end
end
function M.safe(now) -- who of the others is
  local l = {}
  for n, p in pairs(M.people) do if n ~= me() and now < (p.safe or 0) then l[#l + 1] = n end end
  table.sort(l)
  return l
end

local function go(now)
  M.gone = now
  if M.phase == "ready" then M.phase, M.goAt = "countdown", now + COUNT end
end

function M.tick(now) -- often
  if M.phase == "free" then return end
  if M.phase == "asking" then
    local open = false
    for _, p in pairs(M.people) do open = open or p.waiting end
    if not open or now > M.until_ then lineup() end
  elseif M.phase == "asked" then
    if now > M.until_ then M.answer(false) end
  elseif M.phase == "joined" then
    if now > M.until_ then stop(T"The fight did not start") end
  elseif M.phase == "placing" or M.phase == "ready" then
    if mine() and not M.gone then
      local all = true
      for _, p in pairs(M.people) do all = all and (p.ready or p.out ~= nil) end
      if all or (now > M.until_ and M.phase == "ready") then CHANNEL.send("go", M.id); go(now) end
    elseif not mine() and now > M.until_ + LOST then
      stop(T"The fight did not start")
    end
  elseif M.phase == "countdown" then
    if now >= M.goAt then M.phase = "fighting" end
  elseif M.phase == "fighting" then
    local _, long = M.limit()
    if long and now >= M.goAt + long then return M.finish(now) end
    if #M.others() == 0 and now > (M.heard or 0) then
      if M.heard and #M.standing() == 1 then return stop(T"The fight is over") end -- it ended while this one was on the way
      M.finish(now)
    end
  end
end
function M.time_left(now) return math.max(0, (M.until_ or now) - now) end -- to answer
function M.clock(now) -- ms the fight still goes on, nil: it goes by kills
  local _, long = M.limit()
  return long and math.max(0, math.min(long, M.goAt + long - now)) or nil
end

-- the people of the fight, the best first; the same order in every game
function M.standing()
  local l = {}
  for n, p in pairs(M.people) do l[#l + 1] = { id = n, p = p } end
  table.sort(l, function(a, b)
    if a.p.kills ~= b.p.kills then return a.p.kills > b.p.kills end
    if a.p.deaths ~= b.p.deaths then return a.p.deaths < b.p.deaths end
    return a.id < b.id
  end)
  return l
end
function M.draw() local l = M.standing() return l[2] ~= nil and l[1].p.kills == l[2].p.kills and l[1].p.deaths == l[2].p.deaths end

-- ---- what the others say ----
local function on(name, fn) -- only what belongs to the fight this game is in
  CHANNEL.on(name, function(from, id, ...) if M.phase ~= "free" and id == M.id then fn(from, ...) end end)
end
local function from_maker(name, fn) on(name, function(from, ...) if from == M.owner and not mine() then fn(...) end end) end
local function rules(goal, arms, place, x, y, z)
  local function at(v, most) return type(v) == "number" and v >= -most and v <= most end -- false for nan too
  return int(goal, 1, #M.GOALS) and int(arms, 1, #M.ARMS) and int(place, 0, M.places) and at(x, 3500) and at(y, 3500) and at(z, 1500)
end
function M.elsewhere() return false end -- fights.lua: this player is in a race and cannot be asked

CHANNEL.on("hi", function(from, again)
  M.has[from] = true
  if not greets.take(from) then return end -- also an answer to our own: it can bring an invitation
  if again == 1 then CHANNEL.sendTo(from, "hi", 0) end
  if M.phase == "asking" and not M.people[from] then -- came while the others are still asked
    add(from); M.people[from].waiting = true
    return invite(from)
  end
  if M.phase ~= "fighting" or again == 0 or M.people[from] and not M.people[from].out then return end
  for _, n in ipairs(M.others()) do if n < me() then return end end -- one of us tells the one who came that a fight goes on: the lowest number
  local kills, long = M.limit()
  local most, now = 0, game.ms()
  for _, p in pairs(M.people) do most = math.max(most, p.kills) end
  if kills and most >= kills - 1 or long and now > M.goAt + long - 30000 then return end -- nearly over
  CHANNEL.sendTo(from, "running", M.id, M.goal, M.arms, M.place, M.x, M.y, M.z, math.max(0, now - M.goAt))
end)

local function asked(from, id, goal, arms, place, x, y, z)
  reset()
  M.has[from] = true
  M.phase, M.owner, M.id, M.goal, M.arms, M.place, M.x, M.y, M.z, M.until_ = "asked", from, id, goal, arms, place, x, y, z, game.ms() + ASK
end
CHANNEL.on("invite", function(from, id, ...)
  if not int(id, 1, 2000000000) or not rules(...) or not calm.take(from) then return end
  if calm.rests(from) then return CHANNEL.sendTo(from, "answer", id, 0) end
  if M.phase == "asking" and from < me() then M.cancel() end -- both asked at once: the lower number's fight is the one
  if M.phase ~= "free" and M.phase ~= "over" or M.elsewhere() then return CHANNEL.sendTo(from, "answer", id, 0) end
  asked(from, id, ...)
end)
CHANNEL.on("running", function(from, id, goal, arms, place, x, y, z, ms)
  if M.phase ~= "free" or M.elsewhere() or not int(id, 1, 2000000000) or not rules(goal, arms, place, x, y, z) or not int(ms, 0, 86400000) or not calm.take(from) or calm.rests(from) then return end
  asked(from, id, goal, arms, place, x, y, z)
  M.late, M.goAt = true, game.ms() - ms
end)

on("answer", function(from, yes)
  local p = mine() and M.phase == "asking" and M.people[from]
  if not p or not p.waiting then return end
  if yes == 1 then p.waiting = nil else M.people[from] = nil; say(T("%s does not join", M.name(from))) end
end)
from_maker("lineup", function(...)
  if M.late or M.phase ~= "asked" and M.phase ~= "joined" then return end
  local l, seen = { ... }, {}
  for _, n in ipairs(l) do if not int(n, 1, M.MOST) or seen[n] then return end seen[n] = true end
  if not seen[me()] or M.phase == "asked" then return stop(T"The fight began without you") end
  calm.forget(M.owner)
  for i, n in ipairs(l) do add(n); M.people[n].slot = i end
  M.phase, M.until_ = "placing", game.ms() + START
end)
on("ready", function(from) if mine() and M.people[from] then M.people[from].ready = true end end)
from_maker("go", function() if (M.phase == "placing" or M.phase == "ready") and not M.late and not M.gone then go(game.ms()) end end)
from_maker("stop", function()
  if M.phase == "fighting" then say(T("%s ended the fight", M.name(M.owner))) return M.finish(game.ms()) end
  if M.phase ~= "over" then stop(T("%s ended the fight", M.name(M.owner))) end
end)

on("died", function(from, n, by)
  local p, now = M.people[from], game.ms()
  if from == me() or not p or p.out or not counts(now) or now < p.fell + AGAIN then return end
  if not int(n, p.deaths + 1, p.deaths + 2) or not int(by, 0, M.MOST) or by ~= 0 and (by == from or not M.people[by]) then return end
  p.deaths = n - 1
  fell(from, by, now)
end)
on("out", function(from)
  local p = M.people[from]
  if not p or from == me() or p.out then return end
  say(T("%s leaves the fight", M.name(from)))
  if M.phase == "asking" then M.people[from] = nil else p.out = true end
end)
on("enter", function(from) -- somebody comes in late, with no points; everybody tells them their own
  if M.phase ~= "fighting" or from == me() or M.people[from] and not M.people[from].out or not calm.take(from) then return end
  add(from)
  M.people[from].safe = game.ms() + M.SAFE
  say(T("%s joins the fight", M.name(from)))
  CHANNEL.sendTo(from, "score", M.id, M.people[me()].kills, M.people[me()].deaths)
end)
on("safe", function(from, yes) -- only what is seen: their own game says what a hit costs
  if M.people[from] then M.people[from].safe = yes == 1 and game.ms() + M.SAFE or 0 end
end)
on("score", function(from, kills, deaths) -- only who has just come in listens
  if M.phase ~= "fighting" or not M.heard or game.ms() > M.heard or M.people[from] or not int(kills, 0, 1000) or not int(deaths, 0, 1000) then return end
  add(from)
  M.people[from].kills, M.people[from].deaths = kills, deaths
end)

function M.hello() if multiplayer.active() then CHANNEL.send("hi", 1) end end
function M.left(n)
  M.has[n] = nil
  calm.forget(n) greets.forget(n) -- somebody else may sit there next
  if M.phase == "free" then return end
  local before = M.phase == "asked" or M.phase == "joined" or (M.phase == "placing" or M.phase == "ready") and not M.gone
  if n == M.owner and before and not M.late then return stop(T"Whoever made the fight has left") end
  local p = M.people[n]
  if not p then return end
  if M.phase == "asking" then M.people[n] = nil else p.out = true end
end
function M.disconnected()
  M.has = {}
  calm.forget() greets.forget()
  if M.phase == "free" or M.phase == "over" then return end
  if M.phase == "fighting" then say(T"The connection ended: the fight is over") return M.finish(game.ms()) end
  stop(T"The connection ended: no fight")
end

return M
