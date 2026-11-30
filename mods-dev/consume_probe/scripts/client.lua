-- consume_probe (Cube.exe 07-20, entries cube::GameController::useItem and item_tooltip). The first consumable stack in the bags:
--   consume_probe:word <n>  writes its level word (2000 + N is ascent's level N)
--   consume_probe:use       calls the game's useItem on it, as a click in the bags does
--   consume_probe:state     logs the character's level, the stack's count and level word
local ffi = require("ffi")
local GC_PLAYER, BAGS, STACK_SIZE, ITEM_LEVEL = 0x8006D0, 0x11DC, 0x11C, 0x10

local function u32(a) return ffi.cast("uint32_t*", a)[0] end

local function first_consumable()
  local gc = u32(kyubu.symbol("cube::game_controller"))
  local player = u32(gc + GC_PLAYER)
  for tab = u32(player + BAGS), u32(player + BAGS + 4) - 1, 12 do
    for stack = u32(tab), u32(tab + 4) - 1, STACK_SIZE do
      if u32(stack) > 0 and ffi.cast("uint8_t*", stack + 4)[0] == 1 then return gc, player, stack end
    end
  end
  return gc, player
end

local function state(what)
  local _, player, stack = first_consumable()
  kyubu.info(("consume_probe: %s: level %d, count %d, word %d"):format(what, ffi.cast("int32_t*", player + 0x190)[0],
    stack and u32(stack) or 0, stack and ffi.cast("int16_t*", stack + 4 + ITEM_LEVEL)[0] or 0))
end

kyubu.command("consume_probe:word", "write the first consumable's level word", function(args)
  local _, _, stack = first_consumable()
  if not stack then return kyubu.info("consume_probe: no consumable") end
  ffi.cast("int16_t*", stack + 4 + ITEM_LEVEL)[0] = tonumber((args or ""):match("%d+"))
  state("word written")
end)

kyubu.command("consume_probe:use", "use the first consumable as a bag click does", function()
  local gc, _, stack = first_consumable()
  if not stack then return kyubu.info("consume_probe: no consumable") end
  ffi.cast("void(__thiscall*)(void*, void*)", kyubu.symbol("cube::GameController::useItem"))(ffi.cast("void*", gc), ffi.cast("void*", stack))
  state("used from the bags")
end)

kyubu.command("consume_probe:state", "log level, count and level word", function(args) state((args or ""):match("%S+") or "state") end)
