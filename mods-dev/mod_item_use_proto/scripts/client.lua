-- mod_item_use_proto, client side (probe mod-item-use): the loader's item_on_use.
--   1/64 "Red Dragon Egg": the callback takes one item     1/65 "Black Dragon Egg": the callback takes none
-- Every call of a callback is logged with the numbers it was given, so the log counts them. Refused calls are logged too.
local function try(what, ok, why)
  kyubu.info(("mod_item_use_proto: %s -> %s %s"):format(what, tostring(ok), tostring(why or "")))
end

kyubu.on("lifecycle.register", function()
  try("item_define 1/64", kyubu.game.item_define({ type = 1, sub_type = 64, name = "Red Dragon Egg" }))
  try("item_define 1/65", kyubu.game.item_define({ type = 1, sub_type = 65, name = "Black Dragon Egg" }))
  local n = { [64] = 0, [65] = 0 }
  for _, sub in ipairs({ 64, 65 }) do
    try("item_on_use " .. sub, kyubu.game.item_on_use({ type = 1, sub_type = sub }, function(use)
      n[sub] = n[sub] + 1
      kyubu.info(("mod_item_use_proto: use %d/%d call %d: count %d level %d"):format(use.type, use.sub_type, n[sub], use.count, use.level))
      return sub == 64
    end))
  end
  try("item_on_use 1/66 (not defined)", kyubu.game.item_on_use({ type = 1, sub_type = 66 }, function() return true end))
  try("item_on_use 19/101 (a pet item)", kyubu.game.item_on_use({ type = 19, sub_type = 101 }, function() return true end))
end)
