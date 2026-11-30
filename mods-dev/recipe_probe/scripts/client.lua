-- recipe_probe (Cube.exe 07-20, entries level_up_teach_formulas and craft_item).
--   recipe_probe:dump          logs every known recipe as type:level word
--   recipe_probe:craft <type>  crafts the newest recipe of the type with the game's craft, without ingredients
--   recipe_probe:time <type>   starts the game's craft progress for that recipe and logs how long it takes (the crafting window
--                              must be open: the game steps the progress only then)
--   recipe_probe:raw           writes the newest converted weapon recipe back to its raw level, as a save from before the conversion has it
local ffi = require("ffi")
local GC_PLAYER, GC_CHOSEN, GC_INGREDIENTS = 0x8006D0, 0x1000E7C, 0x1000F98
local RECIPES, LIST, NODE_ITEM, BAGS = 0x1D28, 0x14, 8, 0x11DC
local ITEM_SIZE, ITEM_LEVEL, STACK_SIZE = 0x118, 0x10, 0x11C
local GC_PROGRESS = 0x1000E78
local timing

local function u32(a) return ffi.cast("uint32_t*", a)[0] end
local function item_type(a) return ffi.cast("uint8_t*", a)[0] end
local function level_word(a) return ffi.cast("int16_t*", a + ITEM_LEVEL) end

local function game()
  local gc = u32(kyubu.symbol("cube::game_controller"))
  return gc, u32(gc + GC_PLAYER)
end

local function recipes(player)
  local head, out = u32(u32(player + RECIPES) + LIST), {}
  local node = u32(head)
  while node ~= head and #out < 4096 do
    out[#out + 1] = node + NODE_ITEM
    node = u32(node)
  end
  return out
end

local function count_in_bags(player, kind, word)
  local n = 0
  for tab = u32(player + BAGS), u32(player + BAGS + 4) - 1, 12 do
    for stack = u32(tab), u32(tab + 4) - 1, STACK_SIZE do
      local item = stack + 4
      if item_type(item) == kind and level_word(item)[0] == word then n = n + ffi.cast("int32_t*", stack)[0] end
    end
  end
  return n
end

local function newest(player, accept)
  local all = recipes(player)
  for i = #all, 1, -1 do
    if accept(item_type(all[i]), level_word(all[i])[0]) then return all[i] end
  end
end

kyubu.command("recipe_probe:dump", "log the known recipes", function()
  local _, player = game()
  local parts = {}
  for _, item in ipairs(recipes(player)) do parts[#parts + 1] = item_type(item) .. ":" .. level_word(item)[0] end
  kyubu.info(("recipe_probe: level %d, recipes %s"):format(ffi.cast("int32_t*", player + 0x190)[0], table.concat(parts, " ")))
end)

kyubu.command("recipe_probe:craft", "craft the newest recipe of a type", function(args)
  local want = tonumber((args or ""):match("%d+"))
  local gc, player = game()
  local recipe = newest(player, function(kind) return kind == want end)
  if not recipe then return kyubu.info("recipe_probe: no recipe of type " .. tostring(want)) end
  if u32(gc + GC_INGREDIENTS) ~= u32(gc + GC_INGREDIENTS + 4) then return kyubu.info("recipe_probe: a chosen recipe is loaded; not crafting") end
  local word = level_word(recipe)[0]
  local before = count_in_bags(player, want, word)
  ffi.copy(ffi.cast("void*", gc + GC_CHOSEN), ffi.cast("void*", recipe), ITEM_SIZE)
  ffi.cast("void(__thiscall*)(void*)", kyubu.symbol("craft_item"))(ffi.cast("void*", gc))
  local power = ffi.cast("int(__fastcall*)(void*)", kyubu.symbol("item_power"))(ffi.cast("void*", recipe))
  local usable = ffi.cast("bool(__thiscall*)(void*, void*)", kyubu.symbol("can_equip_item"))(ffi.cast("void*", player), ffi.cast("void*", recipe))
  kyubu.info(("recipe_probe: crafted type %d word %d: in bags %d -> %d, item power %d, can equip %s"):format(
    want, word, before, count_in_bags(player, want, word), power, tostring(usable)))
end)

kyubu.command("recipe_probe:raw", "write a weapon recipe back to its raw level", function()
  local _, player = game()
  local recipe = newest(player, function(kind, word) return kind == 3 and word > 2000 end)
  if not recipe then return kyubu.info("recipe_probe: no converted weapon recipe") end
  local word = level_word(recipe)[0]
  level_word(recipe)[0] = word - 2000
  kyubu.info(("recipe_probe: weapon recipe %d written back to %d"):format(word, word - 2000))
end)

kyubu.command("recipe_probe:time", "time the game's craft of the newest recipe of a type", function(args)
  local want = tonumber((args or ""):match("%d+"))
  local gc, player = game()
  local recipe = newest(player, function(kind) return kind == want end)
  if not recipe then return kyubu.info("recipe_probe: no recipe of type " .. tostring(want)) end
  local word = level_word(recipe)[0]
  ffi.copy(ffi.cast("void*", gc + GC_CHOSEN), ffi.cast("void*", recipe), ITEM_SIZE)
  ffi.cast("float*", gc + GC_PROGRESS)[0] = 0
  timing = { ms = 0, frames = 0, type = want, word = word, before = count_in_bags(player, want, word) }
end)

kyubu.on("frame.begin", function(ev)
  if not timing then return end
  local gc, player = game()
  local progress = ffi.cast("float*", gc + GC_PROGRESS)[0]
  if progress >= 0 and timing.ms < 10000 then
    timing.ms, timing.frames, timing.last = timing.ms + ev.dt, timing.frames + 1, progress
    return
  end
  kyubu.info(("recipe_probe: craft of type %d word %d %s after %.0f ms in %d frames (%.4f progress per ms): in bags %d -> %d"):format(
    timing.type, timing.word, progress < 0 and "done" or "NOT done", timing.ms, timing.frames, (timing.last or 0) / timing.ms,
    timing.before, count_in_bags(player, timing.type, timing.word)))
  timing = nil
end)
