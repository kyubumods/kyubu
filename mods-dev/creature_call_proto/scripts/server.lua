-- creature_call_proto, server side (single-player Cube.exe). Once a player is there it spawns two still slimes and calls the 1.6
-- creature API on them: "cc: <name> ok" or "cc: <name> FAIL", then "cc: server done". At the end it puts a third slime where the
-- player looks, for the name tag.
local U = 65536
local say = function(t) kyubu.info("cc: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end
local function near(a, b) return a and b and math.abs(a - b) <= 0.01 + math.abs(b) * 1e-3 end

local player, a, b, look, ahead, steps = nil, nil, nil, nil, nil, 0
local g = kyubu.game

local function slime_type()
  for _, v in ipairs(assert(g.enum("cube::EntityType"))) do
    if v.name == "GREEN_SLIME" then return v.value end
  end
  error("no GREEN_SLIME")
end

local function spawn(pos)
  local c, why = g.creature_spawn({ type = slime_type(), hostile = 1, level = 1, behavior = "still", pos = pos, yaw = 0 })
  if not c then say("FAIL no slime: " .. tostring(why)) return end
  return c
end

local function beside(dx)
  local p = player:get()
  return { x = p.pos.x + math.floor(dx * U), y = p.pos.y, z = p.pos.z + U }
end

local function has(list, id)
  for _, c in ipairs(list or {}) do
    local i = c:get()
    if i and i.id == id then return true end
  end
  return false
end

local function entry(list, id)
  for _, t in ipairs(list or {}) do
    if t.id == id then return t.value end
  end
end

local function calls()
  local p, ia, ib = player:get(), a:get(), b:get()

  local all = g.creature_list()
  local close = g.creature_list({ hostile_mask = 2, pos = p.pos, radius = 10 })
  check("list", all and has(all, p.id) and has(close, ia.id) and has(close, ib.id) and not has(close, p.id),
    ("%d creatures, %d hostile within 10"):format(all and #all or -1, close and #close or -1))

  g.creature_threat_set(a, p.id, 5)
  local set = entry(g.creature_threat_list(a), p.id)
  local on = entry(g.creature_threats_on(player, 50), ia.id)
  local erased = g.creature_threat_erase(a, p.id)
  local after = entry(g.creature_threat_list(a), p.id)
  local twice = g.creature_threat_erase(a, p.id)
  check("threat", near(set, 5) and near(on, 5) and erased == true and after == nil and not twice,
    ("set %s, on the player %s, erased %s, after %s, again %s"):format(tostring(set), tostring(on), tostring(erased), tostring(after), tostring(twice)))

  check("info", ia.max_hp > 0 and near(ia.hp_multiplier, 100) and ia.xp == 0 and ia.owner_id == 0 and ia.pet_id == 0,
    ("max_hp %s, factor %s, xp %s, owner %s, pet %s"):format(tostring(ia.max_hp), tostring(ia.hp_multiplier), tostring(ia.xp),
      tostring(ia.owner_id), tostring(ia.pet_id)))

  local base = ia.max_hp
  g.creature_hp_multiplier_set(a, 200)
  local twofold = a:get().max_hp
  g.creature_hp_multiplier_set(a, 7)
  local marked = a:get().max_hp
  g.creature_hp_multiplier_set(a, 100)
  check("hp_factor", near(twofold, base * 2), ("base %s at factor 100, factor 200 gives %s"):format(tostring(base), tostring(twofold)))
  check("max_hp_rule", near(marked, base * 7 / 100 * 3), ("factor 7 with the tripling rule gives %s of base %s"):format(tostring(marked), tostring(base)))

  local ok, why = a:set_state({ hp = 10, mp = 0.5, accel = { x = 0, y = 0, z = 0 }, roll_ms = 5000 })
  local s = a:state()
  check("state", ok == true and near(s.hp, 10) and near(s.mp, 0.5) and s.roll_ms == 5000,
    ("write %s %s, hp %s, mp %s, roll %s, riding %s"):format(tostring(ok), tostring(why), tostring(s.hp), tostring(s.mp), tostring(s.roll_ms),
      tostring(s.riding_stamina)))

  local ok2, why2 = b:set_state({ hit_flash = 1, stealth = 0.8, body_roll = 15 })
  local t = b:state()
  check("motion_write", ok2 == true and near(t.hit_flash, 1) and near(t.stealth, 0.8) and near(t.body_roll, 15),
    ("write %s %s, flash %s, stealth %s, roll %s"):format(tostring(ok2), tostring(why2), tostring(t.hit_flash), tostring(t.stealth),
      tostring(t.body_roll)))

  local sa, sp = g.creature_stats_get(a), g.creature_stats_get(player)
  check("stats", sa and sp and sa.damage > 0 and sp.damage > 0 and sa.armor >= 0 and sp.armor > 0 and sp.resistance > 0 and sp.riding_speed == 0,
    sa and sp and ("slime %.2f/%.2f/%.2f, player %.2f/%.2f/%.2f riding %.2f"):format(sa.damage, sa.armor, sa.resistance, sp.damage, sp.armor,
      sp.resistance, sp.riding_speed))

  local pa, pp, aa = g.creature_is_enemy(player, a), g.creature_is_enemy(player, player), g.creature_is_enemy(a, b)
  check("enemy", pa == true and pp == false, ("player and slime %s, player and player %s, slime and slime %s"):format(tostring(pa),
    tostring(pp), tostring(aa)))

  local named = g.creature_name_set(a, "Probey")
  local name = g.creature_name_get(a)
  check("name", named == true and name == "Probey", ("set %s, read %s"):format(tostring(named), tostring(name)))

  local was = b:get().level
  local gave, why3 = g.creature_xp_add(b, 5000)
  local now = b:get()
  check("slime_xp", gave == true and now.level > was, ("%s %s: level %d to %d, xp %d"):format(tostring(gave), tostring(why3), was, now.level, now.xp))

  local weapon = g.creature_equipment_get(player, 7)
  check("equipment", weapon ~= nil and weapon.type == 3, weapon and ("slot 7: type %s sub_type %s level %s"):format(tostring(weapon.type),
    tostring(weapon.sub_type), tostring(weapon.level)))
end

kyubu.on("sim.world_step", function()
  if not player then
    for _, c in ipairs(g.creature_list() or {}) do
      local i = c:get()
      if i and i.hostile == 0 then player = c break end
    end
    if not player then return end
    say("player " .. player:get().id)
  end
  steps = steps + 1
  if steps == 100 then
    a, b = spawn(beside(4)), spawn(beside(-4))
  end
  if steps == 250 and a and b then calls() end
  if steps == 290 and a and b then
    local s, t = a:state(), b:state()
    check("contact", (s.on_ground or s.in_water) and s.climbing == false and s.gliding == false,
      ("ground %s, water %s, wall %s"):format(tostring(s.on_ground), tostring(s.in_water), tostring(s.at_wall)))
    check("motion_run", t.hit_flash < 0.9 and t.stealth < 0.8 and s.roll_ms < 5000,
      ("after 40 steps: flash %s, stealth %s, roll %s, lean %s"):format(tostring(t.hit_flash), tostring(t.stealth), tostring(s.roll_ms),
        tostring(t.body_roll)))
    say(("server done: %d passed, %d failed"):format(passed, failed))
  end
  -- From step 600 a third slime is held 6 blocks ahead at eye height, on the crosshair, so the game shows its name tag.
  if steps >= 600 then
    local p, s = player:get(), player:state()
    local h = math.sqrt(s.aim.x * s.aim.x + s.aim.y * s.aim.y)
    if h < 0.1 and not ahead then return end
    ahead = ahead or { x = p.pos.x + math.floor(s.aim.x / h * 6 * U), y = p.pos.y + math.floor(s.aim.y / h * 6 * U), z = p.pos.z + U }
    if not look then
      look = spawn(ahead)
      if look then say(("look slime %d"):format(look:get().id)) end
    else
      look:set_state({ pos = ahead, velocity = { x = 0, y = 0, z = 0 } })
    end
  end
end)
