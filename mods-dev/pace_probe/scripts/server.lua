-- pace_probe, server side: one still monster beside the player, for the hit that interrupts idle regen.
local function type_value(name)
  for _, v in ipairs(assert(kyubu.game.enum("cube::EntityType"))) do
    if v.name == name then return v.value end
  end
  error("no entity type " .. name)
end

kyubu.channel.register("pace_probe:spawn", function(conn, m)
  local c, why = kyubu.game.creature_spawn({ type = type_value("GREEN_SLIME"), hostile = 1, level = 1, behavior = "still",
    pos = { x = m.x + 4 * 65536, y = m.y, z = m.z + 65536 }, yaw = 0 })
  local info = c and c:get()
  if not info then
    kyubu.error("pace_probe: no monster: " .. tostring(why))
    return
  end
  kyubu.channel.send("pace_probe:spawned", conn, { id = info.id })
end)
