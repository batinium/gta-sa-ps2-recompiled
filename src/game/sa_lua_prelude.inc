// [sa] The curated mod API, written in Lua on top of game.native (sa_lua.cpp loads it into every mod's state before the
// mod's own code). Documented in docs/MODS.md "Scripts". Keep it small: anything here is part of the API contract.
R"LUA(
local native, wait, thread = game.native, wait, thread

-- events -------------------------------------------------------------------------------------------------------------
local EV, busy = {}, {}
events = {}
local DERIVED = { vehicle_enter = true, vehicle_exit = true, weapon_change = true, wanted_change = true,
  money_change = true, player_died = true }
local startWatcher
function events.on(name, fn)
  assert(type(name) == "string" and type(fn) == "function", "events.on(name, function)")
  EV[name] = EV[name] or {}
  table.insert(EV[name], fn)
  if DERIVED[name] then startWatcher() end
  return function() events.off(name, fn) end
end
function events.off(name, fn)
  local l = EV[name]
  if not l then return end
  for i = #l, 1, -1 do if l[i] == fn then table.remove(l, i) end end
end
-- host side: one thread per handler; a "frame" handler is not started again while it is still running (it may wait)
function _dispatch(name, ...)
  local l = EV[name]
  if not l then return end
  for _, fn in ipairs({table.unpack(l)}) do
    if not (name == "frame" and busy[fn]) then
      busy[fn] = true
      thread(function(...)
        local ok, e = xpcall(fn, _traceback, ...)
        busy[fn] = nil
        if not ok then error(e, 0) end
      end, ...)
    end
  end
end
function _dispatch_now(name, ...) -- no yielding (unload)
  local l = EV[name]
  if not l then return end
  for _, fn in ipairs(l) do
    local ok, e = pcall(fn, ...)
    if not ok then log("error in " .. name .. " handler: " .. tostring(e)) end
  end
end

-- keys ---------------------------------------------------------------------------------------------------------------
keys = {}
function keys.down(name) return game._keydown(name) end
function keys.on(name, fn)
  local want = string.lower(name)
  return events.on("key", function(k) if string.lower(k) == want then fn(k) end end)
end
function keys.onUp(name, fn) -- 0.3: the key was let go (a "key_up" event with the key's name)
  local want = string.lower(name)
  return events.on("key_up", function(k) if string.lower(k) == want then fn(k) end end)
end

-- settings (0.4): the mod's own page in F5 > Mods > the mod > Settings; values live in <mod folder>/settings.ini --------------
settings = {}
local function settext(v) if type(v) == "boolean" then return v and "1" or "0" end return tostring(v) end
local function regone(d)
  assert(type(d) == "table" and type(d.key) == "string", "settings.register: every setting needs a key")
  local opts = d.options
  if type(opts) == "table" then opts = table.concat(opts, ",") end
  local ok, e = game._setReg(d.key, d.label or d.key, d.type or "toggle", d.default == nil and "" or settext(d.default), d.min or 0, d.max or 100,
    d.step or 1, opts or "", d.help or "", d.file or "", d.ini_key or d.iniKey or "")
  if not ok then error("settings.register: " .. tostring(e), 3) end
end
-- settings.register{ key = "speed", label = "Speed", type = "number", min = 1, max = 10, step = 1, default = 5, help = "..." }
-- or a list of them. type: "toggle" (default) "number" "choice" (options = {...}) "key" (default = "F7"). file + ini_key: the mod's own ini.
function settings.register(t)
  assert(type(t) == "table", "settings.register{ {key = ..., type = ...}, ... }")
  if t.key ~= nil then regone(t) else for _, d in ipairs(t) do regone(d) end end
end
function settings.get(key) return game._setGet(key) end -- a boolean, a number, or the choice / key name; nil for an unknown key
function settings.set(key, value) return game._setSet(key, settext(value)) end -- true, or nil and why; fires on_setting_changed
-- events.on("on_setting_changed", function(key, value) ... end): the player changed a setting (or settings.set did)

-- pad (0.3): the first controller, "up" "down" "left" "right" "cross" "circle" "square" "triangle" "l1" "r1" "start" "select"
pad = {}
function pad.down(name) return game._padDown(name) end

-- helpers ------------------------------------------------------------------------------------------------------------
function game.asfloat(i) return (string.unpack("<f", string.pack("<i4", i))) end
local function int(v) return math.tointeger(v) or math.floor(v) end

-- streaming ----------------------------------------------------------------------------------------------------------
streaming = {}
function streaming.load(model)
  local ok, e = native("REQUEST_MODEL", model)
  if ok == nil then return nil, e end
  for _ = 1, 120 do
    if native("HAS_MODEL_LOADED", model) then return true end
    native("LOAD_ALL_MODELS_NOW")
    if native("HAS_MODEL_LOADED", model) then return true end
    wait(0)
  end
  return nil, "model " .. tostring(model) .. " did not load"
end
function streaming.release(model) return native("MARK_MODEL_AS_NO_LONGER_NEEDED", model) end

-- player -------------------------------------------------------------------------------------------------------------
player = {}
function player.ped() return (native("GET_PLAYER_CHAR", 0)) end
function player.position() return native("GET_CHAR_COORDINATES", player.ped()) end
function player.heading() return (native("GET_CHAR_HEADING", player.ped())) end
function player.setHeading(deg) return native("SET_CHAR_HEADING", player.ped(), deg) end
function player.teleport(x, y, z)
  native("LOAD_SCENE", x, y, z)
  return native("SET_CHAR_COORDINATES", player.ped(), x, y, z)
end
function player.health() return (native("GET_CHAR_HEALTH", player.ped())) end
function player.setHealth(v) return native("SET_CHAR_HEALTH", player.ped(), int(v)) end
function player.addArmour(v) return native("ADD_ARMOUR_TO_CHAR", player.ped(), int(v)) end
function player.money() return (native("GET_SCORE", 0)) end
function player.addMoney(n) return native("ADD_SCORE", 0, int(n)) end
function player.setWanted(n)
  native("CLEAR_WANTED_LEVEL", 0)
  if n and n > 0 then return native("ALTER_WANTED_LEVEL", 0, int(n)) end
  return true
end
function player.setControl(on) return native("SET_PLAYER_CONTROL", 0, on and 1 or 0) end
function player.armour() return (native("GET_CHAR_ARMOUR", player.ped())) end
function player.weapon() return (native("GET_CURRENT_CHAR_WEAPON", player.ped())) end
function player.ammo(weapon) return (native("GET_AMMO_IN_CHAR_WEAPON", player.ped(), int(weapon))) end
function player.wanted() return (native("STORE_WANTED_LEVEL", 0)) end
function player.isPlaying() return (native("IS_PLAYER_PLAYING", 0)) and true or false end
-- 0.5
function player.isInVehicle() return ped.isInVehicle(player.ped()) end
function player.isOnFoot() return not ped.isInVehicle(player.ped()) end
function player.isOnBike() return ped.isOnBike(player.ped()) end
function player.vehicle()
  local p = player.ped()
  if native("IS_CHAR_IN_ANY_CAR", p) then return (native("STORE_CAR_CHAR_IS_IN_NO_SAVE", p)) end
  return nil
end
local WEAPON_MODEL = { [1]=331, [2]=333, [3]=334, [4]=335, [5]=336, [6]=337, [7]=338, [8]=339, [9]=341, [10]=321,
  [11]=322, [12]=323, [14]=325, [15]=326, [16]=342, [17]=343, [18]=344, [22]=346, [23]=347, [24]=348, [25]=349,
  [26]=350, [27]=351, [28]=352, [29]=353, [30]=355, [31]=356, [32]=372, [33]=357, [34]=358, [35]=359, [36]=360,
  [37]=361, [38]=362, [39]=363, [40]=364, [41]=365, [42]=366, [43]=367, [44]=368, [45]=369, [46]=371 }
function player.giveWeapon(weapon, ammo)
  local m = WEAPON_MODEL[weapon]
  if m then
    local ok, e = streaming.load(m)
    if not ok then return nil, e end
  end
  local ok, e = native("GIVE_WEAPON_TO_CHAR", player.ped(), int(weapon), int(ammo or 100))
  if ok == nil then return nil, e end
  native("SET_CURRENT_CHAR_WEAPON", player.ped(), int(weapon))
  if m then streaming.release(m) end
  return true
end

-- world --------------------------------------------------------------------------------------------------------------
world = {}
local OBJ = {}
function world.offsetFromPlayer(dx, dy, dz)
  return native("GET_OFFSET_FROM_CHAR_IN_WORLD_COORDS", player.ped(), dx + 0.0, dy + 0.0, (dz or 0) + 0.0)
end
function world.groundZ(x, y, z) return (native("GET_GROUND_Z_FOR_3D_COORD", x, y, z or 1000.0)) end
-- 0.5: distances in metres (plain maths, no game command)
function world.distance(x1, y1, z1, x2, y2, z2)
  local dx, dy, dz = x2 - x1, y2 - y1, z2 - z1
  return math.sqrt(dx * dx + dy * dy + dz * dz)
end
function world.distance2d(x1, y1, x2, y2) return math.sqrt((x2 - x1) ^ 2 + (y2 - y1) ^ 2) end
function world.spawnVehicle(model, x, y, z, heading)
  if not x then
    x, y, z = world.offsetFromPlayer(0, 6, 0.5)
    if not x then return nil, y end
    heading = heading or player.heading()
  end
  local ok, e = streaming.load(model)
  if not ok then return nil, e end
  local car, e2 = native("CREATE_CAR", model, x, y, z)
  streaming.release(model)
  if not car then return nil, e2 end
  game._track("v", car)
  if heading then native("SET_CAR_HEADING", car, heading) end
  return car
end
function world.spawnPed(model, pedType, x, y, z)
  if not x then
    x, y, z = world.offsetFromPlayer(0, 3, 0)
    if not x then return nil, y end
  end
  local ok, e = streaming.load(model)
  if not ok then return nil, e end
  local ped, e2 = native("CREATE_CHAR", pedType or 4, model, x, y, z)
  streaming.release(model)
  if not ped then return nil, e2 end
  game._track("c", ped)
  return ped
end
function world.spawnObject(model, x, y, z)
  if not x then
    x, y, z = world.offsetFromPlayer(0, 4, 0.5)
    if not x then return nil, y end
  end
  local ok, e = streaming.load(model)
  if not ok then return nil, e end
  local obj, e2 = native("CREATE_OBJECT", model, x, y, z)
  if not obj then return nil, e2 end
  OBJ[obj] = true
  return obj
end
function world.deleteObject(obj)
  if not OBJ[obj] then return nil, "not an object this script created" end
  OBJ[obj] = nil
  return native("DELETE_OBJECT", obj)
end
function world.deleteVehicle(car) return native("DELETE_CAR", car) end
function world.deletePed(ped) return native("DELETE_CHAR", ped) end
function world.releaseVehicle(car) return native("MARK_CAR_AS_NO_LONGER_NEEDED", car) end
function world.releasePed(ped) return native("MARK_CHAR_AS_NO_LONGER_NEEDED", ped) end
function world.explosion(x, y, z, kind) return native("CREATE_EXPLOSION", x, y, z, int(kind or 0)) end

-- vehicles -----------------------------------------------------------------------------------------------------------
vehicle = {}
function vehicle.position(car) return native("GET_CAR_COORDINATES", car) end
function vehicle.setPosition(car, x, y, z) return native("SET_CAR_COORDINATES", car, x, y, z) end
function vehicle.heading(car) return (native("GET_CAR_HEADING", car)) end
function vehicle.setHeading(car, deg) return native("SET_CAR_HEADING", car, deg) end
function vehicle.speed(car) return (native("GET_CAR_SPEED", car)) end
function vehicle.setColours(car, a, b) return native("CHANGE_CAR_COLOUR", car, int(a), int(b or a)) end
function vehicle.enter(car) return native("WARP_CHAR_INTO_CAR", player.ped(), car) end
function vehicle.health(car) return (native("GET_CAR_HEALTH", car)) end
function vehicle.setHealth(car, v) return native("SET_CAR_HEALTH", car, int(v)) end
function vehicle.model(car) return (native("GET_CAR_MODEL", car)) end
function vehicle.isDead(car) return (native("IS_CAR_DEAD", car)) end
function vehicle.playerIsIn(car) local p = player.vehicle(); return p ~= nil and p == car end
-- 0.5: queries (true / false; nil and a message for a stale handle)
local function cond(name, h) local r, e = native(name, h); if r == nil then return nil, e end return r and true or false end
function vehicle.isInAir(car) return cond("IS_CAR_IN_AIR_PROPER", car) end -- all four wheels off the ground
function vehicle.isStopped(car) return cond("IS_CAR_STOPPED", car) end
function vehicle.distanceTo(car, x, y, z)
  local cx, cy, cz = native("GET_CAR_COORDINATES", car)
  if not cx then return nil, cy end
  return world.distance(cx, cy, cz, x, y, z)
end

-- peds (any ped handle: the player's, one from world.spawnPed ...) ----------------------------------------------------
ped = {}
function ped.position(p) return native("GET_CHAR_COORDINATES", p) end
function ped.setPosition(p, x, y, z) return native("SET_CHAR_COORDINATES", p, x, y, z) end
function ped.heading(p) return (native("GET_CHAR_HEADING", p)) end
function ped.health(p) return (native("GET_CHAR_HEALTH", p)) end
function ped.setHealth(p, v) return native("SET_CHAR_HEALTH", p, int(v)) end
function ped.armour(p) return (native("GET_CHAR_ARMOUR", p)) end
function ped.weapon(p) return (native("GET_CURRENT_CHAR_WEAPON", p)) end
function ped.ammo(p, weapon) return (native("GET_AMMO_IN_CHAR_WEAPON", p, int(weapon))) end
function ped.isDead(p) return (native("IS_CHAR_DEAD", p)) end
-- 0.5
function ped.isInVehicle(p) return cond("IS_CHAR_IN_ANY_CAR", p) end
function ped.vehicle(p) if native("IS_CHAR_IN_ANY_CAR", p) then return (native("STORE_CAR_CHAR_IS_IN_NO_SAVE", p)) end return nil end
function ped.isOnBike(p) return cond("IS_CHAR_ON_ANY_BIKE", p) end
function ped.distanceTo(p, x, y, z)
  local px, py, pz = native("GET_CHAR_COORDINATES", p)
  if not px then return nil, py end
  return world.distance(px, py, pz, x, y, z)
end

-- clock, weather, hud ------------------------------------------------------------------------------------------------
clock = {}
function clock.get() return native("GET_TIME_OF_DAY") end
function clock.set(h, m) return native("SET_TIME_OF_DAY", int(h), int(m or 0)) end
function clock.setScale(f) return native("SET_TIME_SCALE", f + 0.0) end -- 0.3: game speed, 1.0 normal, 0.2 slow motion
weather = {}
function weather.set(id) return native("SET_WEATHER", int(id)) end
function weather.get() return game._weather() end -- 0.3
hud = {}
hud.toast = game._toast
hud.width, hud.height = 640, 448 -- 0.3: the drawing space of hud.text / hud.rect
-- free text (0.3): a label that is a game text key (up to 8 of A-Z 0-9 _) goes to the game's own text as before, any other
-- string is drawn by the host. hud.say always draws free text.
local function isKey(s) return type(s) == "string" and #s >= 1 and #s <= 8 and not s:find("[^A-Z0-9_]") end
local KIND = { print = 0, big = 1, help = 2 }
function hud.say(text, ms, kind)
  local k = KIND[kind or "print"]
  assert(k, "hud.say: kind is 'print', 'big' or 'help'")
  game._say(k, tostring(text), int(ms or (k == 2 and 7000 or 3000)))
  return true
end
function hud.print(label, ms)
  if isKey(label) then return native("PRINT_NOW", label, int(ms or 3000), 1) end
  return hud.say(label, ms, "print")
end
function hud.big(label, ms, style)
  if isKey(label) then return native("PRINT_BIG", label, int(ms or 3000), int(style or 1)) end
  return hud.say(label, ms, "big")
end
function hud.help(label, ms)
  if isKey(label) then return native("PRINT_HELP", label) end
  return hud.say(label, ms, "help")
end
function hud.clear() game._say(0, "", 0) end -- the free-text messages of this mod
-- drawing (0.3): call from a "frame" handler that does not wait; what is not drawn again in the next frame disappears.
-- x, y, w, h and size are in a 640 x 448 space, the console's picture, placed like the game's HUD (display.hud).
local ALIGN, ANCHOR = { left = 0, center = 1, centre = 1, right = 2 }, { center = 0, centre = 0, left = 1, right = 2 }
local function rgba(c)
  if c == nil then return 0xFFFFFFFF end
  if type(c) == "number" then return ((int(c) & 0xFFFFFF) << 8) | 0xFF end
  assert(type(c) == "table", "colour: 0xRRGGBB or {r, g, b [, a]} (0..255)")
  local function b(v, d) v = v or d; return math.max(0, math.min(255, int(v))) end
  return (b(c[1] or c.r, 255) << 24) | (b(c[2] or c.g, 255) << 16) | (b(c[3] or c.b, 255) << 8) | b(c[4] or c.a, 255)
end
local function place(o, shadow)
  o = o or {}
  local al, an = ALIGN[o.align or "left"], ANCHOR[o.anchor or "center"]
  assert(al and an, "align / anchor: 'left', 'center' or 'right'")
  return al | (an << 2) | ((o.shadow == nil and shadow or o.shadow) and 16 or 0)
end
-- hud.text(x, y, text [, size [, colour [, opts]]]): size 18 by default; opts: align = "left" | "center" | "right" (about x),
-- anchor = "left" | "center" | "right" (which screen edge x counts from in the Screen edges layout), wrap = width, shadow = false
function hud.text(x, y, text, size, colour, opts)
  return game._hud(0, x, y, (opts and opts.wrap) or 0, 0, size or 18, 0, rgba(colour), place(opts, true), tostring(text))
end
-- hud.rect(x, y, w, h [, colour [, opts]]): filled; opts: outline = thickness (an outline only), round = corner radius, anchor
function hud.rect(x, y, w, h, colour, opts)
  return game._hud(1, x, y, w, h, (opts and opts.outline) or 0, (opts and opts.round) or 0, rgba(colour), place(opts, false), nil)
end
-- derived events: one background thread looks at the player every 100 ms while a handler for one of them exists ---------
local watching = false
function startWatcher()
  if watching then return end
  watching = true
  thread(function()
    local veh, weapon, wanted, money, dead
    while true do
      local has = function(n) return EV[n] and #EV[n] > 0 end
      if player.ped() and player.isPlaying() then
        local v = player.vehicle()
        if v ~= veh then
          if veh and has("vehicle_exit") then _dispatch("vehicle_exit", veh) end
          if v and has("vehicle_enter") then _dispatch("vehicle_enter", v) end
          veh = v
        end
        local w = player.weapon()
        if w and w ~= weapon then
          if weapon and has("weapon_change") then _dispatch("weapon_change", w, weapon) end
          weapon = w
        end
        local wl = player.wanted()
        if wl and wl ~= wanted then
          if wanted and has("wanted_change") then _dispatch("wanted_change", wl, wanted) end
          wanted = wl
        end
        local m = player.money()
        if m and m ~= money then
          if money and has("money_change") then _dispatch("money_change", m, m - money) end
          money = m
        end
        local d = player.health() == 0
        if d and not dead and has("player_died") then _dispatch("player_died") end
        dead = d
      end
      wait(100)
    end
  end)
end

-- timers (0.5): one frame handler runs what is due; each callback is a thread of its own (it may wait) --------------------
timer = {}
local timers, timerId, timerHooked = {}, 0, false
local MAX_TIMERS = 64
function timer._step(now) -- the tests call it directly
  local due = {}
  for id, t in pairs(timers) do if now >= t.due then due[#due + 1] = id end end
  table.sort(due)
  for _, id in ipairs(due) do
    local t = timers[id]
    if t then -- (a callback that ran before may have cancelled it)
      if t.every then
        t.due = t.due + t.every
        if t.due <= now then t.due = now + t.every end -- far behind (a pause): no burst of catch-up calls
      else
        timers[id] = nil
      end
      thread(t.fn, table.unpack(t.args, 1, t.args.n))
    end
  end
end
local function addTimer(ms, every, fn, ...)
  assert(type(ms) == "number" and ms >= 0 and type(fn) == "function", "timer.after / every(ms, function, ...)")
  local n = 0
  for _ in pairs(timers) do n = n + 1 end
  if n >= MAX_TIMERS then return nil, "too many timers (" .. MAX_TIMERS .. ")" end
  timerId = timerId + 1
  timers[timerId] = { due = game.ms() + ms, every = every and math.max(ms, 16) or nil, fn = fn, args = table.pack(...) }
  if not timerHooked then
    timerHooked = true
    events.on("frame", function() timer._step(game.ms()) end)
  end
  return timerId
end
-- timer.after(ms, fn, ...): call fn(...) once, ms later. Returns an id. timer.every(ms, fn, ...): again and again.
function timer.after(ms, fn, ...) return addTimer(ms, false, fn, ...) end
function timer.every(ms, fn, ...) return addTimer(ms, true, fn, ...) end
function timer.cancel(id) local had = timers[id] ~= nil; timers[id] = nil; return had end

-- camera (0.3) -------------------------------------------------------------------------------------------------------
camera = {}
-- a fixed camera at x, y, z looking at lx, ly, lz (until camera.restore())
function camera.setFixed(x, y, z, lx, ly, lz)
  local ok, e = native("SET_FIXED_CAMERA_POSITION", x + 0.0, y + 0.0, z + 0.0, 0.0, 0.0, 0.0)
  if ok == nil then return nil, e end
  return native("POINT_CAMERA_AT_POINT", lx + 0.0, ly + 0.0, lz + 0.0, 2)
end
-- turn the camera to a point (smooth = true: move there instead of cutting)
function camera.pointAt(x, y, z, smooth) return native("POINT_CAMERA_AT_POINT", x + 0.0, y + 0.0, z + 0.0, smooth and 1 or 2) end
-- give the camera back to the game (smooth = true: blend, else cut)
function camera.restore(smooth)
  native(smooth and "RESTORE_CAMERA" or "RESTORE_CAMERA_JUMPCUT")
  return native("SET_CAMERA_BEHIND_PLAYER")
end

-- vehicle extras (0.3)
function vehicle.colours(car) return game._vehColours(car) end

-- ui.menu (0.3): a list menu on the HUD -----------------------------------------------------------------------------
-- ui.menu(title, items, on_select [, opts]) opens it; returns { close = fn, index = n }. items: strings (or tables with
-- .text). Up / Down (Keypad 8 / 2, the D-pad) move, Enter (Keypad Enter, Cross) picks, Backspace (Circle) cancels. on_select(i,
-- item) runs when picked and the menu closes unless it returns true. opts: on_cancel = fn, x, y, width, rows (10), size
-- (18), lock = false (do not freeze the player while it is open). One menu per mod: opening another closes the first.
-- Escape, Tab and F-keys are left to the port.
ui = {}
local menu, menuHooked
local NAV = { up = { "Up", "Keypad 8" }, down = { "Down", "Keypad 2" }, pick = { "Enter", "Keypad Enter" }, back = { "Backspace" } }
local PAD = { up = "up", down = "down", pick = "cross", back = "circle" }
local function navDown(act)
  for _, k in ipairs(NAV[act]) do if keys.down(k) then return true end end
  return pad.down(PAD[act])
end
local function menuClose(m, cancelled)
  if menu ~= m then return end
  menu = nil
  if m.lock then game._lock(false); player.setControl(true) end
  if cancelled and m.on_cancel then m.on_cancel() end
end
local function menuDraw(m)
  local n, rows, size = #m.items, m.rows, m.size
  if m.index < m.first then m.first = m.index end -- the window of rows shown follows the selection
  if m.index >= m.first + rows then m.first = m.index - rows + 1 end
  local first = math.max(1, math.min(m.first, math.max(1, n - rows + 1)))
  m.first = first
  local shown = math.min(rows, n)
  local lineH, pd = size + 6, 10
  local h = pd * 2 + (size + 8) + shown * lineH + (size - 4) + 4
  hud.rect(m.x, m.y, m.width, h, {10, 10, 14, 215}, { round = 6, anchor = "left" })
  hud.rect(m.x, m.y, m.width, h, {232, 163, 61, 255}, { round = 6, outline = 1.5, anchor = "left" })
  hud.text(m.x + pd, m.y + pd, m.title, size + 2, 0xE8A33D, { anchor = "left" })
  local y = m.y + pd + size + 8
  for i = first, first + shown - 1 do
    local it = m.items[i]
    local label = type(it) == "table" and (it.text or tostring(it[1])) or tostring(it)
    if i == m.index then hud.rect(m.x + 4, y - 1, m.width - 8, lineH, {232, 163, 61, 255}, { round = 3, anchor = "left" }) end
    hud.text(m.x + pd, y + 2, label, size, i == m.index and 0x14110C or 0xFFFFFF, { anchor = "left", shadow = i ~= m.index, wrap = 0 })
    y = y + lineH
  end
  if n > shown then
    hud.text(m.x + m.width - pd, m.y + pd, string.format("%d/%d", m.index, n), size - 4, 0xB0B0B0, { anchor = "left", align = "right" })
  end
  hud.text(m.x + pd, y + 2, "Up/Down  Enter  Back", size - 4, 0xB0B0B0, { anchor = "left" })
end
-- one step of the menu for the keys held now (a frame handler calls it; the tests call it directly)
function ui._menuStep(m, held, now)
  for act in pairs(NAV) do
    local was = m.was[act]
    local down = held[act]
    local fire = false
    if down and not was then fire = true; m.rep[act] = now + 380
    elseif down and (act == "up" or act == "down") and now >= m.rep[act] then fire = true; m.rep[act] = now + 90 end
    m.was[act] = down and true or false
    if fire then
      if act == "up" then m.index = m.index - 1; if m.index < 1 then m.index = #m.items end
      elseif act == "down" then m.index = m.index + 1; if m.index > #m.items then m.index = 1 end
      elseif act == "pick" then
        if #m.items == 0 then return end
        local keep = m.on_select and m.on_select(m.index, m.items[m.index])
        if not keep then menuClose(m, false) end
        return
      elseif act == "back" then menuClose(m, true); return end
    end
  end
end
function ui.menu(title, items, on_select, opts)
  assert(type(items) == "table", "ui.menu(title, items, on_select [, opts])")
  opts = opts or {}
  if menu then menuClose(menu, false) end
  local size = opts.size or 18
  local widest = #tostring(title) + 4
  for _, it in ipairs(items) do widest = math.max(widest, #(type(it) == "table" and tostring(it.text or it[1]) or tostring(it))) end
  local m = { title = tostring(title), items = items, on_select = on_select, on_cancel = opts.on_cancel, index = 1, first = 1,
    x = opts.x or 40, y = opts.y or 90, size = size, rows = math.max(1, opts.rows or 10), lock = opts.lock ~= false,
    width = opts.width or math.max(220, math.min(520, widest * size * 0.55 + 24)), was = {}, rep = {}, armed = true }
  m.close = function() menuClose(m, false) end
  menu = m
  if m.lock then game._lock(true); player.setControl(false) end
  if not menuHooked then
    menuHooked = true
    events.on("frame", function()
      local cur = menu
      if not cur then return end
      local held = {}
      for act in pairs(NAV) do held[act] = navDown(act) end
      if cur.armed then -- a pick key still held from opening it does not count
        if not held.pick then cur.armed = false end
        held.pick = false
      end
      ui._menuStep(cur, held, game.ms())
      if menu == cur then menuDraw(cur) end
    end)
  end
  return m
end
function ui.isOpen() return menu ~= nil end
)LUA"
