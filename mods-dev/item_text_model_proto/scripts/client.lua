-- item_text_model_proto, client side (probe item-text-model-0720).
-- Two hooks give four marked items a name and a model of the mod's:
--   * item_name (0x598A50, thiscall (World, out wstring, item) -> out): the game builds the name, then the mod overwrites it with
--     wstring_assign_cstr when the item is marked. Every place that shows a name goes through this function.
--   * ModelLoader::itemModel (thiscall (this, item) -> Model*): a marked item gets ModelLoader::get(slot) of the mod's slot.
-- Marked items (type, sub_type, material):  1/64 "Red Egg"   1/65 "Black Egg"   19/101/0 "Pet: Red Dragon"   19/101/1 "Pet: Black Dragon".
-- The model hook also counts, for each marked item, where the item it was asked about lives (the bags, the cursor, or elsewhere: a
-- ground item, a copy made for a tooltip), so the probe can say who calls it; the first call of each kind is logged.
local ffi = require("ffi")

local GC_PLAYER = 0x8006D0          -- cube::GameController.player (07-20)
local P_INV, P_CURSOR_ITEM = 0x11DC, 0x11EC
local SLOT = 0x11C                  -- a count word, then the 0x118-byte ItemData

local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end

local MARKS = {
  egg_red   = { name = "Red Egg",          model = "item_text_model_proto:egg_red",   file = "db-egg-red.cub" },
  egg_black = { name = "Black Egg",        model = "item_text_model_proto:egg_black", file = "db-egg-black.cub" },
  pet_red   = { name = "Pet: Red Dragon",  model = "item_text_model_proto:egg_red" },
  pet_black = { name = "Pet: Black Dragon", model = "item_text_model_proto:egg_black" },
}

local function mark_of(a)
  local t = u8(a)
  if t == 1 then
    local s = u8(a + 1)
    if s == 64 then return "egg_red" elseif s == 65 then return "egg_black" end
  elseif t == 19 and u8(a + 1) == 101 then
    local m = u8(a + 0xD)
    if m == 0 then return "pet_red" elseif m == 1 then return "pet_black" end
  end
  return nil
end

local slots = {}
kyubu.on("lifecycle.register", function()
  for key, m in pairs(MARKS) do
    if m.file then
      local slot, why = kyubu.model.add(m.model, m.file)
      kyubu.info(("item_text_model_proto: model add %s: %s %s"):format(m.model, tostring(slot), tostring(why)))
    end
  end
end)
-- a world's id map can renumber the mod's slots (the log said 2569->2570 here), so the numbers are read again on registry.remapped
local function refresh(why)
  for key, m in pairs(MARKS) do
    slots[m.model] = kyubu.model.slot(m.model)
  end
  kyubu.info(("item_text_model_proto: model slots (%s) red %s black %s"):format(why, tostring(slots["item_text_model_proto:egg_red"]), tostring(slots["item_text_model_proto:egg_black"])))
end
kyubu.on("lifecycle.game_ready", function() refresh("game_ready") end)
kyubu.on("registry.remapped", function() refresh("remapped") end)

local function player_address()
  local at = kyubu.symbol("cube::game_controller")
  local gc = at and u32(at) or 0
  return gc ~= 0 and u32(gc + GC_PLAYER) or 0
end

-- where an item address lives: "cursor", "bag" (inside a tab's slot array of the player's bags) or "other"
local function place_of(a)
  local p = player_address()
  if p == 0 then return "other" end
  if a == p + P_CURSOR_ITEM then return "cursor" end
  local inv = p + P_INV
  local first_tab, last_tab = u32(inv), u32(inv + 4)
  if first_tab ~= 0 and last_tab > first_tab then
    for t = 0, math.min((last_tab - first_tab) / 12, 8) - 1 do
      local first, last = u32(first_tab + t * 12), u32(first_tab + t * 12 + 4)
      if first ~= 0 and last > first and a >= first and a < last then return "bag" end
    end
  end
  return "other"
end

local counts = {}                   -- "<mark> <place>" -> calls of itemModel
local name_calls = {}               -- mark -> calls of item_name
local seen = {}
local function bump(t, k) t[k] = (t[k] or 0) + 1 return t[k] end

local get_model = nil
local ok, err = pcall(function()
  kyubu.hook("ModelLoader::itemModel", "void*(__thiscall*)(void*, void*)", function(nxt, this, item)
    local a = tonumber(ffi.cast("uint32_t", item))
    if a ~= 0 then
      local mark = mark_of(a)
      if mark then
        local place = place_of(a)
        local n = bump(counts, mark .. " " .. place)
        if n == 1 then kyubu.info(("item_text_model_proto: itemModel for %s at %08X in the %s"):format(mark, a, place)) end
        local slot = slots[MARKS[mark].model]
        if slot then
          get_model = get_model or ffi.cast("void*(__thiscall*)(void*, int32_t)", assert(kyubu.symbol("ModelLoader::get")))
          return get_model(this, slot)
        end
      end
    end
    return nxt(this, item)
  end)
end)
kyubu.info("item_text_model_proto: itemModel hook " .. (ok and "installed" or ("FAILED: " .. tostring(err))))

local assign = nil
local wide = {}                     -- mark -> a wchar_t buffer that lives as long as the mod
local function wide_of(mark)
  local buf = wide[mark]
  if buf then return buf end
  local text = MARKS[mark].name
  buf = ffi.new("uint16_t[?]", #text + 1)
  for i = 1, #text do buf[i - 1] = text:byte(i) end
  buf[#text] = 0
  wide[mark] = buf
  return buf
end

local ok2, err2 = pcall(function()
  assign = ffi.cast("void(__fastcall*)(void*, void*, const uint16_t*)", assert(kyubu.symbol("wstring_assign_cstr")))
  kyubu.hook("item_name", "void*(__thiscall*)(void*, void*, void*)", function(nxt, this, out, item)
    local result = nxt(this, out, item)
    local a = tonumber(ffi.cast("uint32_t", item))
    if a ~= 0 then
      local mark = mark_of(a)
      if mark then
        local n = bump(name_calls, mark)
        if n == 1 then kyubu.info(("item_text_model_proto: item_name for %s (the game's own text, then ours)"):format(mark)) end
        assign(out, nil, wide_of(mark))
      end
    end
    return result
  end)
end)
kyubu.info("item_text_model_proto: item_name hook " .. (ok2 and "installed" or ("FAILED: " .. tostring(err2))))
