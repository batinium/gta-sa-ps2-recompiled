-- The race itself: who takes part, what they told us, who leads. This file talks to the other games and does not touch the world;
-- the game looks at `phase` and does what it says (San Andreas: examples/mods/multiplayer-race, Bully: core/net/match.h, games/bully/net_games.cpp).
--
--   free -> asking (I proposed it) ----------> placing -> ready -> countdown -> racing -> finished -> free
--        -> asked (somebody else did) -> joined ---^
--
-- Whoever proposed the race decides who starts and when. After that nobody decides for anybody: every game measures its own player and
-- tells the others at each checkpoint, so a race goes on when its maker leaves.
-- What comes from another game is checked: is it about this race, is this player in it, is it their turn, is the number possible.
local track, cars, words = require("track"), require("cars"), require("words")
local calm, greets = require("lib/calm")(game.ms), require("lib/calm")(game.ms) -- apart: whoever greets often may still invite
local T, K = words.text, words.key -- only for this player's screen: a message to the others is numbers, never a text
local M = { phase = "free", people = {}, has = {} }

local CHANNEL = multiplayer.channel("multiplayer-race 1") -- the 1 is the version of these messages, not of the mod
local ASK, START, LOST, LAST = 25000, 15000, 60000, 120000 -- ms: to answer; to get to the start; nothing heard from the maker; for the others after the winner
local CALM, LONGEST = 5000, 50000 -- for the maker: after the last answer, or after a look at the cars; all of it, less than LOST
M.COUNT = 3000
M.MOST = 8 -- players
local FASTEST = 120 -- metres a second: nobody is faster over a whole race
local GAVE_UP, TOO_LATE, GONE = 1, 2, 3
M.OUT = { [GAVE_UP] = K"gave up", [TOO_LATE] = K"too late", [GONE] = K"left" }
M.TO_MARKER = 0 -- what a track is called in a message: 0, the number of a ready-made one, or OWN + the maker's number
M.OWN = 100

local function int(v, low, high) return math.type(v) == "integer" and v >= low and v <= high end
local function me() return multiplayer.id() or 1 end
local function say(text) hud.toast(text) end
function M.name(n)
  if n == me() then return T"You" end
  local p = multiplayer.player(n)
  return p and p.name ~= "" and p.name or M.people[n] and M.people[n].name or T("Player %d", n)
end

local function reset()
  if M.phase == "asked" then calm.vain(M.owner) end -- refused, taken back, or begun without an answer
  M.phase, M.owner, M.id, M.track, M.people, M.goAt, M.first, M.until_, M.parts, M.gone, M.over = "free", nil, nil, nil, {}, nil, nil, nil, nil, nil, nil
  M.car, M.changed, M.asked_at, M.answered, M.told = nil, nil, nil, nil, nil
end
local function stop(why)
  if why then say(why) end
  reset()
end
M.leave = stop
function M.elsewhere() return false end -- main.lua: this player is in a fight and cannot be asked
local function add(n) M.people[n] = { passed = 0, ms = 0, name = n ~= me() and M.name(n) or nil } end
local function mine() return M.owner == me() end
local function done(p) return p.out ~= nil or p.time ~= nil end

-- ---- the maker's side ----
local function describe(t, to) -- the invitation, then the checkpoints, four in a message
  local s = t.start
  local function tell(...) if to then return CHANNEL.sendTo(to, ...) end return CHANNEL.send(...) end
  tell("invite", M.id, #t.points, t.laps, track.sum(t), t.code, s.x, s.y, s.z, s.h)
  for i = 1, #t.points, 4 do
    local v = {}
    for k = i, math.min(i + 3, #t.points) do local p = t.points[k]; v[#v + 1] = p.x; v[#v + 1] = p.y; v[#v + 1] = p.z end
    tell("points", M.id, i, table.unpack(v))
  end
  tell("car", M.id, M.car) -- a message of its own: an older copy of these races does not know it and goes on
end

local function others() -- players who have the mod
  local l = {}
  for _, p in ipairs(multiplayer.players()) do if not p.me and M.has[p.id] then l[#l + 1] = p.id end end
  return l
end

local function lineup()
  local l = {}
  for n = 1, M.MOST do
    if M.people[n] and not M.people[n].waiting then l[#l + 1] = n; M.people[n].slot = #l else M.people[n] = nil end
  end
  CHANNEL.send("car", M.id, M.car)
  CHANNEL.send("lineup", M.id, table.unpack(l))
  M.phase, M.until_ = "placing", game.ms() + START
end

function M.propose(t)
  reset()
  M.owner, M.id, M.track, M.car = me(), math.random(1, 2000000000), t, cars.first(t.code, settings.get("car"))
  add(me())
  local l = multiplayer.active() and others() or {}
  if #l == 0 then
    if multiplayer.active() and #multiplayer.players() > 1 then say(T"Nobody else has the race mod: you drive alone") end
    return lineup()
  end
  for _, n in ipairs(l) do add(n); M.people[n].waiting = true end
  M.phase, M.asked_at, M.until_ = "asking", game.ms(), game.ms() + ASK
  describe(t)
end
function M.choose(model) -- the car for everybody, until the race starts
  if M.phase ~= "asking" or not cars.name(model) then return end
  if model ~= M.car then M.changed = game.ms() end
  M.car = model
  CHANNEL.send("car", M.id, model)
end
function M.hold(now) -- the maker looks at the cars: no start meanwhile, nor right after it
  if M.phase == "asking" then M.until_ = math.min(M.asked_at + LONGEST, math.max(M.until_, now + CALM)) end
end
function M.start_now() if M.phase == "asking" then lineup() end end

function M.cancel() -- for everybody
  if mine() then CHANNEL.send("stop", M.id) end
  stop(T"The race is off")
end

-- ---- everybody ----
function M.answer(yes)
  if M.phase ~= "asked" then return end
  CHANNEL.sendTo(M.owner, "answer", M.id, yes and 1 or 0)
  if yes then M.phase, M.until_ = "joined", game.ms() + LOST else reset() end
end

function M.give_up(why)
  if M.phase == "free" or M.phase == "finished" then return end
  if M.phase == "asking" then return M.cancel() end
  CHANNEL.send("out", M.id, why or GAVE_UP)
  if M.phase == "racing" and M.people[me()] then
    M.people[me()].out, M.phase = why or GAVE_UP, "finished"
  else
    stop(T"You are not in the race any more")
  end
end

-- has finished while others still race: part of it until it is over for all
function M.bound() return M.phase == "finished" and not M.over and multiplayer.active() and M.people[me()] ~= nil and not M.people[me()].out end

function M.in_place() -- main.lua: the car stands at the start
  if M.phase ~= "placing" then return end
  M.phase = "ready"
  if mine() then M.people[me()].ready = true else CHANNEL.sendTo(M.owner, "ready", M.id) end
  if M.gone then M.phase, M.goAt = "countdown", M.gone + M.COUNT end
end

function M.passed() -- main.lua: this player drove through the next checkpoint. Returns true at the finish
  local p = M.people[me()]
  p.passed, p.ms = p.passed + 1, game.ms() - M.goAt
  CHANNEL.send("passed", M.id, p.passed, p.ms)
  if p.passed < track.total(M.track) then return false end
  p.time, M.phase = p.ms, "finished"
  M.first = M.first or game.ms()
  return true
end

local function go(now)
  M.gone = now
  if M.phase == "ready" then M.phase, M.goAt = "countdown", now + M.COUNT end
end

function M.tick(now) -- often
  if M.phase == "free" then return end
  if M.phase == "asking" then
    local open = false
    for _, p in pairs(M.people) do open = open or p.waiting end
    if open then M.answered = nil elseif not M.answered then M.answered, M.until_ = true, math.min(M.until_, now + CALM) end -- a moment for the car
    if now > M.until_ then lineup() end
  elseif M.phase == "asked" then
    if now > M.until_ then M.answer(false) end
  elseif M.phase == "joined" then
    if now > M.until_ then stop(T"The race did not start") end
  elseif M.phase == "placing" or M.phase == "ready" then
    if mine() and not M.gone then
      local all = true
      for _, p in pairs(M.people) do all = all and (p.ready or p.out ~= nil) end
      if all or (now > M.until_ and M.phase == "ready") then CHANNEL.send("go", M.id); go(now) end
    elseif not mine() and now > M.until_ + LOST then
      stop(T"The race did not start")
    end
  elseif M.phase == "countdown" then
    if now >= M.goAt then M.phase = "racing" end
  else -- racing, finished: not longer than LAST after the first one
    if M.phase == "racing" and M.first and now > M.first + LAST then M.give_up(TOO_LATE) end
    if M.phase == "finished" and not M.over then
      local all = true
      for _, p in pairs(M.people) do all = all and done(p) end
      if all or (M.first and now > M.first + LAST + 5000) then M.over = now end
    end
  end
end
-- ms until it starts without the ones who have not answered, or until an invitation ends
function M.time_left(now) return math.max(0, (M.until_ or now) - now) end
-- for the last ones: how long the others still wait, nil before anybody has finished
function M.last_call(now) return M.phase == "racing" and M.first and math.max(0, M.first + LAST - now) or nil end

-- the people of the race, the best first. Who finished: by time; on the way: by checkpoints, then by the distance to the next
function M.standing(at) -- at(n): x, y of a player, or nil
  local l = {}
  for n, p in pairs(M.people) do
    local next_ = track.point(M.track, p.passed + 1)
    local x, y = at(n)
    l[#l + 1] = { id = n, p = p, far = next_ and x and track.flat({ x = x, y = y }, next_) or math.huge }
  end
  local function class(e) return e.p.time and 1 or e.p.out and 3 or 2 end
  table.sort(l, function(a, b)
    if class(a) ~= class(b) then return class(a) < class(b) end
    if a.p.time and a.p.time ~= b.p.time then return a.p.time < b.p.time end
    if a.p.passed ~= b.p.passed then return a.p.passed > b.p.passed end
    if a.far ~= b.far then return a.far < b.far end
    return a.id < b.id
  end)
  return l
end

-- ---- what the others say ----
local function on(name, fn) -- only what belongs to the race this game is in
  CHANNEL.on(name, function(from, id, ...) if M.phase ~= "free" and id == M.id then fn(from, ...) end end)
end
local function from_maker(name, fn) on(name, function(from, ...) if from == M.owner and not mine() then fn(...) end end) end

CHANNEL.on("hi", function(from, again)
  local new = not M.has[from]
  M.has[from] = true
  if again == 1 and greets.take(from) then CHANNEL.sendTo(from, "hi", 0) end
  if new and M.phase == "asking" and not M.people[from] then -- came while the others are still asked
    add(from); M.people[from].waiting = true
    if M.answered then M.until_ = math.min(M.asked_at + LONGEST, game.ms() + ASK) end
    describe(M.track, from)
  end
end)

CHANNEL.on("invite", function(from, id, count, laps, sum, code, x, y, z, h)
  if not int(id, 1, 2000000000) or not int(count, 1, track.MAX_POINTS) or not int(sum, 0, 2147483647) or not int(code, 0, 999) or not calm.take(from) then return end
  if M.elsewhere() or calm.rests(from) then return CHANNEL.sendTo(from, "answer", id, 0) end
  if M.phase == "asking" and from < me() then M.cancel() end -- both asked at once: the lower number's race is the one
  if M.phase ~= "free" and (M.phase ~= "finished" or M.bound()) then
    if M.phase ~= "asking" then CHANNEL.sendTo(from, "answer", id, 0) end
    return
  end
  reset()
  M.has[from] = true
  M.parts = { from = from, id = id, count = count, sum = sum, track = { start = { x = x, y = y, z = z, h = h }, points = {}, laps = laps, code = code } }
end)

CHANNEL.on("points", function(from, id, first, ...)
  local p = M.parts
  if not p or from ~= p.from or id ~= p.id then return end
  local v, have = { ... }, #p.track.points
  if first ~= have + 1 or #v % 3 ~= 0 or #v == 0 or have + #v // 3 > p.count then M.parts = nil return end
  for i = 1, #v, 3 do p.track.points[#p.track.points + 1] = { x = v[i], y = v[i + 1], z = v[i + 2] } end
  if #p.track.points < p.count then return end
  M.parts = nil
  if M.phase ~= "free" then return end
  if track.wrong(p.track) or track.sum(p.track) ~= p.sum then
    local more = calm.line(from)
    return more and log("a track from player " .. from .. " was not usable" .. (more > 0 and ", " .. more .. " more like it" or ""))
  end
  M.phase, M.owner, M.id, M.track, M.until_ = "asked", from, id, p.track, game.ms() + ASK
  M.car = cars.first(p.track.code) -- until we are told; an older copy never says
end)

on("answer", function(from, yes)
  local p = mine() and M.phase == "asking" and M.people[from]
  if not p or not p.waiting then return end
  if yes == 1 then p.waiting = nil else M.people[from] = nil; say(T("%s does not join", M.name(from))) end
end)

from_maker("car", function(model) -- one of the list, and only before the start
  if (M.phase ~= "asked" and M.phase ~= "joined") or not cars.name(model) then return end
  if M.told and model ~= M.car then M.changed = game.ms() end
  M.car, M.told = model, true
end)
from_maker("lineup", function(...)
  if M.phase ~= "asked" and M.phase ~= "joined" then return end
  local l, seen = { ... }, {}
  for _, n in ipairs(l) do if not int(n, 1, M.MOST) or seen[n] then return end seen[n] = true end
  if not seen[me()] or M.phase == "asked" then return stop(T"The race began without you") end
  calm.forget(M.owner)
  for i, n in ipairs(l) do add(n); M.people[n].slot = i end
  M.phase, M.until_ = "placing", game.ms() + START
end)
on("ready", function(from) if mine() and M.people[from] then M.people[from].ready = true end end)
from_maker("go", function() if (M.phase == "placing" or M.phase == "ready") and not M.gone then go(game.ms()) end end)
from_maker("stop", function()
  if M.phase ~= "finished" then stop(T("%s stopped the race", M.name(M.owner))) end
end)

on("passed", function(from, n, ms)
  local p = M.people[from]
  if not p or from == me() or done(p) or not M.gone then return end
  local now = game.ms()
  if n ~= p.passed + 1 or not int(ms, p.ms, math.max(0, now - M.gone + 5000)) then return end
  local last = n == track.total(M.track)
  if last and ms < M.track.length * M.track.laps / FASTEST * 1000 then return end
  p.passed, p.ms = n, ms
  if last then p.time, M.first = ms, M.first or now; say(T("%s finished: %s", M.name(from), track.clock(ms))) end
end)
on("out", function(from, why)
  local p = M.people[from]
  if not p or from == me() or done(p) then return end
  if M.phase == "asking" then M.people[from] = nil else p.out = M.OUT[why] and why or GAVE_UP end
  say(T("%s is out: %s", M.name(from), T(M.OUT[p.out or GAVE_UP])))
end)

function M.hello() if multiplayer.active() then CHANNEL.send("hi", 1) end end
function M.left(n)
  M.has[n] = nil
  calm.forget(n) greets.forget(n) -- somebody else may sit there next
  if M.parts and M.parts.from == n then M.parts = nil end
  if M.phase == "free" then return end
  local before = M.phase == "asked" or M.phase == "joined" or (M.phase == "placing" or M.phase == "ready") and not M.gone
  if n == M.owner and before then return stop(T"Whoever made the race has left") end
  local p = M.people[n]
  if not p then return end
  if M.phase == "asking" then M.people[n] = nil elseif not done(p) then p.out = GONE end
end
-- this player's number changed: 1 without a connection, 1 to 8 with one
local function renumber(old, new)
  M.people[old], M.people[new] = M.people[new], M.people[old]
  if M.owner == old then M.owner = new elseif M.owner == new then M.owner = old end
end
function M.connected(own) if M.phase ~= "free" then renumber(1, own) end end
function M.disconnected(own) -- `own`: the number until now
  M.has, M.parts = {}, nil
  calm.forget() greets.forget()
  if M.phase == "free" then return end
  if M.phase ~= "countdown" and M.phase ~= "racing" and M.phase ~= "finished" then return stop(T"The connection ended: no race") end
  for n, p in pairs(M.people) do if n ~= own and not done(p) then p.out = GONE end end
  renumber(own, 1)
  if M.phase == "racing" then say(T"The connection ended: you go on alone") end
end

return M
