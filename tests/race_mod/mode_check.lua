-- Any multiplayer mode in made-up games (tools/mode_check.py). The games, the world and the line between them: world.lua. What is checked here is true
-- for every mode; the mode's own tests.lua runs at the end and checks its rules.
assert(load(readText(ROOT .. "/tests/race_mod/world.lua"), "@world.lua"))()
math.randomseed(20261217) -- the same games each time
local lines = {}
for s in (ARGUMENT .. "\n"):gmatch("(.-)\n") do lines[#lines + 1] = s end
FOLDER = lines[1]
MOD = FOLDER .. "/scripts/"
local function crc32(s) -- as the game: the mode's number is made of its folder's name
  local c = 0xFFFFFFFF
  for i = 1, #s do c = c ~ s:byte(i) for _ = 1, 8 do c = c & 1 == 1 and 0xEDB88320 ~ (c >> 1) or c >> 1 end end
  return string.unpack("<i4", string.pack("<I4", c ~ 0xFFFFFFFF))
end
MODE = { name = lines[2], id = crc32(lines[2]:lower()), sum = math.tointeger(tonumber(lines[3])), min = math.tointeger(tonumber(lines[4])), max = math.tointeger(tonumber(lines[5])) }

-- ---- for a tests.lua too ----
local NAMES = { "Ann", "Bob", "Cem", "Dee", "Eva", "Finn", "Gül", "Hugo" }
function group(n) -- n connected players, 8 m apart, each with money, weapons and a place that they must get back
  fresh()
  local l = {}
  for i = 1, n do l[i] = new_game(NAMES[i], true, i * 8, 0) l[i].home = { l[i].x, l[i].y } end
  connect(table.unpack(l))
  return l
end
function menu(g) g.env._dispatch("mode_menu") run(0.3) end -- Settings > Multiplayer > this mode
function phase(...) local l = {} for i, g in ipairs{ ... } do l[i] = g.race.phase end return table.concat(l, " ") end
function all(l, what) for _, g in ipairs(l) do if g.race.phase ~= what then return false end end return true end
function ask(l) menu(l[1]) press(l[1], "Enter") run(0.5) end -- "Ask the others" is the first row
function begin(l) -- everybody joins, until it runs
  ask(l)
  for i = 2, #l do press(l[i], "Y") end
  return until_(function() return all(l, "playing") end, 30)
end
function put(g, x, y, z) g.x, g.y, g.z = x, y, z or g.z if g.car then local c = g.cars[g.car] c.x, c.y = x, y end end
function slot(g) for i = 1, 8 do if line[i] == g then return i end end end
function shot(g, by) if g.fight and not g.beaten and clock >= (g.safe or 0) then g.beaten = by and slot(by) or 0 return true end return false end -- by a player or by nobody
function referee(l) for _, g in ipairs(l) do if g.race.is_referee() then return g end end end
function state(g) -- all of it, as a text
  local s, l = g.race.state, {}
  for k, v in pairs(s) do l[#l + 1] = k .. "=" .. (math.type(v) == "float" and string.format("%.1f", v) or tostring(v)) end
  table.sort(l)
  return table.concat(l, " ")
end
function same_state(l) run(0.5) for i = 2, #l do if state(l[i]) ~= state(l[1]) then return false, state(l[1]) .. "\n     " .. state(l[i]) end end return true end
function as_before(g) -- everything given back
  if g.arms[1] == nil or g.arms[1][1] ~= 22 or g.arms[1][2] ~= 17 or #g.arms ~= 2 then return false, "the weapons" end
  if g.money ~= 500 then return false, "the money" end
  if not g.control then return false, "the control" end
  if math.abs(g.x - g.home[1]) > 5 or math.abs(g.y - g.home[2]) > 5 then return false, "the place" end
  if g.fight or g.beaten then return false, "health and armour (still in the fight)" end
  if g.empty then return false, "the traffic" end
  if next(g.blips) then return false, "the dots on the map" end
  if next(g.rings) then return false, "the checkpoints" end
  if g.colours and next(g.colours) then return false, "the colours of the names" end
  if g.game_of then return false, "the place for another game" end
  return true
end
local function given_back(l, when)
  run(12)
  for _, g in ipairs(l) do local ok, what = as_before(g) if not ok then check(false, when .. ": " .. g.name .. " has not got back " .. what) return end end
  check(true, when .. ": everybody has everything back")
end
local function quiet(l, when) -- no fault that the library had to catch
  for _, g in ipairs(l) do for _, s in ipairs(g.logs) do if s:find("^%w+: ") and not s:find("^no car") then check(false, when .. ": " .. g.name .. ": " .. s) return end end end
end
local walk = 1 -- chance that is the same each time
local function chance(n) walk = (walk * 1103515245 + 12345) & 0x7FFFFFFF return (walk >> 8) % n + 1 end
function wander(l, seconds, each) -- everybody runs about near the middle, to places of the game too; each(): every picture
  local to = {}
  for _ = 1, seconds * 1000 // 33 do
    for i, g in ipairs(l) do
      local t = to[i]
      if not t or math.abs(t[1] - g.x) + math.abs(t[2] - g.y) < 2 then
        local s, at = g.race.state, {}
        for k, v in pairs(s) do local y = k:find("x", 1, true) and s[(k:gsub("x", "y"))] if math.type(v) == "float" and y and (v ~= 0 or y ~= 0) then at[#at + 1] = { v, y } end end
        table.sort(at, function(a, b) return a[1] * 7 + a[2] < b[1] * 7 + b[2] end)
        t = #at > 0 and chance(2) == 1 and at[chance(#at)] or { chance(120) - 60, chance(120) - 60 }
        to[i] = t
      end
      local dx, dy = t[1] - g.x, t[2] - g.y
      local far = math.sqrt(dx * dx + dy * dy)
      if g.race.phase == "playing" and g.control and not g.beaten and far > 0 then local go = math.min(far, 0.25) put(g, g.x + dx / far * go, g.y + dy / far * go) end
    end
    if each then each() end
    step()
  end
end

-- ---- asleep ----
do
  local l = group(3)
  local sent = l[1].sent + l[2].sent + l[3].sent
  local from = milliseconds()
  run(30)
  local cost = (milliseconds() - from) / (30000 / 33) / 3 * 1000
  check(l[1].sent + l[2].sent + l[3].sent == sent, "nobody plays it: nothing is sent")
  check(cost < 200, string.format("and it costs next to nothing (%.0f millionths of a second for each picture, with this check's own part)", cost))
end

-- ---- the invitation ----
do
  local l = group(4)
  menu(l[1])
  check(sees(l[1], "Ask the others") and sees(l[1], "Join a game that goes on"), "its menu opens")
  press(l[1], "Enter") run(0.5)
  check(phase(table.unpack(l)) == "asking asked asked asked", "the others are asked: " .. phase(table.unpack(l)))
  check(sees(l[2], "invites you to") and sees(l[2], "You get everything back afterwards"), "they read what it is")
  for i = 2, 4 do press(l[i], "N") end
  run(0.5)
  check(phase(table.unpack(l)) == "free free free free" and told(l[1], "Nobody joins"), "nobody wants to: no game")
  given_back(l, "then")
  l[2].mode.sum = l[2].mode.sum + 1
  ask(l)
  check(l[2].race.phase == "free" and told(l[2], "another version") and told(l[1], "another version"), "another version of the mode: both read it in a sentence")
  for i = 2, 4 do press(l[i], "N") end run(1)
  l = group(3)
  l[3].env._mpNews = function() end -- this game does not know the mode: no answer comes
  ask(l) press(l[2], "Y") run(5)
  check(told(l[1], "does not have this game"), "a game without the mode: the others are told")
  if MODE.min <= 2 then check(until_(function() return l[1].race.phase == "playing" and l[2].race.phase == "playing" end, 20), "and play without it") end
  l = group(3)
  l[2].game_of = "multiplayer-race"
  ask(l)
  check(l[2].race.phase == "free" and told(l[1], "is busy"), "who is in a race is not asked, only one game at a time")
  if MODE.max >= 3 and MODE.min <= 2 then
    l = group(3)
    menu(l[1]) menu(l[3])
    press(l[1], "Enter") press(l[3], "Enter") run(1) -- a moment later: the invitation is there when the row is picked
    check(phase(table.unpack(l)) == "asking asked asked", "asked while the menu was open: the invitation stays")
    l = group(3)
    menu(l[1]) menu(l[3])
    for _, k in ipairs{ true, false } do for _, i in ipairs{ 1, 3 } do l[i].keys.Enter = k or nil l[i].env._dispatch(k and "key" or "key_up", "Enter") end run(0.1) end
    run(1)
    check(phase(table.unpack(l)) == "asking asked asked", "two ask in one moment: one of them is the game (" .. phase(table.unpack(l)) .. ")")
  end
end

-- ---- a whole game ----
local many = math.min(MODE.max, math.max(MODE.min, 4))
do
  local l = group(many)
  l[2].device = "pad"
  if l[3] then l[3].device = "touch" end
  ask(l)
  press(l[2], "Y") -- (with a controller the keys work too)
  if l[3] then check(l[3].buttons["mode asked yes"], "a finger gets buttons") tap(l[3], "mode asked yes") end
  for i = 4, many do press(l[i], "Y") end
  check(until_(function() return all(l, "playing") end, 30), many .. " players, and it begins")
  check(same_state(l), "everybody sees the same at the start")
  local teams = {}
  for _, p in pairs(l[1].race.people) do teams[p.team] = (teams[p.team] or 0) + 1 end
  if not teams[0] then
    local low, high = 9, 0
    for _, n in pairs(teams) do low, high = math.min(low, n), math.max(high, n) end
    check(high - low <= 1, "the teams are even")
    check(l[2].colours and next(l[2].colours), "names and dots have the colours of the teams")
  end
  local sent, at = {}, clock
  for i, g in ipairs(l) do sent[i] = g.sent end
  local low, slow, cost = 0, 0, 0
  local from = milliseconds()
  wander(l, 40, function()
    for _, g in ipairs(l) do low = math.max(low, g.low or 0) end
    local now = milliseconds() cost, slow, from = cost + now - from, math.max(slow, now - from), now
  end)
  cost = cost / (40000 // 33) / many
  check(cost < 1.0, string.format("a picture costs %.2f ms on average, with this check's own part (1 at most)", cost))
  check(low <= 448, "nothing is drawn below the screen")
  for i, g in ipairs(l) do local per = (g.sent - sent[i]) / ((clock - at) / 1000) if per > 10 then check(false, string.format("%s sends %.0f messages a second, 10 at most", g.name, per)) end end
  quiet(l, "running about")
  if all(l, "playing") then
    local ok, why = same_state(l)
    check(ok, "everybody still sees the same" .. (why and ": " .. why or ""))
    run(2.5)
    shot(l[2])
    check(until_(function() return l[2].beaten == nil end, 10) and l[2].race.phase == "playing", "who falls stands up again")
    run(1)
    press(l[1], "R")
    check(sees(l[1], "Leave the game") and sees(l[1], "End the game for everybody"), "the menu in the game")
    press(l[1], "Escape") run(0.5)
  end
  -- what others may send: anything. Nothing of it may stop the script, and nothing out of its range may arrive
  local stranger = l[2]
  local names = { "state", "roster", "died", "safe", "over", "stop", "go", "ready", "enter", "answer", "out" }
  local before = state(l[1])
  for k = 1, 600 do
    local v = {}
    for i = 1, chance(16) do
      local c = chance(7)
      v[i] = c == 1 and 0 / 0 or c == 2 and math.huge or c == 3 and -chance(2000000000) or c == 4 and chance(2000000000) or c == 5 and chance(20) + 0.5 or chance(12)
    end
    local id = chance(3) == 1 and l[1].race.id or v[1]
    local name = names[chance(#names)]
    if name ~= "out" or id ~= l[1].race.id then l[1].env._mpNews("mode " .. MODE.name .. ":" .. name, chance(8), id, table.unpack(v, 2)) end
    l[1].env._mpNews("modes:" .. ({ "call", "got", "ask" })[chance(3)], chance(8), chance(2) == 1 and MODE.id or v[1], table.unpack(v, 2))
    if k % 10 == 0 then step() end
  end
  local kept = true
  for k, v in pairs(l[1].race.state) do kept = kept and v == v and math.abs(v) < 1e9 end
  check(kept and (l[1].race.phase == "playing" or l[1].race.phase == "over"), "600 senseless messages: the game goes on")
  quiet(l, "senseless messages")
  -- the time is over, or somebody has won
  for _, g in ipairs(l) do g.race.cancel() end
  check(until_(function() return all(l, "over") end, 5), "it ends: " .. phase(table.unpack(l)))
  check(l[1].race.winner == l[2].race.winner, "the same winner for everybody")
  run(0.1)
  check(sees(l[2], "won") or sees(l[2], "A draw"), "the results are shown")
  given_back(l, "after the results")
  run(25)
  check(all(l, "free"), "the table goes away by itself")
  quiet(l, "the end")
end

-- ---- people come and go ----
do
  local l = group(many)
  if begin(l) then
    wander(l, 5)
    if many > 2 then
      local gone = l[many]
      drop(gone) run(1)
      check(gone.race.phase == "over" and told(l[1], "leaves the game"), "a player loses the connection: results there, the others read it")
      given_back({ gone }, "a player without a connection")
      table.remove(l)
    end
    if many > 2 and MODE.min <= #l and all(l, "playing") then
      local before = state(l[2])
      local maker = l[1]
      press(maker, "R") press(maker, "Down") press(maker, "Enter") run(0.6) -- Leave the game
      check(maker.race.phase == "free", "the one who started it leaves")
      table.remove(l, 1)
      local teams = {}
      for _, g in ipairs(l) do teams[g.race.people[slot(g)].team] = true end
      local one_team = #l > 1 and teams[0] == nil and (next(teams, next(teams))) == nil
      if one_team then check(all(l, "over"), "only one team is left: it is over")
      elseif #l > 1 then
        check(all(l, "playing") and referee(l) == l[1], "the game goes on with another referee")
        check(same_state(l), "with the state as it was")
        wander(l, 5)
        check(same_state(l), "and the new referee leads it")
      end
      given_back({ maker }, "who has left")
      if all(l, "playing") and #l < MODE.max then
        maker.env.require("lib/round").ask() run(1)
        menu(maker) press(maker, "Escape") run(0.3)
        check(maker.race.phase == "asked" and maker.race.late, "a game that goes on can be joined (" .. phase(maker) .. ")")
        press(maker, "Y")
        check(until_(function() return maker.race.phase == "playing" end, 20), "and it is played")
        run(1)
        l[#l + 1] = maker
        check(same_state(l), "with everything the others know")
      end
    end
    quiet(l, "coming and going")
    for _, g in ipairs(l) do if g.line then drop(g) end end
    run(1)
    given_back(l, "the connection ends")
  else check(false, "it begins: " .. phase(table.unpack(l))) end
end
do -- the one who asks loses the connection before it begins
  local l = group(math.max(3, MODE.min))
  if #l <= MODE.max then
    ask(l) for i = 2, #l do press(l[i], "Y") end
    drop(l[1]) run(3)
    for _, g in ipairs(l) do check(g.race.phase == "free", "the one who asked is gone: no game for " .. g.name) end
    given_back(l, "then")
  end
end
do -- as many as it takes, up to the end of the time
  local l = group(MODE.max)
  check(begin(l), "with " .. MODE.max .. " players")
  local near
  for i = 2, #l do for k = 1, i - 1 do if l[i].race.people[1].team == 0 then near = math.min(near or 1000, math.abs(l[i].x - l[k].x) + math.abs(l[i].y - l[k].y)) end end end
  if near then check(near > 2, "nobody starts inside somebody else") end
  local long = l[1].race.limit()
  wander(l, 20)
  if long then
    check(until_(function() return all(l, "over") end, long // 1000 + 5), "the time is over")
    check(same_state(l), "the same points for everybody")
  end
  quiet(l, "the whole time")
end

-- ---- somebody with a changed game: too many messages of the right form, from another player and from the referee ----
do
  local l = group(math.max(3, MODE.min))
  local g, bad, choices = l[2], 3, nil
  local real = l[1].env.game._mpSend
  l[1].env.game._mpSend = function(to, id, ...) if id == "modes:call" then choices = table.pack(select(9, ...)) end return real(to, id, ...) end
  ask(l) l[1].race.cancel() run(0.5)
  local function call(round, kind) g.env._mpNews("modes:call", bad, MODE.id, 1, MODE.sum, round, kind, 0.0, 0.0, 10.0, table.unpack(choices, 1, choices.n)) end
  local sent, asked, was = g.sent, 0, "free"
  for k = 1, 60 * 30 do -- a minute: ten invitations in each picture, each taken back
    for i = 1, 10 do
      call(k * 10 + i, i % 2)
      if g.race.phase == "asked" and was ~= "asked" then asked = asked + 1 end
      was = g.race.phase
    end
    step()
    if g.race.phase == "asked" and was ~= "asked" then asked = asked + 1 end
    g.env._mpNews("mode " .. MODE.name .. ":stop", bad, g.race.id or 0)
    g.env._mpNews("modes:ask", bad, MODE.id)
    step()
    was = g.race.phase
  end
  check(g.sent - sent <= 40, string.format("18000 invitations in two minutes: %d answers", g.sent - sent))
  local lines, seen = g.env.require("lib/calm")(function() return clock end), {}
  for _ = 1, 12000 do -- two minutes
    clock = clock + 10
    local n = lines.line(bad)
    if n then seen[#seen + 1] = n end
  end
  check(#seen == 2 and seen[1] == 0 and seen[2] == 5999, "the log: one line a minute about one player, with a count")
  check(asked >= 1 and asked <= 6, string.format("invited and called off again and again: asked %d times", asked))
  run(3)
  ask(l)
  check(g.race.phase == "asked", "another player is heard as before")
  press(g, "N") run(1)
  quiet(l, "invitations without end")
end
do -- the referee is the one with the changed game
  local l = group(math.max(3, MODE.min))
  if begin(l) then
    local g, own_words = l[2], "mode " .. MODE.name .. ":"
    local teams = g.race.people[1].team > 0
    if teams then
      g.env._mpNews(own_words .. "over", 1, g.race.id, 8) run(0.5)
      check(g.race.phase == "playing", "a team that is not there has not won")
    end
    g.env._mpNews(own_words .. "over", 1, g.race.id, -1) run(0.2)
    check(g.race.phase == "playing", "nor has nobody")
    for k = 1, 1500 do
      local v = {}
      for i = 1, 2 * chance(7) do v[i] = i % 2 == 1 and chance(24) or chance(3) == 1 and chance(10) - 1 or chance(3) == 1 and chance(3000) - 1500.5 or chance(300) end
      g.env._mpNews(own_words .. "state", 1, g.race.id, table.unpack(v))
      if chance(5) == 1 then local r = {} for i = 1, chance(8) do r[i] = chance(9) + 16 * (chance(4) - 1) end g.env._mpNews(own_words .. "roster", 1, g.race.id, chance(5000), table.unpack(r)) end
      if chance(40) == 1 then g.env._mpNews(own_words .. ({ "died", "safe", "out", "go", "ready", "enter" })[chance(6)], chance(8), g.race.id, chance(9) - 1) end
      if k % 5 == 0 then step() end
    end
    run(1)
    quiet({ g }, "a referee who says anything")
    g.env._mpNews(own_words .. "over", 1, g.race.id, teams and 2 or 1) run(1)
    check(g.race.phase == "over" or g.race.phase == "free", "and it can be ended (" .. phase(g) .. ")")
    run(15)
    local ok, what = as_before(g)
    check(ok, "with everything given back" .. (ok and "" or ": not " .. what))
  else check(false, "it begins: " .. phase(table.unpack(l))) end
end

-- ---- as a part of the program: it ends itself when nobody needs it ----
do
  built_in = true
  local l = group(2)
  run(10)
  check(l[1].closed and l[2].closed, "a built-in mode that nobody plays puts itself away")
  built_in = false
end

-- ---- the languages: from the invitation to the results ----
for _, code in ipairs{ "de", "es", "fr", "pt-BR", "tr" } do
  local l = group(math.max(2, MODE.min))
  for _, g in ipairs(l) do g.language = code end
  if begin(l) then
    wander(l, 3)
    for _, g in ipairs(l) do g.race.cancel() end
    run(0.5)
    if sees(l[1], "won") or sees(l[1], "A draw") then check(false, code .. ": English results") end
    quiet(l, code)
  else check(false, code .. ": it begins") end
end
check(true, "played in all languages")

local own = readText(FOLDER .. "/tests.lua")
if own then
  print("-- its own tests.lua")
  assert(load(own, "@tests.lua"))()
end

print(failed .. " failed")
return failed > 0 and 1 or 0
