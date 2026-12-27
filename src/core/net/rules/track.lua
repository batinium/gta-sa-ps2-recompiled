-- What a track is, and the sums about it. No game calls in here.
-- A track: start = { x, y, z, h } (h: degrees), points = a list of { x, y, z } to pass in order, the last one is the finish; laps;
-- name; length in metres of one lap.
local K = require("words").key -- what is said about a track that cannot be used; who shows it translates it
local M = { MAX_POINTS = 60, MAX_LAPS = 9 }

M.side, M.row = 2.2, 8 -- metres at the start: from the middle to each side, and to the next row (a game with something smaller than cars sets its own)
local GRID = 14    -- metres from the beginning of a road to the start line: room for the second row behind it
local CORNER = 40  -- degrees: a turn that gets a checkpoint of its own
local RUN = 120    -- metres of straight road after the start line

local way = require("lib/way")
local flat = way.flat
M.flat, M.heading = flat, way.heading

local function tenth(v) return math.floor(v * 10 + 0.5) / 10 end
local function rounded(p) return { x = tenth(p.x), y = tenth(p.y), z = tenth(p.z) } end

function M.measure(t)
  local long, at = 0, t.start
  for _, p in ipairs(t.points) do long = long + flat(at, p); at = p end
  t.length = long
  return t
end

-- a number both sides can compare: did every point arrive, and as it was sent? Also the name of a track in the list of best times.
function M.sum(t)
  local s = #t.points
  local function add(v) s = (s * 31 + math.floor(v * 10 + 0.5)) % 2147483647 end
  add(t.start.x); add(t.start.y); add(t.start.z); add(t.start.h)
  for _, p in ipairs(t.points) do add(p.x); add(p.y); add(p.z) end
  return s
end

-- why a track cannot be used, or nil. Tracks come from other players and from files: nothing is taken on trust.
function M.wrong(t)
  local function number(v, low, high) return type(v) == "number" and v >= low and v <= high end -- false for nan too
  local function place(p) return type(p) == "table" and number(p.x, -3500, 3500) and number(p.y, -3500, 3500) and number(p.z, -100, 1500) end
  if not place(t.start) or not number(t.start.h, 0, 360) then return K"no start line" end
  if type(t.points) ~= "table" or #t.points < 1 then return K"no checkpoints" end
  if #t.points > M.MAX_POINTS then return K"too many checkpoints" end
  for _, p in ipairs(t.points) do if not place(p) then return K"a checkpoint is off the map" end end
  if math.type(t.laps) ~= "integer" or t.laps < 1 or t.laps > M.MAX_LAPS then return K"the number of laps is wrong" end
  if M.measure(t).length < 50 then return K"it is too short" end
end

-- what is d metres along a road, asked in any order; and how long the road is. round: past the end it goes on at the beginning
local function along(road, round)
  local at = { 0 } -- how far along each point is
  for i = 2, #road do at[i] = at[i - 1] + flat(road[i - 1], road[i]) end
  local long, i = at[#at], 1
  return function(d)
    d = round and d % long or math.max(0, math.min(long, d))
    while i > 1 and at[i] > d do i = i - 1 end
    while i < #road - 1 and at[i + 1] < d do i = i + 1 end
    local a, b, part = road[i], road[i + 1], (d - at[i]) / math.max(0.01, at[i + 1] - at[i])
    return { x = a.x + part * (b.x - a.x), y = a.y + part * (b.y - a.y), z = a.z + part * (b.z - a.z) }, i
  end, long
end
local function bend(a, b) return math.abs((b - a + 180) % 360 - 180) end -- between two headings

-- How far it goes straight on from d (looked at up to RUN), bent by no more than `most` degrees.
local function run(spot, d, most)
  local ahead = M.heading((spot(d - GRID)), (spot(d)))
  for n = 0, RUN - 20, 20 do
    local a, b = (spot(d + n)), (spot(d + n + 20))
    if flat(a, b) < 15 or bend(ahead, M.heading(a, b)) > most or bend(ahead, M.heading((spot(d)), b)) > most * 0.7 then return n end
  end
  return RUN
end
function M.run(road, most) return run((along(road)), GRID, most or 20) end -- for the checks

-- The same road, begun a little later if there is no room to get going where it begins: at most 500 m and a third of the way on; a lap can
-- begin anywhere. The first place with a straight, else one with no more than a long bend, else as it was.
local function from_a_straight(road, closed)
  local spot, long = along(road, closed)
  local last = closed and long or math.min(500, long * 0.3)
  for _, most in ipairs{ 20, 60 } do
    for d = GRID, last, 10 do
      if run(spot, d, most) >= RUN then
        if d == GRID then return road end
        local first, i = spot(d - GRID)
        local new = { first }
        for k = i + 1, #road do new[#new + 1] = road[k] end
        if closed then
          for k = 2, i do new[#new + 1] = road[k] end
          new[#new + 1] = first
        end
        return new
      end
    end
  end
  return road
end

-- checkpoints along a road (a list of points close together, as map.route gives it): one behind every corner, and on long
-- straights one now and then. closed: it goes round and ends where it began.
function M.from_road(road, closed)
  if #road < 2 or select(2, along(road)) < 80 then return nil, K"it is too close" end
  road = from_a_straight(road, closed)
  local place, long = along(road)
  local function spot(d) return (place(d)) end
  local function turn(d) -- how much the road bends around here
    local before, here, after = spot(d - 25), spot(d), spot(d + 25)
    return bend(M.heading(before, here), M.heading(here, after))
  end
  local start = rounded(spot(GRID))
  start.h = tenth(M.heading(spot(GRID - 6), spot(GRID + 6))) % 360
  local finish = closed and long + GRID or long
  local straight, close = math.max(200, long / 40), 70
  local points
  repeat
    points = {}
    local last = GRID
    for d = GRID + close, finish - close, 5 do
      local corner = d - last >= close and turn(d - 25) > CORNER
      if corner or d - last >= straight then
        points[#points + 1] = rounded(spot(d))
        last = d
      end
    end
    points[#points + 1] = closed and { x = start.x, y = start.y, z = start.z } or rounded(spot(long))
    straight, close = straight * 1.25, close * 1.25 -- too many: further apart
  until #points <= M.MAX_POINTS
  return M.measure{ start = start, points = points, laps = 1, closed = closed or nil }
end

-- the place of number `n` of `all` at the start: two in a row, the next row 8 m behind; alone in the middle of the street.
-- From five on the first rows stand in front of the line, so that the last one is not behind the beginning of the road.
function M.grid(t, n, all)
  local h = math.rad(t.start.h)
  local fx, fy = -math.sin(h), math.cos(h)
  local side, back = n % 2 == 1 and -M.side or M.side, (n - 1) // 2 * M.row - math.max(0, ((all or n) - 1) // 2 * M.row - GRID)
  if all == 1 then side = 0 end
  return t.start.x - fx * back + fy * side, t.start.y - fy * back - fx * side, t.start.z, t.start.h
end

-- the checkpoint that is number `n` of the whole race, laps counted through; nil after the finish
function M.point(t, n)
  if n < 1 or n > #t.points * t.laps then return nil end
  return t.points[(n - 1) % #t.points + 1]
end
function M.total(t) return #t.points * t.laps end

function M.km(metres) return metres < 1000 and string.format("%d m", metres // 1) or string.format("%.1f km", metres / 1000) end
function M.clock(ms) return string.format("%d:%05.2f", ms // 60000, ms % 60000 // 10 / 100) end

return M
