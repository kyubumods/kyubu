-- armorer_hit_proto, server side. "target": a still level 20 slime 1.5 blocks in front of the asking player, for the player's
-- own attack. "attacker": a level 5 slime that attacks, for a hit the server itself computes. Each hp change is logged.
local U = 65536
local watched = {}

local function slime_type()
  for _, v in ipairs(assert(kyubu.game.enum("cube::EntityType"))) do
    if v.name == "GREEN_SLIME" then return v.value end
  end
  error("no GREEN_SLIME")
end

local function watch(label, c)
  local info = c:get()
  watched[#watched + 1] = { label = label, c = c, hp = info.hp }
  kyubu.info(("ahps: %s id %d level %d hp %.3f"):format(label, info.id, info.level, info.hp))
  return info.id
end

local function spawn(label, level, behavior, x, y, z)
  local c, why = kyubu.game.creature_spawn({ type = slime_type(), hostile = 1, level = level, behavior = behavior,
    pos = { x = x, y = y, z = z }, yaw = 0 })
  if not c then kyubu.error("ahps: no " .. label .. ": " .. tostring(why)) return end
  return watch(label, c)
end

kyubu.channel.register("armorer_hit_proto:target", function(conn, m)
  local yaw = math.rad(m.yaw)
  local id = spawn("target", 20, "still", m.x + math.floor(-math.sin(yaw) * 1.5 * U), m.y + math.floor(math.cos(yaw) * 1.5 * U), m.z)
  if id then kyubu.channel.send("armorer_hit_proto:spawned", conn, { id = id }) end
end)

kyubu.channel.register("armorer_hit_proto:attacker", function(_, m)
  local c, why = kyubu.game.creature_find(m.id)
  if c then watch("player", c) else kyubu.error("ahps: no player: " .. tostring(why)) end
  spawn("attacker", 5, "monster", m.x + U, m.y + U, m.z)
end)

kyubu.on("sim.tick", function()
  for i = #watched, 1, -1 do
    local w = watched[i]
    if not w.c:valid() then
      table.remove(watched, i)
    else
      local hp = w.c:get().hp
      if hp ~= w.hp then
        kyubu.info(("ahps: %s hp %.3f -> %.3f (lost %.3f)"):format(w.label, w.hp, hp, w.hp - hp))
        w.hp = hp
      end
    end
  end
end)
kyubu.info("ahps: ready")
