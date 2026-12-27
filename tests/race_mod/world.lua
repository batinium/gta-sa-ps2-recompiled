-- Made-up games for the scripts of multiplayer: race_check.lua (the races and fights) and mode_check.lua (any mode of modes/). Every game has its own
-- Lua globals with the real prelude of the API; below that, a small world: a person, cars, checkpoints, a clock of 30 pictures a second, a line to
-- the others. What is here is global for the check that loads it.
failed = 0
function check(ok, what)
  print((ok and "ok   " or "FAIL ") .. what)
  if not ok then failed = failed + 1 end
end
PRELUDE = readText(ROOT .. "/src/game/sa_lua_prelude.inc"):match('R"LUA%((.*)%)LUA"')
MOD = ROOT .. "/examples/mods/multiplayer-race/scripts/" -- whose scripts run
MODE = nil -- it is a mode: { name = its folder, id =, sum =, min =, max = }; one game can have another one (new_game(...).mode)

clock, games, line = 0, {}, {}
LATE = 3 -- pictures a message needs

built_in = false -- as the part of the game (sa_lua_builtin.h), not as a mod
function new_game(name, with_mod, x, y)
  local g = { name = name, x = x or 0, y = y or 0, z = 10, h = 0, health = 100, area = 0, cars = {}, rings = {}, blips = {}, files = {}, keys = {}, pads = {}, toasts = {}, texts = {},
    control = true, threads = {}, speed = 0, sent = 0, next_ = 1, players_seen = {}, mod = with_mod ~= false }
  local env = setmetatable({}, { __index = function(_, k) return ({ string = string, table = table, math = math, utf8 = utf8, pairs = pairs, ipairs = ipairs, type = type, tostring = tostring,
    tonumber = tonumber, assert = assert, error = error, pcall = pcall, xpcall = xpcall, select = select, next = next, setmetatable = setmetatable, coroutine = coroutine })[k] end })
  g.env = env
  local N = {}
  local function car() return g.cars[g.car] end
  function N.GET_PLAYER_CHAR() return 1 end
  function N.STORE_WANTED_LEVEL() return g.stars or 0 end
  function N.CLEAR_WANTED_LEVEL() g.stars = 0 return true end
  function N.IS_PLAYER_PLAYING() return g.health > 0 end
  function N.GET_CHAR_COORDINATES() return g.x, g.y, g.z end
  function N.SET_CHAR_COORDINATES(_, a, b, c) g.x, g.y, g.z = a, b, c return true end
  function N.GET_CHAR_HEALTH() return g.health end
  function N.GET_CHAR_HEADING() return g.h end
  function N.GET_AREA_VISIBLE() return g.area end
  function N.SET_PLAYER_CONTROL(_, on) g.control = on == 1 return true end
  function N.IS_CHAR_IN_ANY_CAR() return g.car ~= nil end
  function N.STORE_CAR_CHAR_IS_IN_NO_SAVE() return g.car end
  function N.WARP_CHAR_FROM_CAR_TO_COORD(_, a, b, c) g.car, g.x, g.y, g.z = nil, a, b, c return true end
  function N.HAS_MODEL_LOADED() return true end
  function N.CREATE_CAR(model, a, b, c) g.made = (g.made or 0) + 1 local id = 1000 * g.made g.cars[id] = { model = model, x = a, y = b, z = c, h = 0 } return id end
  function N.WARP_CHAR_INTO_CAR(_, id) g.car = id local c = g.cars[id] g.x, g.y, g.z = c.x, c.y, c.z return true end
  function N.SET_CAR_COORDINATES(id, a, b, c) local k = g.cars[id] k.x, k.y, k.z = a, b, c if id == g.car then g.x, g.y, g.z = a, b, c end return true end
  function N.GET_CAR_COORDINATES(id) local k = g.cars[id] return k.x, k.y, k.z end
  function N.SET_CAR_HEADING(id, a) g.cars[id].h = a return true end
  function N.GET_CAR_HEADING(id) return g.cars[id].h end
  function N.GET_CAR_MODEL(id) return g.cars[id] and g.cars[id].model end
  function N.STORE_CAR_CHAR_IS_IN() g.cars[g.car].keeps = true return g.car end
  function N.MARK_CAR_AS_NO_LONGER_NEEDED(id) g.cars[id].keeps = nil return true end
  function N.SET_CAR_VISIBLE(id, on) g.cars[id].hidden = on == 0 return true end
  function N.DELETE_CAR(id) assert(g.cars[id], "deletes a car that is not there") g.cars[id] = nil if g.car == id then g.car = nil end return true end
  function N.CHANGE_CAR_COLOUR(id, a) g.cars[id].colour = a return true end
  function N.FIX_CAR(id) g.cars[id].repaired = true return true end
  function N.GET_CURRENT_CAR_MOD(id, slot) return (g.cars[id].parts or {})[slot] or -1 end
  function N.GET_CURRENT_VEHICLE_PAINTJOB(id) return g.cars[id].job or -1 end
  function N.ADD_VEHICLE_MOD(id, part) local c = g.cars[id] c.parts = c.parts or {} c.parts[part % 10] = part return true end
  function N.GIVE_VEHICLE_PAINTJOB(id, job) g.cars[id].job = job return true end
  function N.IS_CAR_IN_AIR_PROPER() return false end
  function N.IS_AREA_OCCUPIED(x1, y1, _, x2, y2)
    for _, c in pairs(g.cars) do if type(c) == "table" and c.x > x1 and c.x < x2 and c.y > y1 and c.y < y2 and c.z < 100 then return true end end
    return false
  end
  function N.IS_CAR_DEAD(id) return g.cars[id].dead or false end
  function N.GET_CAR_HEALTH(id) return g.cars[id].health or 1000 end
  function N.GET_CAR_SPEED() return g.speed end
  function N.FREEZE_CAR_POSITION(id, on) g.cars[id].frozen = on == 1 return true end
  function N.GET_GROUND_Z_FOR_3D_COORD() return g.no_ground and 0.0 or 10.0 end
  function N.CREATE_CHECKPOINT(kind, a, b, c) g.next_ = g.next_ + 1 g.rings[g.next_] = { kind = kind, x = a, y = b, z = c } return g.next_ end
  function N.DELETE_CHECKPOINT(id) g.rings[id] = nil return true end
  function N.ADD_BLIP_FOR_COORD() g.next_ = g.next_ + 1 g.blips[g.next_] = true return g.next_ end
  function N.REMOVE_BLIP(id) g.blips[id] = nil return true end
  function N.IS_LINE_OF_SIGHT_CLEAR(x1, y1, _, x2, y2) g.looked = (g.looked or 0) + 1 return x2 > x1 end -- who stands east of somebody is seen by them
  function N.GET_SCORE() return g.money end
  function N.ADD_SCORE(_, n) g.money = g.money + n return true end
  function N.REMOVE_ALL_CHAR_WEAPONS() g.arms = {} return true end
  function N.GET_CHAR_WEAPON_IN_SLOT(_, slot) local w = g.arms[slot] if w then return w[1], w[2], 0 end return 0, 0, 0 end
  function N.GIVE_WEAPON_TO_CHAR(_, kind, ammo) g.arms[#g.arms + 1] = { kind, ammo } return true end
  function N.GET_CURRENT_CHAR_WEAPON() return g.arms[1] and g.arms[1][1] or 0 end
  g.money, g.arms = 500, { { 22, 17 }, { 1, 1 } }
  env.wait = function(ms) coroutine.yield(clock + math.max(1, ms or 0)) end
  env.thread = function(fn, ...) g.threads[#g.threads + 1] = { co = coroutine.create(fn), args = table.pack(...), at = 0 } end
  env._traceback = trace
  g.logs = {}
  env.log = function(...) g.said = table.concat({ ... }, " ") g.logs[#g.logs + 1] = g.said end
  env.load = function(s, n) return load(s, n, "t", env) end
  g.mode = MODE and { id = MODE.id, sum = MODE.sum, min = MODE.min, max = MODE.max }
  env.mod = { name = MODE and MODE.name or "a folder of any name", mode = g.mode, close = built_in and function() g.closed = true end or nil }
  env.map = { road = function(x, y) return x, y, 9.5, 0 end, marker = function() if g.marker then return g.marker[1], g.marker[2] end end,
    route = function(x1, y1, _, x2, y2) -- a street that goes east or west first, then north or south, a point every 20 m
      if g.no_road then return nil, "no road leads there" end
      local l = {}
      local function leg(ax, ay, bx, by)
        local n = math.max(1, math.ceil((math.abs(bx - ax) + math.abs(by - ay)) / 20))
        for i = #l == 0 and 0 or 1, n do l[#l + 1] = { x = ax + (bx - ax) * i / n, y = ay + (by - ay) * i / n, z = 9.5 } end
      end
      leg(x1, y1, x2, y1); leg(x2, y1, x2, y2)
      return l
    end }
  env.fs = { read = function(p) return g.files[p] end, write = function(p, s) g.files[p] = s return true end }
  local defaults = MODE and { menu = "R", yes = "Y", no = "N" } or { menu = "R", yes = "Y", no = "N", car = "Sultan", laps = 3, goal = 1, arms = 2, place = 0 }
  local function me() for i = 1, 8 do if g.line and line[i] == g then return i end end end
  env.game = { api = "0.9", language = function() return g.language or "en" end, _tr = function(s) return s end, ms = function() return clock end, frame = function() return clock // 33 end,
    native = function(cmd, ...) coroutine.yield(0) if N[cmd] then return N[cmd](...) end return true end, -- 0: again in this picture, after the others
    _toast = function(s) g.toasts[#g.toasts + 1] = s end, _say = function(kind, s) g.toasts[#g.toasts + 1] = s g.big = kind == 1 and s ~= "" and s or s ~= "" and g.big or nil end, _noteKey = function() end,
    _mission = function() return g.mission or false end, _padDevice = function() return g.device or "keyboard" end, _padLabel = function(b) return b == "chord" and "SELECT" or b:upper() end,
    _padChord = function(k) return g.pads.select and g.pads[k] or false end, _covered = function() return false end,
    _finger = function() if g.device == "touch" then return 62, 30 end return 0, 0 end, -- a phone
    _keydown = function(k) return g.keys[k] or false end, _padDown = function(k) return g.pads[k] or false end,
    _hud = function(kind, _, y, _, h, _, _, rgba, _, s) if kind == 1 then g.low = math.max(g.low or 0, y + h) end if kind == 2 then g.buttons[s] = true g.row_text = g.row_text or {} g.row_text[s] = g.texts[#g.texts] elseif kind == 5 then g.chosen = true elseif kind == 0 or kind == 6 then if g.chosen then g.selected, g.chosen = s, nil end g.texts[#g.texts + 1] = s end return true end,
    _map = function(_, _, _, _, _, _, _, points) g.map_points = #points return true end,
    _lock = function() end, _track = function() end, _vehColours = function() return 3, 9 end, _weather = function() return 0 end,
    _setGet = function(k) return defaults[k] end, _setSet = function(k, v) defaults[k] = tonumber(v) or v end, _setReg = function(k, _, _, default) if defaults[k] == nil then defaults[k] = tonumber(default) or default end return true end,
    _mpId = me,
    _mpPlayer = function(n) local o = g.line and line[n] if not o then return nil end
      return { id = n, me = o == g, host = n == 1, name = o.name, x = o.x, y = o.y, z = o.z, inVehicle = o.car ~= nil, health = o.beaten and 0 or 100, dead = o.beaten ~= nil, colour = 0xFFFFFF, seat = o.seat or 0 } end,
    _mpBegin = function() if g.game_of and g.game_of ~= env.mod.name then return nil, g.game_of end g.game_of = env.mod.name return true end, -- one at a time (sa_lua.cpp); a test sets another mod's name
    _mpDone = function() if g.game_of == env.mod.name then g.game_of = nil end end, _mpCurrent = function() return g.game_of end,
    _mpColour = function(n, c) g.colours = g.colours or {} g.colours[n] = c >= 0 and c or nil end, _mpKey = function(k) return defaults[k] end,
    _ownCar = function(...) if select("#", ...) > 0 then g.own_car = ... else return g.own_car end end,
    _sign = function(x, y, z, s) assert(type(x + y + z) == "number") g.signs[#g.signs + 1] = s return true end,
    _mpGhost = function(on) if on and not g.line then return nil, "not connected" end g.ghost = on return true end, -- the engine's part: sa_net_watch.cpp
    _mpStreets = function(on) if on and not g.line then return nil, "not connected" end g.empty = on return true end,
    _mpWatch = function(n) if n then assert(n ~= me() and line[n], "nobody to watch") end g.watched = n return true end,
    _mpWatching = function() return g.watched end, _mpGetOut = function() return g.keys.F or g.pads.triangle or false, "F" end,
    _mpProtected = function() return g.fight and math.max(0, (g.safe or 0) - clock) or 0 end, _mpFight = function(mask, safe) g.guarded = safe if not mask then g.fight, g.beaten = nil, nil return true end if not g.fight and not g.line then return nil, "not connected" end g.fight = mask return true end, -- sa_net_fight.cpp
    _mpFighting = function() return g.fight ~= nil end, _mpFallen = function() return g.beaten end, _mpRevive = function(safe) g.beaten, g.safe = nil, clock + safe end,
    _mpEventId = function(c, e) return c .. ":" .. e end,
    _mpSend = function(to, id, ...)
      if not g.line then return nil, "not connected" end
      local v = table.pack(...)
      assert(v.n <= 16, "more than 16 numbers")
      for i = 1, v.n do assert(type(v[i]) == "number", "a message carries numbers, no text") end
      for i = 1, v.n do if math.type(v[i]) == "float" then v[i] = string.unpack("<f", string.pack("<f", v[i])) end end
      g.sent = g.sent + 1
      for n = 1, 8 do if line[n] and line[n] ~= g and (to == 0 or to == n) then table.insert(line[n].inbox, { clock + LATE * 33, id, me(), v }) end end
      return true
    end }
  g.inbox = {}
  assert(load(PRELUDE, "=prelude", "t", env))()
  local loaded = {}
  env.require = function(m)
    if loaded[m] == nil then
      local text = readText(MOD .. m .. ".lua") or m:sub(1, 4) == "lib/" and (readText(ROOT .. "/modes/" .. m .. ".lua") or readText(ROOT .. "/src/core/net/rules/" .. m:sub(5) .. ".lua")) -- as sa_lua.cpp: what all modes share
      if not text then error("require: scripts/" .. m .. ".lua not found", 2) end
      loaded[m] = assert(load(text, "@" .. m, "t", env))()
    end
    return loaded[m]
  end
  if g.mod then env.thread(assert(load(readText(MOD .. "main.lua"), "@main", "t", env))) end
  g.race = g.mod and setmetatable({}, { __index = function(_, k) return env.require(MODE and "lib/round" or "race")[k] end })
  games[#games + 1] = g
  return g
end

function step()
  clock = clock + 33
  for _, g in ipairs(games) do
    g.texts, g.buttons, g.low, g.signs = {}, {}, nil, {}
    while g.inbox[1] and g.inbox[1][1] <= clock do local m = table.remove(g.inbox, 1) g.env._mpNews(m[2], m[3], table.unpack(m[4], 1, m[4].n)) end
    if g.drive then -- towards the checkpoint that is shown
      local ring = select(2, next(g.rings))
      local c = g.cars[g.car]
      if ring and c and g.control and not c.frozen and not c.dead then
        local dx, dy = ring.x - g.x, ring.y - g.y
        local far = math.sqrt(dx * dx + dy * dy)
        local go = math.min(far, g.drive * 0.033)
        g.speed = g.drive
        if far > 0 then g.x, g.y = g.x + dx / far * go, g.y + dy / far * go end
        c.x, c.y = g.x, g.y
      end
    else g.speed = 0 end
    g.env._dispatch("frame")
    local i, guard = 1, 0
    while i <= #g.threads do -- threads made on the way run in this picture too
      local t = g.threads[i]
      if t.at <= clock and t.last ~= clock then
        local ok, at = coroutine.resume(t.co, table.unpack(t.args, 1, t.args.n))
        t.args = { n = 0 }
        if not ok then error(g.name .. ": " .. tostring(at) .. "\n" .. trace("", t.co)) end
        if coroutine.status(t.co) == "dead" then table.remove(g.threads, i)
        elseif at == 0 or at == nil then table.remove(g.threads, i); g.threads[#g.threads + 1] = t
        else t.at = at; i = i + 1 end
        guard = guard + 1
        assert(guard < 20000, "a thread never waits")
      else i = i + 1 end
    end
  end
end
function run(seconds) for _ = 1, seconds * 1000 // 33 do step() end end
function until_(what, seconds) for _ = 1, (seconds or 30) * 1000 // 33 do if what() then return true end step() end return what() and true or false end
function press(g, key) g.keys[key] = true g.env._dispatch("key", key) run(0.1) g.keys[key] = nil g.env._dispatch("key_up", key) run(0.1) end
function tap(g, button) -- only what is on the screen can be tapped
  if not g.buttons[button] then check(false, g.name .. " sees the button " .. button) return end
  g.env._dispatch("hud_button", button)
  run(0.3)
end
function from_page(g) g.env._dispatch("race_menu") run(0.3) end -- Settings > Multiplayer > Race each other
function tap_row(g, text) -- a row of the menu, by its text
  for id in pairs(g.buttons) do if id:find(" row ", 1, true) and g.row_text[id]:find(text, 1, true) then return tap(g, id) end end
  check(false, g.name .. " sees the row " .. text)
end
function pick(g, ...) -- opens the menu and picks rows by the beginning of their text
  press(g, "R") -- (the row that is picked is marked before its text)
  for _, want in ipairs{ ... } do
    run(0.2)
    local tries = 0
    while not (g.selected or ""):find(want, 1, true) and tries < 15 do press(g, "Down") tries = tries + 1 end
    if tries == 15 then check(false, g.name .. " finds the row " .. want) return end
    press(g, "Enter")
  end
  run(0.2)
end
function sees(g, text) for _, s in ipairs(g.texts) do if s:find(text, 1, true) then return true end end return false end
function told(g, text) for _, s in ipairs(g.toasts) do if s:find(text, 1, true) then return true end end return false end
function connect(...)
  line = { ... }
  for _, g in ipairs(line) do g.line = true end
  for i, g in ipairs(line) do g.env._dispatch("multiplayer_started", i) for n = 1, #line do if n ~= i then g.env._dispatch("player_joined", n) end end end
  run(1)
end
function drop(g)
  local n for i = 1, 8 do if line[i] == g then n = i end end
  line[n] = nil
  g.line = nil
  g.env._dispatch("multiplayer_ended")
  for _, o in pairs(line) do o.env._dispatch("player_left", n) end
end
function fresh() games, line = {}, {} end
function count(t) local n = 0 for _ in pairs(t) do n = n + 1 end return n end
function phases(...) local l = {} for i, g in ipairs{ ... } do l[i] = g.race.phase end return table.concat(l, " ") end
