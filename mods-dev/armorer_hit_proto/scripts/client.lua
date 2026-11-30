-- armorer_hit_proto, client side: console commands "armorer_hit_proto:target" and "armorer_hit_proto:attacker" ask the server,
-- with the joined player's place. "ahp: player ready" after 100 World steps with a player.
local steps, seen = 0, nil
local still, last_z = nil, nil   -- after "north": steps the player has not moved up or down

local function player()
  local c = kyubu.game.creature_player()
  return c and c:get()
end

local function ask(name)
  local p = player()
  if not p then return "no player" end
  kyubu.info(("ahp: %s asked at yaw %.0f"):format(name, p.yaw))
  local ok, why = kyubu.channel.send("armorer_hit_proto:" .. name, kyubu.channel.SERVER,
    { id = p.id, x = p.pos.x, y = p.pos.y, z = p.pos.z, yaw = p.yaw })
  return ok and "sent" or ("not sent: " .. tostring(why))
end

kyubu.command("armorer_hit_proto:target", "a still slime in front of the player", function(_, print) print(ask("target")) end)
kyubu.command("armorer_hit_proto:attacker", "a slime that attacks the player", function(_, print) print(ask("attacker")) end)

-- The replay seed starts in a lake: 60 blocks north is grass.
kyubu.command("armorer_hit_proto:north", "move the player 60 blocks north", function(_, print)
  local c = kyubu.game.creature_player()
  local p = c:get()
  print(tostring(c:teleport(p.pos.x, p.pos.y + 60 * 65536, p.pos.z + 20 * 65536)))
  still, last_z = 0, nil
end)

kyubu.channel.register("armorer_hit_proto:spawned", function(_, m) seen = m.id end)

kyubu.on("sim.world_step", function()
  if not player() then return end
  steps = steps + 1
  if steps == 100 then kyubu.info("ahp: player ready") end
  if still then
    local p = player()
    still = (last_z and math.abs(p.pos.z - last_z) < 3000) and still + 1 or 0
    last_z = p.pos.z
    if still == 100 then
      kyubu.info(("ahp: landed at %.1f %.1f %.1f yaw %.0f"):format(p.pos.x / 65536, p.pos.y / 65536, p.pos.z / 65536, p.yaw))
      still = nil
    end
  end
  if seen and kyubu.game.creature_find(seen) then
    kyubu.info("ahp: target seen " .. seen)
    seen = nil
  end
end)
