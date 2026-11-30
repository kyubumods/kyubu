-- ascent_probe, server side: three creatures of one level beside the player, one per kind the difficulty rule tells apart.
local KINDS = { { "monster", "GREEN_SLIME", 1 }, { "animal", "SHEEP", 3 }, { "pet", "GREEN_SLIME", 5 } }
-- Plain monsters at the three levels the boss-health tables use.
local LEVELS = { 20, 50, 100 }

local function type_value(name)
  for _, v in ipairs(assert(kyubu.game.enum("cube::EntityType"))) do
    if v.name == name then return v.value end
  end
  error("no entity type " .. name)
end

-- The creatures the game made itself: every creature of this World that the probe did not spawn, read at the first World step
-- that has it, so before anything can have hurt it. Players and pets are left out (no difficulty scales them). Each line gives
-- the HP the creature has beside its max HP; the client asks for the count at the end of its run.
local own, seen, checked, short = {}, {}, 0, 0
kyubu.on("sim.world_step", function()
  for _, c in ipairs(kyubu.game.creature_list() or {}) do
    local info = c:get()
    if info and not seen[info.id] then
      seen[info.id] = true
      if not own[info.id] and info.hostile ~= 0 and info.hostile ~= 5 then
        checked = checked + 1
        if math.abs(info.hp - info.max_hp) > 0.01 then short = short + 1 end
        kyubu.info(("ascent_probe: natural id %d type %d level %d hostile %d hp %.2f of max %.2f"):format(
          info.id, info.type, info.level, info.hostile, info.hp, info.max_hp))
      end
    end
  end
end)

kyubu.channel.register("ascent_probe:natural", function()
  kyubu.info(("ascent_probe: natural creatures: %d checked, %d not at full hp"):format(checked, short))
end)

kyubu.channel.register("ascent_probe:spawn", function(conn, m)
  local reply = {}
  for i, k in ipairs(KINDS) do
    local c, why = kyubu.game.creature_spawn({ type = type_value(k[2]), hostile = k[3], level = 20, behavior = "still",
      pos = { x = m.x + (i * 4) * 65536, y = m.y, z = m.z + 65536 }, yaw = 0 })
    local info = c and c:get()
    if info then own[info.id] = true end
    if info then
      reply[k[1]] = info.id
      kyubu.info(("ascent_probe: spawned %s id %d hostile %d level %d max hp %.2f"):format(k[1], info.id, info.hostile, info.level, info.hp))
    else
      kyubu.error(("ascent_probe: could not spawn %s: %s"):format(k[1], tostring(why)))
    end
  end
  for i, level in ipairs(LEVELS) do
    local c = kyubu.game.creature_spawn({ type = type_value("GREEN_SLIME"), hostile = 1, level = level, behavior = "still",
      pos = { x = m.x - (i * 4) * 65536, y = m.y, z = m.z + 65536 }, yaw = 0 })
    local info = c and c:get()
    if info then own[info.id] = true end
    if info then kyubu.info(("ascent_probe: plain monster level %d max hp %.2f"):format(level, info.hp)) end
  end
  -- boss health: a troll, and a dark troll that the client script then gives a giant's multiplier (2500)
  local ffi = require("ffi")
  for i, label in ipairs({ "troll without the pool", "dark troll before the pool" }) do
    local c = kyubu.game.creature_spawn({ type = type_value(i == 1 and "TROLL" or "DARK_TROLL"), hostile = 1, level = 20, behavior = "still",
      pos = { x = m.x - (i * 6) * 65536, y = m.y + 8 * 65536, z = m.z + 65536 }, yaw = 0 })
    local info = c and c:get()
    if info then own[info.id] = true end
    if info then kyubu.info(("ascent_probe: %s level 20 max hp %.2f"):format(label, info.hp)) end
  end
  kyubu.channel.send("ascent_probe:spawned", conn, reply)
end)

-- The roll test: one attacking monster a block from the player.
kyubu.channel.register("ascent_probe:attack", function(_, m)
  local c, why = kyubu.game.creature_spawn({ type = type_value("GREEN_SLIME"), hostile = 1, level = 5, behavior = "monster",
    pos = { x = m.x + 65536, y = m.y, z = m.z + 65536 }, yaw = 90 })
  local info = c and c:get()
  if info then own[info.id] = true end
  kyubu.info("ascent_probe: attacker " .. (c and "spawned" or ("not spawned: " .. tostring(why))))
end)
