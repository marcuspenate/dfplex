-- Click at an interface tile in whatever screen is on top (dev tool; a client's viewer
-- forwards it to the host):  dfrun lua -f tools/click.lua X Y [left|right|move]
-- Works for DF's menus and panels. Map clicks (placing buildings, designating) need DF's
-- own mouse state, which only a real mouse sets.
local x, y, which = ...
x, y = tonumber(x), tonumber(y)
local gui = require('gui')
local g = df.global.gps
g.mouse_x, g.mouse_y = x, y
g.precise_mouse_x = x * g.tile_pixel_x + g.tile_pixel_x // 2
g.precise_mouse_y = y * g.tile_pixel_y + g.tile_pixel_y // 2
df.global.enabler.tracking_on = 1
if which == 'move' then return end
gui.simulateInput(dfhack.gui.getCurViewscreen(true), which == 'right' and '_MOUSE_R' or '_MOUSE_L')
