-- mod_item_pet_proto (probe mod-item-pet): the two dragon pet items get a name and NO model,
-- so the bag draws the game's pet box for them like every other companion. The egg items are not defined here.
local function define(def)
  local ok, why = kyubu.game.item_define(def)
  kyubu.info(("mod_item_pet_proto: item_define %d/%d/%s -> %s %s"):format(def.type, def.sub_type, tostring(def.material), tostring(ok), tostring(why or "")))
end

kyubu.on("lifecycle.register", function()
  define({ type = 19, sub_type = 101, material = 0, name = "Red Dragon" })
  define({ type = 19, sub_type = 101, material = 1, name = "Black Dragon" })
end)
