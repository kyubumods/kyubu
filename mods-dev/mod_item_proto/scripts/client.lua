-- mod_item_proto, client side (probe mod-item): the loader's item_define, no hooks of its own.
-- Two egg models are added to kyubu:models; four item kinds get a name and, for the eggs and the pets, a model:
--   1/64 "Red Dragon Egg"   1/65 "Black Dragon Egg"   19/101/0 "Red Dragon" (reads "Pet: Red Dragon")   19/101/1 "Black Dragon"
-- A fifth call, the game's own consumable 1/5, must be refused; its answer is logged.
local function define(def)
  local ok, why = kyubu.game.item_define(def)
  kyubu.info(("mod_item_proto: item_define %d/%d/%s -> %s %s"):format(def.type, def.sub_type, tostring(def.material), tostring(ok), tostring(why or "")))
  return ok
end

kyubu.on("lifecycle.register", function()
  for id, file in pairs({ egg_red = "db-egg-red.cub", egg_black = "db-egg-black.cub" }) do
    local slot, why = kyubu.model.add("mod_item_proto:" .. id, file)
    kyubu.info(("mod_item_proto: model add %s: %s %s"):format(id, tostring(slot), tostring(why)))
  end
  define({ type = 1, sub_type = 64, name = "Red Dragon Egg", model = "mod_item_proto:egg_red" })
  define({ type = 1, sub_type = 65, name = "Black Dragon Egg", model = "mod_item_proto:egg_black" })
  define({ type = 19, sub_type = 101, material = 0, name = "Red Dragon", model = "mod_item_proto:egg_red" })
  define({ type = 19, sub_type = 101, material = 1, name = "Black Dragon", model = "mod_item_proto:egg_black" })
  define({ type = 1, sub_type = 5, name = "Not Ours" })   -- refused: the game's own key
  define({ type = 3, sub_type = 64, name = "Not Ours" })  -- refused: a weapon
end)
