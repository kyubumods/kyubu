-- progression_proto, server side (single-player Cube.exe and Server.exe): counts the simulation events, writes them, and checks
-- what the game does with the written values. "pp: <name> ok" or "pp: <name> FAIL", then "pp: server done".
local g = kyubu.game
local U = 65536
local say = function(t) kyubu.info("pp: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end

local ranges, areas, items, plus = 0, 0, {}, nil
kyubu.on("worldgen.creature_level", function(ev)
  ranges = ranges + 1
  if ranges == 1 then say(("first creature_level: type %d, %d to %d"):format(ev.entity_type, ev.min_level, ev.max_level)) end
  ev.min_level, ev.max_level = 77, 77
end)
kyubu.on("worldgen.area_level", function(ev)
  areas = areas + 1
  if areas == 1 then
    say(("first area_level: index %d, dungeon %s, level %d"):format(ev.index, tostring(ev.dungeon), ev.level))
    plus = g.area_plus_levels_set({ 40, 60, 80, 95 })
  end
  ev.level = 33
end)
kyubu.on("item.generate", function(ev)
  items[ev.source] = (items[ev.source] or 0) + 1
  if items[ev.source] == 1 then
    say(("first item.generate from %s: level %d, rarity %d, category %d"):format(ev.source, ev.level, ev.rarity, ev.category))
  end
  if ev.source == "kill" then ev.level = 3 end
end)
local xp
kyubu.on("sim.xp_reward", function(ev)
  say(("xp_reward %s: amount %d, quantity %d, level %d, power %d, giant %s, victim %d"):format(ev.source, ev.amount, ev.quantity,
    ev.level, ev.power, tostring(ev.giant), ev.victim_id))
  if ev.source == "kill" then
    xp = { level = ev.level, victim = ev.victim ~= nil }
    ev.amount = 7
  end
end)

local updates, joined = 0, nil
kyubu.on("net.player_update", function(ev)
  updates = updates + 1
  if updates == 1 then
    joined = ev.connection
    say(("first player_update: connection %d, level %d, network_thread %s"):format(ev.connection, ev.level,
      tostring(ev.network_thread)))
  end
  if updates > 20 then ev.level = 9 end
end)

local steps, player, slime, before, kills = 0, nil, nil, nil, 0
local function slime_type()
  for _, v in ipairs(assert(g.enum("cube::EntityType"))) do
    if v.name == "GREEN_SLIME" then return v.value end
  end
end

kyubu.on("sim.world_step", function()
  if not player then
    for _, c in ipairs(g.creature_list({ hostile_mask = 1 }) or {}) do
      local i = c:get()
      if i and i.hostile == 0 then player = c break end
    end
    return
  end
  steps = steps + 1
  local p = player:get()
  if not p then player = nil return end
  if steps == 800 then
    check("creature_level", ranges > 0, ranges .. " events")
    local n = 0
    for _, c in ipairs(g.creature_list() or {}) do
      local i = c:get()
      if i and i.level == 77 then n = n + 1 end
    end
    check("creature_level written", n > 0, n .. " creatures at level 77")
    check("area_level", areas > 0, areas .. " events")
    check("area_plus_levels_set", plus == true, tostring(plus))
    local a, why = g.area_plus_levels_set({ 5, 5, 6, 7 })
    check("area_plus_levels_set refuses", a == nil, why)
    check("area_plus_levels_set restores", g.area_plus_levels_set(nil) == true, "nil")
  end
  -- slimes beside the player, killed by it, until a drop has been made
  if steps >= 900 and kills < 40 and (steps - 900) % 15 == 0 then
    slime = g.creature_spawn({ type = slime_type(), hostile = 1, level = 1, behavior = "still",
      pos = { x = p.pos.x + 3 * U, y = p.pos.y, z = p.pos.z + U }, yaw = 0 })
  elseif slime and steps >= 900 and (steps - 900) % 15 == 7 then
    if kills == 0 then before = { xp = p.xp, level = p.level } end
    g.hit(player, slime, { damage = 1000000, ignore_defense = true })
    kills = kills + 1
    slime = nil
  end
  if steps == 920 then
    check("xp_reward kill", xp ~= nil and xp.victim, xp and ("level " .. xp.level) or "no event")
    if before then
      say(("player xp %s level %s before, %s level %s after one kill"):format(tostring(before.xp), tostring(before.level),
        tostring(p.xp), tostring(p.level)))
      check("xp_reward written", p.level > before.level or p.xp - before.xp == 7, p.xp - before.xp)
    end
  end
  -- a reward item at the player's feet, taken with the interact key (the client logs the payout)
  if steps == 3600 and not joined then
    local ok, why = g.world_drop_item({ type = 13, sub_type = 0, level = 5, material = 0, rarity = 0, modifier = 0 },
      p.pos.x, p.pos.y, p.pos.z)
    say("reward dropped: " .. tostring(ok) .. " " .. tostring(why))
  end
  if steps == 4200 then
    local list = {}
    for k, v in pairs(items) do list[#list + 1] = k .. " " .. v end
    -- spawn loot is rare, so this is reported, not judged
    say("item.generate sources so far: " .. table.concat(list, ", "))
    check("item.generate kill", (items.kill or 0) > 0, (items.kill or 0) .. " from " .. kills .. " kills")
    if joined then
      check("player_update", updates > 20, updates .. " updates")
      check("player_update written", p.level == 9, p.level)
      local ok, why = g.net_disconnect(12345)
      check("net_disconnect refuses", ok == nil, why)
      ok, why = g.net_disconnect(joined)
      check("net_disconnect", ok == true, why)
    end
    say(("server done: %d passed, %d failed"):format(passed, failed))
  end
end)
