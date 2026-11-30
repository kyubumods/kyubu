-- combat_event_proto, server side (single-player Cube.exe and Server.exe). Once a player is there it spawns a still slime and hits
-- it with kyubu.game.hit, one case every 50 World steps, reading and changing the combat events: "cep: case X ... ok" or "FAIL".
-- Then a slime attacks the player and the events of its hits are counted.
local U = 65536
local say = function(t) kyubu.info("cep: " .. t) end

local seen = {}          -- this case's events
local change = {}        -- what this case's handlers write
local inner = nil        -- what a creature_hit from inside combat.hit returned
local player, slime, attacker, steps, case, pending, passed, failed = nil, nil, nil, 0, 0, nil, 0, 0
local monster = { defense = 0, hit = 0, applied = 0, damage = 0, applied_damage = 0 }

local function ids(ev) return ev.attacker_id, ev.target_id end
local function ours(ev) return slime and ev.target_id == slime.id end
local function from_monster(ev) return attacker and ev.attacker_id == attacker.id and player and ev.target_id == player.id end

kyubu.on("combat.hit_defense", function(ev)
  if ours(ev) then
    seen.defense = (seen.defense or 0) + 1
    seen.before, seen.amount, seen.magic = ev.damage, ev.defense, ev.magic
    seen.handles = ev.target ~= nil and ev.attacker ~= nil and ev.target:get() ~= nil
    if change.defense then ev.defense = change.defense end
  elseif from_monster(ev) then
    monster.defense = monster.defense + 1
  end
end)

kyubu.on("combat.hit", function(ev)
  if ours(ev) then
    seen.hit = (seen.hit or 0) + 1
    seen.listed, seen.stun, seen.hit_magic, seen.attacker_id = ev.damage, ev.stun_ms, ev.magic, ev.attacker_id
    if change.damage then ev.damage = change.damage end
    if change.stun then ev.stun_ms = change.stun end
    if change.nest then
      local ok, why = kyubu.game.hit(player.c, slime.c, { damage = 1 })
      inner = tostring(ok) .. " " .. tostring(why)
    end
  elseif from_monster(ev) then
    monster.hit = monster.hit + 1
    monster.damage = monster.damage + ev.damage
  end
end)

kyubu.on("combat.hit_applied", function(ev)
  if player and slime and ev.attacker_id == player.id and not ours(ev) then
    say(("a hit of the player on %d is applied: damage %.3f"):format(ev.target_id, ev.damage))
  end
  if ours(ev) then
    seen.applied = (seen.applied or 0) + 1
    seen.applied_damage = ev.damage
    ev.damage = 100000   -- observe only: must change nothing
  elseif from_monster(ev) then
    monster.applied = monster.applied + 1
    monster.applied_damage = monster.applied_damage + ev.damage
  end
end)

local function slime_type()
  for _, v in ipairs(assert(kyubu.game.enum("cube::EntityType"))) do
    if v.name == "GREEN_SLIME" then return v.value end
  end
  error("no GREEN_SLIME")
end

local function spawn(behavior, dx)
  local p = player.c:get()
  local c, why = kyubu.game.creature_spawn({ type = slime_type(), hostile = 1, level = 1, behavior = behavior,
    pos = { x = p.pos.x + math.floor(dx * U), y = p.pos.y, z = p.pos.z + U }, yaw = 0 })
  if not c then say("FAIL no slime: " .. tostring(why)) return end
  return c
end

local function near(a, b) return a and b and math.abs(a - b) <= 0.01 + math.abs(b) * 1e-4 end

local D = 200
local cases = {
  { name = "baseline", hit = { damage = D },
    check = function(r) return r.defense == 1 and near(r.before, D) and r.amount > 0 and near(r.listed, math.max(D - r.amount, 0))
      and near(r.drop, r.listed) and r.applied == 1 and near(r.applied_damage, r.listed) and r.handles end },
  { name = "defense_written_0", hit = { damage = D }, change = { defense = 0 },
    check = function(r) return r.defense == 1 and near(r.listed, D) and near(r.drop, D) end },
  { name = "ignore_defense", hit = { damage = D, ignore_defense = true },
    check = function(r) return r.defense == nil and near(r.listed, D) and near(r.drop, D) end },
  { name = "damage_and_stun_written", hit = { damage = D, ignore_defense = true, stun_ms = 100 }, change = { damage = 5, stun = 700 },
    check = function(r) return near(r.listed, D) and r.stun == 100 and near(r.drop, 5) and near(r.applied_damage, 5)
      and r.stun_left == 700 end },
  { name = "magic", hit = { damage = D, magic = true },
    check = function(r) return r.defense == 1 and r.magic == true and r.hit_magic == true and near(r.drop, math.max(D - r.amount, 0)) end },
  { name = "nested_hit_refused", hit = { damage = D, ignore_defense = true }, change = { nest = true },
    check = function(r) return r.hit == 1 and near(r.drop, D) and inner ~= nil and inner:find("combat event") ~= nil end },
  { name = "no_attacker", no_attacker = true, hit = { damage = D },
    check = function(r) return r.defense == nil and r.hit == 1 and r.attacker_id == 0 and near(r.drop, r.listed) end },
}

local function run(k)
  seen, change, inner = {}, k.change or {}, nil
  slime.c:set_state({ stun_ms = 0, hp = slime.c:get().max_hp })   -- full again: the cases together would kill it
  local hp = slime.c:state().hp
  local landed, why = kyubu.game.hit((not k.no_attacker) and player.c or nil, slime.c, k.hit)
  local s = slime.c:state()
  seen.drop, seen.stun_left = hp - s.hp, s.stun_ms
  local i = slime.c:get()
  say(("%s: slime hp %.3f to %.3f of %s (multiplier %s)"):format(k.name, hp, s.hp, tostring(i and i.max_hp), tostring(i and i.hp_multiplier)))
  local ok = landed == true and k.check(seen)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("case %s %s: landed %s (%s), defense events %s, before %s, taken %s, listed %s, drop %.3f, applied %s of %s, stun %s, inner %s"):format(
    k.name, ok and "ok" or "FAIL", tostring(landed), tostring(why), tostring(seen.defense), tostring(seen.before), tostring(seen.amount),
    tostring(seen.listed), seen.drop, tostring(seen.applied), tostring(seen.applied_damage), tostring(seen.stun_left), tostring(inner)))
end

kyubu.on("sim.world_step", function()
  if not player then
    for _, c in ipairs(kyubu.game.creature_list and kyubu.game.creature_list() or {}) do
      local i = c:get()
      if i and i.hostile == 0 then player = { c = c, id = i.id } break end
    end
    if not player then return end
    say("player " .. player.id)
  end
  steps = steps + 1
  if steps == 100 then
    local c = spawn("still", 4)
    if c then
      slime = { c = c, id = c:get().id }
      local ok1, w1 = kyubu.game.creature_hp_multiplier_set(c, 1000)
      local ok2, w2 = c:set_state({ hp = 20000 })
      say(("slime %d, hp multiplier %s %s, hp write %s %s, hp %.1f"):format(slime.id, tostring(ok1), tostring(w1), tostring(ok2),
        tostring(w2), c:state().hp))
    end
  end
  if slime and steps >= 150 and case < #cases and (steps - 150) % 50 == 0 then
    case = case + 1
    run(cases[case])
    if case == #cases then say(("cases done: %d passed, %d failed"):format(passed, failed)) end
  end
  if case == #cases and steps == 600 then
    local c = spawn("monster", 1)
    if c then
      attacker = { c = c, id = c:get().id }
      say("attacker " .. attacker.id)
    end
  end
  if attacker and not pending and monster.applied >= 3 then pending = steps + 5 end
  if pending and steps == pending then
    say(("monster hits on the player: %d defense, %d hit (%.3f), %d applied (%.3f) %s"):format(monster.defense, monster.hit,
      monster.damage, monster.applied, monster.applied_damage,
      (monster.hit == monster.applied and monster.hit == monster.defense) and "ok" or "FAIL"))
  end
end)
