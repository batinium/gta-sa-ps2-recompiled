-- a module of the hello-lua mod: require("util") loads scripts/util.lua once
local M = {}
function M.xyz(x, y, z) return string.format("%.1f, %.1f, %.1f", x, y, z) end
return M
