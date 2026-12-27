-- One round of a game, as all the players' computers see it: who was asked, who takes part, the teams, the points, when it ends. This file talks to the
-- other games and does not touch the world; mode.lua looks at `phase` and does what it says. A mode uses mode.lua, not this file.
--
--   free -> asking (I proposed it) ----------> placing -> ready -> countdown -> playing -> over -> free
--        -> asked (somebody else did) -> joined ---^                    ^
--        -> asked, M.late (a round goes on) -> joined -> placing -------'
--
-- One player is the referee (M.ref): whoever proposed the round, and when they leave the one with the lowest number. Only the referee changes `M.state` and
-- the points, and tells the others; everybody has the whole state, so the next referee simply goes on. When the connection ends, the round is over.
--
-- Everything that arrives is checked here, so that a mode gets it for nothing: it comes from somebody of this round, the state only from the referee, every
-- number has the right type and lies in the range that the mode gave. What does not fit is dropped.
local words = require("lib/words")
local calm = require("lib/calm")(game.ms)
local T, K = words.text, words.key -- only for this player's screen: a message to the others is numbers, never a text
local M = { phase = "free", people = {}, state = {}, options = {} }

local PROTOCOL = 1 -- of these messages: one more when their meaning changes. The messages of CALLS must never change, so that old and new can say "another version"
local CALLS = multiplayer.channel("modes") -- of all modes; the game wakes a sleeping one when it hears "call" (sa_lua.cpp)
local LINE = multiplayer.channel("mode " .. mod.name)
local ASK, HERE, START, LOST = 30000, 4000, 20000, 60000 -- ms: to answer; until the other game must have said that it has this mode; to get to the place; nothing heard
local COUNT, AGAIN = 3000, 1500 -- the countdown; nobody falls twice within this
M.COUNT, M.MOST, M.SAFE = COUNT, 8, 2000
local OLD, BUSY, HAS = 2, 3, 1 -- what "got" says

local def -- what the mode said (M.setup)
local on_state, on_left, on_down = function() end, function() end, function() end -- mode.lua
local specs, number = {}, {} -- of the state: by number { name, start, low, high }; name -> number

local function int(v, low, high) return math.type(v) == "integer" and v >= low and v <= high end
local function fits(spec, v) -- spec: { low, high }; two whole numbers: only whole numbers fit
  local low, high = spec[1], spec[2]
  if math.type(low) == "integer" and math.type(high) == "integer" then return int(v, low, high) end
  return type(v) == "number" and v >= low and v <= high -- false for nan too
end
local function me() return M.me or multiplayer.id() or 1 end
local function say(text) hud.toast(text) end
local function title() return T(def.name) end
function M.name(n)
  if n == me() then return T"You" end
  local p = multiplayer.player(n)
  return p and p.name ~= "" and p.name or M.people[n] and M.people[n].name or T("Player %d", n)
end
function M.playing_people(team) -- their numbers, without those who have left
  local l = {}
  for n = 1, M.MOST do
    local p = M.people[n]
    if p and not p.out and not p.waiting and (not team or p.team == team) then l[#l + 1] = n end
  end
  return l
end
function M.others() -- for the places to stand up again (arena.lua): those who can hurt this player
  local l, mine = {}, M.people[me()]
  for _, n in ipairs(M.playing_people()) do if n ~= me() and not (mine and mine.team > 0 and M.people[n].team == mine.team) then l[#l + 1] = n end end
  return l
end
function M.is_referee() return M.phase ~= "free" and M.ref == me() end

-- ---- sending: nothing gets lost when there is too much at once ----
local out = {}
local function post(to, name, ...) out[#out + 1] = { to, name, table.pack(M.id, ...) } end -- to: 0 = all
local function flush()
  while out[1] do
    local m = out[1]
    local ok, why
    if m[1] == 0 then ok, why = LINE.send(m[2], table.unpack(m[3], 1, m[3].n)) else ok, why = LINE.sendTo(m[1], m[2], table.unpack(m[3], 1, m[3].n)) end
    if not ok and tostring(why):find("too many messages", 1, true) then return end -- again with the next picture
    table.remove(out, 1)
  end
end

-- ---- the state ----
local PAIRS = 7 -- of number and value in one message
local function post_state(to, names) -- names: nil = everything
  local list = {}
  if names then for _, name in ipairs(names) do list[#list + 1] = number[name] end else for i = 1, #specs do list[i] = i end end
  for from = 1, #list, PAIRS do
    local l = {}
    for i = from, math.min(#list, from + PAIRS - 1) do l[#l + 1] = list[i]; l[#l + 1] = M.state[specs[list[i]].name] end
    post(to, "state", table.unpack(l))
  end
end
local changed_at = {}
function M.since(name) return game.ms() - (changed_at[name] or game.ms()) end -- ms since it changed
local function take(values) -- name -> value, all of them right: first all are set, then the mode hears of each one
  local l = {}
  for name, v in pairs(values) do
    if M.state[name] ~= v then
      l[#l + 1] = { name, v, M.state[name] }
      M.state[name], changed_at[name] = v, game.ms()
    end
  end
  table.sort(l, function(a, b) return a[1] < b[1] end)
  for _, c in ipairs(l) do on_state(c[1], c[2], c[3]) end
  return l
end
function M.set(values) -- the referee only
  if not M.is_referee() then return false end
  for name, v in pairs(values) do
    local spec = specs[number[name] or 0]
    if not spec then error("set: the mode has no state called " .. tostring(name), 3) end
    if not fits({ spec.low, spec.high }, v) then error(string.format("set: %s = %s is not in its range, %s to %s", name, tostring(v), spec.low, spec.high), 3) end
  end
  local names = {}
  for _, c in ipairs(take(values)) do names[#names + 1] = c[1] end
  if #names == 0 or M.phase == "preparing" then return true end -- (M.begin sends everything)
  if #out > 60 then out = {} post_state(0) M.post_roster() else post_state(0, names) end -- far behind: once everything instead of every step
  return true
end
function M.points(who) return M.state["points" .. who] or 0 end -- who: a player, or a team

local function reset()
  if M.phase == "asked" then calm.vain(M.owner) end -- refused, taken back, or begun without an answer
  out = {}
  M.phase, M.owner, M.ref, M.id, M.place, M.x, M.y, M.z, M.arms, M.people = "free", nil, nil, nil, 0, nil, nil, nil, nil, {}
  M.until_, M.goAt, M.gone, M.over, M.late, M.me, M.winner, M.tell_again, M.prepared = nil, nil, nil, nil, nil, nil, nil, nil, nil
  for _, s in ipairs(specs) do M.state[s.name], changed_at[s.name] = s.start, nil end
end
local function stop(why)
  if why then say(why) end
  flush()
  reset()
end
M.leave = stop

function M.setup(d, state_heard, left_heard, down_heard)
  def, on_state, on_left, on_down = d, state_heard, left_heard, down_heard
  local names = {}
  for name, s in pairs(def.state or {}) do
    assert(type(name) == "string" and type(s) == "table" and #s == 3 and fits({ s[2], s[3] }, s[1]), "state: " .. tostring(name) .. " = { at the start, lowest, highest }")
    names[name] = s
  end
  for n = 1, (def.teams or 0) > 0 and def.teams or M.MOST do names["points" .. n] = { 0, -1000000, 1000000 } end
  local order = {}
  for name in pairs(names) do order[#order + 1] = name end
  table.sort(order) -- the same numbers in every game
  assert(#order <= 100, "state: 100 values at most")
  for i, name in ipairs(order) do specs[i], number[name] = { name = name, start = names[name][1], low = names[name][2], high = names[name][3] }, i end
  for name, l in pairs(def.messages or {}) do
    assert(#l <= 12, "messages: 12 numbers at most: " .. name)
    LINE.on("m " .. name, function(from, id, ...) M.heard(name, from, id, ...) end)
  end
  reset()
end

-- ---- the one who proposes it ----
local function add(n, team) M.people[n] = { team = team or 0, fell = -AGAIN, name = n ~= me() and M.name(n) or nil } end
local function rules()
  local l = {}
  for i = 1, #def.options do l[i] = M.options[i] end
  return table.unpack(l)
end
local function call(to, kind)
  local a = { mod.mode.id, PROTOCOL, mod.mode.sum, M.id, kind, M.x, M.y, M.z, rules() }
  if to == 0 then return CALLS.send("call", table.unpack(a)) end
  return CALLS.sendTo(to, "call", table.unpack(a))
end
function M.post_roster(to)
  local l = {}
  for _, n in ipairs(M.playing_people()) do l[#l + 1] = n + 16 * M.people[n].team end
  post(to or 0, "roster", M.phase == "playing" and math.max(0, game.ms() - M.goAt) or -1, table.unpack(l))
end
local function smaller_team()
  if (def.teams or 0) == 0 then return 0 end
  local best
  for t = 1, def.teams do if not best or #M.playing_people(t) < #M.playing_people(best) then best = t end end
  return best
end

function M.propose(options, place, arms, x, y, z) -- options: the number of the choice of each; x, y, z: where this player stands
  local l = {}
  for _, p in ipairs(multiplayer.players()) do if not p.me then l[#l + 1] = p.id end end
  if #l == 0 then return say(T"There is nobody to play with") end
  if not multiplayer.begin() then return say(T"Another game goes on") end
  reset()
  M.me = multiplayer.id()
  M.options, M.place, M.arms = options, place, arms
  M.owner, M.ref, M.id, M.x, M.y, M.z = me(), me(), math.random(1, 2000000000), x, y, z
  add(me())
  M.phase, M.until_, M.asked_at = "asking", game.ms() + ASK, game.ms()
  for _, n in ipairs(l) do add(n) M.people[n].waiting = true end
  call(0, 0)
end
local function lineup()
  local l = {}
  for n = 1, M.MOST do if M.people[n] and not M.people[n].waiting and #l < mod.mode.max then l[#l + 1] = n else M.people[n] = nil end end
  if #l < mod.mode.min then
    post(0, "stop")
    return stop(#l < 2 and T"Nobody joins: no game" or T("Only %d have joined, it needs %d", #l, mod.mode.min))
  end
  if (def.teams or 0) > 0 then -- shuffled, then one to each team in turn
    for i = #l, 2, -1 do local k = math.random(i) l[i], l[k] = l[k], l[i] end
    for i, n in ipairs(l) do M.people[n].team = (i - 1) % def.teams + 1 end
  end
  M.phase = "preparing" -- mode.lua asks the mode for its places, then calls M.begin()
end
function M.begin()
  if M.phase ~= "preparing" then return end
  post_state(0)
  M.post_roster()
  M.phase, M.until_ = "placing", game.ms() + START
end
function M.start_now() if M.phase == "asking" then lineup() end end
function M.cancel() -- for everybody; the referee's
  if not M.is_referee() then return end
  if M.phase == "playing" then return M.finish() end
  if M.phase == "over" then return end
  post(0, "stop")
  stop(T"The game is off")
end

-- ---- everybody ----
function M.answer(yes)
  if M.phase ~= "asked" then return end
  if not yes then
    if not M.late then post(M.owner, "answer", 0) end
    return stop()
  end
  M.me = multiplayer.id()
  if M.late then post(M.owner, "enter") else post(M.owner, "answer", 1) end
  M.phase, M.until_ = "joined", game.ms() + (M.late and 10000 or LOST)
end
function M.give_up()
  if M.phase == "free" or M.phase == "over" then return end
  if M.phase == "asking" or M.phase == "preparing" then return M.cancel() end
  post(0, "out")
  stop(T"You are not in the game any more")
end
function M.in_place() -- mode.lua: this player stands there
  if M.phase ~= "placing" then return end
  if M.goAt and not M.gone then M.phase = "playing" return end -- it goes on already
  M.phase = "ready"
  if M.is_referee() then M.people[me()].ready = true else post(M.ref, "ready") end
  if M.gone then M.phase, M.goAt = "countdown", M.gone + COUNT end
end

local function best() -- the winner by points, 0: a draw
  local most, who, list = nil, 0, {}
  if (def.teams or 0) > 0 then for t = 1, def.teams do list[t] = t end else list = M.playing_people() end
  for _, w in ipairs(list) do
    local p = M.points(w)
    if not most or p > most then most, who = p, w elseif p == most then who = 0 end
  end
  return who
end
local function ended(winner) M.phase, M.over, M.winner = "over", game.ms(), winner end
function M.finish(winner) -- the referee: it is over. winner: a player or a team, 0: a draw, nil: whoever has the most points
  if M.phase ~= "playing" or not M.is_referee() then return end
  winner = winner or best()
  post(0, "over", winner)
  ended(winner)
end

function M.tell(name, ...) -- to the referee (which may be this very player)
  if M.phase ~= "playing" then return end
  if M.is_referee() then return M.heard(name, me(), M.id, ...) end
  post(M.ref, "m " .. name, ...)
end
function M.heard(name, from, id, ...)
  local spec, n = def.messages[name], select("#", ...)
  local p = M.people[from]
  if M.phase ~= "playing" or id ~= M.id or not M.is_referee() or not p or p.out or n ~= #spec then return end
  for i = 1, n do if not fits(spec[i], (select(i, ...))) then return end end
  if def.heard and def.heard[name] then def.heard[name](from, ...) end
end

local function fell(n, by)
  M.people[n].fell = game.ms()
  on_down(n, by)
end
function M.down(by) -- this player has fallen; by: who did it, 0: nobody
  if M.phase ~= "playing" then return end
  post(0, "died", by)
  fell(me(), by)
end
function M.protected(yes) if M.phase == "playing" then post(0, "safe", yes and 1 or 0) end end
function M.safe(now) -- who of the others nobody can hurt for a moment
  local l = {}
  for n, p in pairs(M.people) do if n ~= me() and now < (p.safe or 0) then l[#l + 1] = n end end
  table.sort(l)
  return l
end

local function next_referee() -- the old one has left
  M.ref = M.playing_people()[1]
  if M.is_referee() then
    post_state(0)
    M.post_roster()
    M.tell_again = game.ms() + 3000 -- somebody may have heard it before they knew that the other one had left
  end
end
local function gone(n, why) -- n has left the round
  local p = M.people[n]
  if not p or p.out then return end
  if M.phase == "asking" or M.phase == "asked" or M.phase == "joined" or M.phase == "preparing" then
    M.people[n] = nil
  else
    p.name, p.out = M.name(n), true
    if why and M.phase ~= "over" then say(T(why, p.name)) end
  end
  if M.phase == "playing" then
    if n == M.ref then next_referee() end
    on_left(n)
  end
end

function M.limit() return def.minutes and M.minutes() * 60000 or nil end -- ms
function M.clock(now) local long = M.limit() return long and math.max(0, math.min(long, M.goAt + long - now)) or nil end
function M.time_left(now) return math.max(0, (M.until_ or now) - now) end -- to answer

local function go(now)
  M.gone = now
  if M.phase == "ready" then M.phase, M.goAt = "countdown", now + COUNT end
end
function M.tick(now) -- often
  if M.phase == "free" then return end
  if M.phase == "asking" then
    local open = false
    for n, p in pairs(M.people) do
      if p.waiting and not p.got and now > M.asked_at + HERE then
        say(T("%s does not have this game", M.name(n)))
        M.people[n] = nil
      elseif p.waiting then open = true end
    end
    if not open or now > M.until_ then lineup() end
  elseif M.phase == "asked" then
    if now > M.until_ then M.answer(false) end
  elseif M.phase == "joined" then
    if now > M.until_ then stop(T"The game did not start") end
  elseif M.phase == "placing" or M.phase == "ready" then
    if M.is_referee() and not M.gone and not M.goAt then
      local all = true
      for _, n in ipairs(M.playing_people()) do all = all and M.people[n].ready end
      if all or now > M.until_ and M.phase == "ready" then post(0, "go") go(now) end
    elseif now > M.until_ + LOST then
      stop(T"The game did not start")
    end
  elseif M.phase == "countdown" then
    if now >= M.goAt then M.phase = "playing" end
  elseif M.phase == "playing" then
    local long = M.limit()
    if long and now >= M.goAt + long then
      if M.is_referee() then M.finish() elseif now > M.goAt + long + 10000 then ended(best()) end
    elseif #M.playing_people() < 2 then
      if M.is_referee() then M.finish() else ended(best()) end
    elseif M.is_referee() and (def.teams or 0) > 0 then
      for t = 1, def.teams do if #M.playing_people(t) == 0 then say(T"One team has left") return M.finish() end end
    end
    if M.tell_again and now > M.tell_again and M.is_referee() then M.tell_again = nil post_state(0) M.post_roster() end
  end
  flush()
end

-- the result, the best first: { who = a player or a team, points =, out = }; the same in every game
function M.standing()
  local l = {}
  if (def.teams or 0) > 0 then for t = 1, def.teams do l[t] = { who = t, points = M.points(t) } end
  else for n, p in pairs(M.people) do l[#l + 1] = { who = n, points = M.points(n), out = p.out } end end
  table.sort(l, function(a, b) if a.points ~= b.points then return a.points > b.points end return a.who < b.who end)
  return l
end

-- ---- what the others say ----
function M.elsewhere() return false end -- mode.lua: why this player cannot be asked
local said = -60000 -- when this player read about another version
local wanted = -60000 -- when this player asked for a round that goes on
CALLS.on("call", function(from, id, protocol, sum, round, kind, x, y, z, ...)
  if id ~= mod.mode.id or not int(round, 1, 2000000000) or not int(kind, 0, 1) or not calm.take(from) then return end
  local function got(what) CALLS.sendTo(from, "got", id, round, what) end
  if protocol ~= PROTOCOL or sum ~= mod.mode.sum then
    if kind == 0 then
      got(OLD)
      if game.ms() - said > 10000 then
        said = game.ms()
        say(T("%s starts %s, but has another version of it. You both need the same one.", M.name(from), title()))
      end
    end
    return
  end
  local l = { ... }
  if #l ~= #def.options then return end
  for i, o in ipairs(def.options) do if not int(l[i], 1, #o.choices) then return end end
  if not fits({ -3500.0, 3500.0 }, x) or not fits({ -3500.0, 3500.0 }, y) or not fits({ -1500.0, 1500.0 }, z) then return end
  local rests = calm.rests(from) and (kind == 0 or game.ms() - wanted > 10000)
  if kind == 0 and M.phase == "asking" and from < me() and not rests then M.cancel() end -- both asked at once: the lower number's game is the one
  if rests or M.phase ~= "free" and (M.phase ~= "over" or kind == 1) or M.elsewhere() or not multiplayer.begin() then
    if kind == 0 then got(BUSY) end
    return
  end
  reset()
  M.options, M.x, M.y, M.z = l, x, y, z
  M.phase, M.owner, M.ref, M.id, M.late, M.until_ = "asked", from, from, round, kind == 1, game.ms() + ASK
  M.chosen()
  if kind == 0 then got(HAS) end
end)
CALLS.on("got", function(from, id, round, what)
  local p = M.people[from]
  if id ~= mod.mode.id or M.phase ~= "asking" or round ~= M.id or not p or not p.waiting then return end
  p.got = true
  if what == HAS then return end
  M.people[from] = nil
  say(T(what == OLD and K"%s has another version of this game" or K"%s is busy", M.name(from)))
end)
CALLS.on("ask", function(from, id) -- somebody would like to join a game that goes on
  if id == mod.mode.id and M.phase == "playing" and M.is_referee() and not (M.people[from] and not M.people[from].out) and calm.take(from) then M.invite_late(from) end
end)
function M.ask() wanted = game.ms() CALLS.send("ask", mod.mode.id) end
function M.invite_late(n)
  local left = M.clock(game.ms())
  if M.phase == "playing" and M.is_referee() and #M.playing_people() < mod.mode.max and (not left or left > 45000) then call(n, 1) end
end

local function on(name, fn) -- only what belongs to the round this game is in
  LINE.on(name, function(from, id, ...) if M.phase ~= "free" and id == M.id and from ~= me() then fn(from, ...) end end)
end
local function from_referee(name, fn) on(name, function(from, ...) if from == M.ref then fn(...) end end) end
on("answer", function(from, yes)
  local p = M.phase == "asking" and M.people[from]
  if not p or not p.waiting then return end
  p.got = true
  if yes == 1 then p.waiting = nil else M.people[from] = nil say(T("%s does not join", M.name(from))) end
end)
on("enter", function(from)
  if M.phase ~= "playing" or not M.is_referee() or M.people[from] and not M.people[from].out or #M.playing_people() >= mod.mode.max or not multiplayer.player(from) or not calm.take(from) then return end
  add(from, smaller_team())
  if (def.teams or 0) == 0 then M.set{ ["points" .. from] = 0 } end
  say(T("%s joins", M.name(from)))
  post_state(from)
  M.post_roster()
end)
from_referee("state", function(...)
  local l, values = table.pack(...), {}
  if l.n % 2 ~= 0 then return end
  for i = 1, l.n, 2 do
    local spec = math.type(l[i]) == "integer" and specs[l[i]]
    if not spec or not fits({ spec.low, spec.high }, l[i + 1]) then return end
    values[spec.name] = l[i + 1]
  end
  take(values)
end)
from_referee("roster", function(ms, ...)
  if not int(ms, -1, 86400000) then return end
  local now, seen = game.ms(), {}
  for _, v in ipairs{ ... } do
    if not int(v, 1, 1000) then return end
    local n, team = v % 16, v // 16
    if n < 1 or n > M.MOST or seen[n] or team > (def.teams or 0) or team == 0 and (def.teams or 0) > 0 then return end
    seen[n] = team
  end
  local begun = M.phase ~= "asked" and M.phase ~= "joined"
  if not seen[me()] or M.phase == "asked" then
    if not begun and not (M.phase == "asked" and M.late) then stop(T"The game began without you") end
    return
  end
  for n, team in pairs(seen) do
    local p = M.people[n]
    if not p or p.out or p.waiting then
      add(n, team)
      if begun and n ~= me() then say(T("%s joins", M.name(n))) end
    else p.team = team end
  end
  if begun then return end
  calm.forget(M.owner)
  M.phase, M.until_ = "placing", now + START
  if ms >= 0 then M.goAt = now - ms end
end)
on("ready", function(from) if M.is_referee() and M.people[from] then M.people[from].ready = true end end)
from_referee("go", function() if (M.phase == "placing" or M.phase == "ready") and not M.goAt and not M.gone then go(game.ms()) end end)
from_referee("stop", function() if M.phase ~= "over" and M.phase ~= "playing" then stop(T("%s has called the game off", M.name(M.ref))) end end)
from_referee("over", function(winner) if M.phase ~= "over" and int(winner, 0, (def.teams or 0) > 0 and def.teams or M.MOST) then
  if M.phase == "playing" then ended(winner) else stop(T"The game is over") end
end end)
on("out", function(from)
  if from == M.ref and M.phase ~= "playing" and M.phase ~= "over" then return stop(T"Whoever started the game has left") end
  gone(from, K"%s leaves the game")
end)
on("died", function(from, by)
  local p = M.people[from]
  if not p or p.out or M.phase ~= "playing" or game.ms() < p.fell + AGAIN or not int(by, 0, M.MOST) or by == from or by ~= 0 and not M.people[by] then return end
  fell(from, by)
end)
on("safe", function(from, yes) if M.people[from] then M.people[from].safe = yes == 1 and game.ms() + M.SAFE or 0 end end) -- only what is seen: their own game says what a hit costs

function M.left(n) -- has left the multiplayer game
  if M.phase == "free" then return calm.forget(n) end
  if n == M.ref and M.phase ~= "playing" and M.phase ~= "over" then
    if M.phase == "asked" and M.late then reset() else stop(T"Whoever started the game has left") end
    return calm.forget(n) -- somebody else may sit there next
  end
  calm.forget(n)
  gone(n, K"%s leaves the game")
end
function M.disconnected()
  if M.phase == "playing" then say(T"The connection ended: the game is over") ended(best())
  elseif M.phase ~= "free" and M.phase ~= "over" then stop(T"The connection ended: no game") end
  calm.forget()
end

return M
