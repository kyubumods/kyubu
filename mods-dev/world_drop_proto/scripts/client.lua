-- world_drop_proto, client side (probe world-drop-item): the console command, and the call that must be
-- refused on this side (world_drop_item is server side only).
--   world_drop_proto:drop <type> <sub_type> [blocks east, default 2]   ask the server side to drop that item at the next World step
local U = 65536

kyubu.command("world_drop_proto:drop", "drop <type> <sub_type> [blocks east]: the server side drops that item at the next World step", function(args, print)
  local ty, sub, dx = args:match("^%s*(%d+)%s+(%d+)%s*(%-?%d*)")
  if not ty then print("usage: drop <type> <sub_type> [blocks east]") return end
  local player = kyubu.game.creature_player()
  local p = player and player:get()
  if not p then kyubu.info("wdp: no player") return end
  local ok, why = kyubu.game.world_drop_item({ type = tonumber(ty), sub_type = tonumber(sub) }, p.pos.x, p.pos.y, p.pos.z)
  kyubu.info(("wdp: client side world_drop_item -> %s %s"):format(tostring(ok), tostring(why or "")))
  local sent, swhy = kyubu.channel.send("world_drop_proto:drop", kyubu.channel.SERVER,
    { ty = tonumber(ty), sub = tonumber(sub), x = p.pos.x + (tonumber(dx) or 2) * U, y = p.pos.y, z = p.pos.z })
  kyubu.info(("wdp: asked the server side: %s %s"):format(tostring(sent), tostring(swhy or "")))
end)
