-- What the rules of a match (race.lua, fight.lua) need around them in a game without mod scripts: the line to the others, a clock, texts, the
-- vehicles. core/net/match.cpp runs this file and gives the functions that begin with "_"; San Andreas has its mods' API in their place.
-- Everything match.cpp calls is in the table this file returns.
local loaded = {}
function require(name)
  name = name:match("^lib/(.*)") or name
  if loaded[name] == nil then loaded[name] = assert(load(assert(_file(name), name), "@" .. name .. ".lua", "t"))() end
  return loaded[name]
end

-- ---- the line: a message is its channel's number, its own number in that list, and up to 15 values. Never change the order ----
local CHANNELS = {
  ["multiplayer-race 1"] = { 1, "hi", "invite", "points", "car", "lineup", "ready", "go", "stop", "answer", "passed", "out" },
  ["multiplayer-fight 1"] = { 2, "hi", "invite", "answer", "lineup", "ready", "go", "stop", "died", "out", "enter", "safe", "score", "running" },
}
local take = { {}, {} }
multiplayer = {}
function multiplayer.id() return _own() end
function multiplayer.active() return _own() ~= nil end
function multiplayer.player(n) local name = _name(n) return name and { id = n, me = n == _own(), name = name } end
function multiplayer.players()
  local l = {}
  for n = 1, 8 do l[#l + 1] = multiplayer.player(n) end
  return l
end
function multiplayer.channel(name)
  local names, number = CHANNELS[name], {}
  for i = 2, #names do number[names[i]] = i - 1 end
  return {
    send = function(what, ...) return _send(names[1], 0, number[what], ...) end,
    sendTo = function(to, what, ...) return _send(names[1], to, number[what], ...) end,
    on = function(what, fn) take[names[1]][assert(number[what], what)] = fn end,
  }
end
hud = { toast = _say }
game = { ms = _ms }
log = _log

-- ---- texts, settings, vehicles ----
loaded.words = { key = function(s) return s end, text = function(s, ...) s = _tr(s) return select("#", ...) > 0 and s:format(...) or s end }
local chosen
settings = { get = function() return chosen end }
local names, first, fixed = {}, nil, {}
loaded.cars = {
  name = function(model) return names[model] end,
  of_track = function(code) return fixed[code] end,
  first = function(code, model) return fixed[code] or names[model] and model or first end,
}

local track, race, fight = require("track"), require("race"), require("fight")
local M = {}
local function in_race() return race.phase ~= "free" and (race.phase ~= "finished" or race.bound()) end
local function in_fight() return fight.phase ~= "free" and fight.phase ~= "over" end
race.elsewhere = function() return in_fight() or _busy() end
fight.elsewhere = function() return in_race() or _busy() end

-- ---- set up ----
function M.vehicle(model, name) names[model], first = name, first or model end
function M.fixed(code, model) fixed[code] = model end -- this course is always driven with that one
function M.choose(model) chosen = model if race.phase == "asking" then race.choose(model) end end
function M.spacing(side, row) track.side, track.row = side, row end
function M.goals(...) fight.GOALS = {} for i, n in ipairs{ ... } do fight.GOALS[i] = { "First to %d rounds", n } end end
function M.arms(...) fight.ARMS = { ... } end

-- ---- what this player does ----
function M.race(code, laps, x, y, z, h, ...) -- nil, or why not
  if in_fight() or in_race() or _busy() then return _tr("not now") end
  local t, v = { code = code, laps = laps, start = { x = x, y = y, z = z, h = h % 360 }, points = {} }, { ... }
  for i = 1, #v, 3 do t.points[#t.points + 1] = { x = v[i], y = v[i + 1], z = v[i + 2] } end
  local why = track.wrong(t)
  if why then return _tr(why) end
  if fight.phase == "over" then fight.leave() end
  race.propose(t)
end
function M.fight(goal, arms, x, y, z)
  if in_fight() or in_race() or _busy() then return _tr("not now") end
  if race.phase == "finished" then race.leave() end
  fight.propose(goal, arms, 0, x, y, z)
end
local function current() return race.phase ~= "free" and race or fight.phase ~= "free" and fight or nil end
function M.answer(yes) local m = current() if m then m.answer(yes) end end
function M.start_now() local m = current() if m then m.start_now() end end
function M.give_up() local m = current() if m then m.give_up() end end
function M.leave() local m = current() if m then m.leave() end end
function M.in_place() local m = current() if m then m.in_place() end end
function M.passed() return race.phase == "racing" and race.passed() end
function M.down(by) fight.down(by) end

-- ---- what happens ----
function M.tick() local now = game.ms() race.tick(now) fight.tick(now) end
function M.receive(channel, what, from, ...) local fn = take[channel] and take[channel][what] if fn then fn(from, ...) end end
function M.connected(own) race.connected(own) M.hello() end
function M.hello() race.hello() fight.hello() end
function M.left(n) race.left(n) fight.left(n) end
function M.disconnected(own) race.disconnected(own) fight.disconnected() end

-- ---- how it stands: plain values for match.cpp's View ----
local function at(n) return _at(n) end
local function person(e, m)
  local p = e.p
  return { id = e.id, name = m.name(e.id), slot = p.slot or 0, passed = p.passed or 0, time = p.time or -1, ready = p.ready or false,
    waiting = p.waiting or false, out = p.out and (race.OUT[p.out] and _tr(race.OUT[p.out]) or _tr("left")) or "", kills = p.kills or 0, deaths = p.deaths or 0 }
end
function M.look()
  local m, now = current(), game.ms()
  if not m then return nil end
  local me = m.me or _own() or 1
  local v = { race = m == race, phase = m.phase, owner = m.owner, mine = m.owner == me, id = m.id, left = m.time_left(now), go_at = m.goAt or -1, over = m.over ~= nil, me = me, now = now, people = {} }
  if m == race then
    local t, own, all = race.track, race.people[me], 0
    for _ in pairs(race.people) do all = all + 1 end
    v.code, v.laps, v.length, v.vehicle, v.total, v.bound, v.last_call = t.code, t.laps, t.length, race.car or 0, track.total(t), race.bound(), race.last_call(now) or -1
    v.x, v.y, v.z, v.h = track.grid(t, own and own.slot or 1, all)
    v.next = own and track.point(t, own.passed + 1) or nil
    v.behind = own and track.point(t, own.passed) or nil
    v.after = own and track.point(t, own.passed + 2) or nil
    for i, e in ipairs(race.standing(at)) do v.people[i] = person(e, race) end
  else
    v.goal, v.rounds, v.arms, v.x, v.y, v.z, v.h, v.draw = fight.goal, fight.limit(), fight.arms, fight.x, fight.y, fight.z, 0, fight.draw()
    for i, e in ipairs(fight.standing()) do v.people[i] = person(e, fight) end
  end
  return v
end
return M
