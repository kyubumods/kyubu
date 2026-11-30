-- pet_build_proto, server side (probe pet-stats-0720): spawns still hostile creatures near the player for the
-- companion to fight (kyubu.game.creature_spawn is server side only) and logs each one's hp whenever it changes, so that the hits of a Dragon
-- pet and a wolf pet on the same target can be compared. They stand still, and the server side makes the owner hit the first one for 1 every
-- 50 world steps (a companion fights what its owner fights); the fight ends when all are gone or 25 s (wall clock) after the spawn.
local U = 65536
local slimes = {}   -- creature object -> { id =, hp =, born = seconds }
local clock = 0
local batch = 0
local deadline
local owner_id, steps = nil, 0
local back   -- the connection that asked, to tell it when the fight is over
local boss_hit_id   -- pet_build_proto:hitboss: the id of a creature (the boss) the owner hits now and then
local boss_hit_damage = 1

kyubu.channel.register("pet_build_proto:hitboss", function(conn, m)
  owner_id = m.owner
  boss_hit_id = m.id ~= 0 and m.id or nil
  boss_hit_damage = tonumber(m.damage) or 1
  kyubu.info(("pbps: the owner hits creature %s now and then for %s"):format(tostring(boss_hit_id), tostring(boss_hit_damage)))
end)

kyubu.channel.register("pet_build_proto:slime", function(conn, m)
  back = conn
  owner_id = m.owner
  batch = batch + 1
  deadline = os.time() + 25
  for i = 1, m.count do
    local c, why = kyubu.game.creature_spawn({
      type = m.race, hostile = 1, level = m.level, behavior = "still",
      pos = { x = m.x + (i - 2) * 3 * U, y = m.y + 6 * U, z = m.z }, yaw = 0 })
    if not c then
      kyubu.warn("pbps: spawn failed: " .. tostring(why))
    else
      local info = c:get()
      slimes[c] = { id = info.id, hp = info.hp, born = os.clock() }
      kyubu.info(("pbps: slime %d spawned: entity %d level %d hp %.3f at %.1f %.1f %.1f"):format(info.id, m.race, m.level, info.hp,
        info.pos.x / U, info.pos.y / U, info.pos.z / U))
    end
  end
end)

kyubu.on("sim.tick", function()
  clock = os.clock()
  local live = 0
  if deadline and os.time() >= deadline then
    deadline = nil
    kyubu.info(("pbps: fight over (batch %d): deadline"):format(batch))
    if back then kyubu.channel.send("pet_build_proto:fightend", back, {}) end
  end
  for c, s in pairs(slimes) do
    if c:valid() then
      local info = c:get()
      live = live + 1
      if info.hp ~= s.hp then
        kyubu.info(("pbps: slime %d hp %.3f -> %.3f (hit %.3f) at +%.2f s"):format(s.id, s.hp, info.hp, s.hp - info.hp, clock - s.born))
        s.hp = info.hp
      end
    else
      kyubu.info(("pbps: slime %d gone at +%.2f s (last hp %.3f)"):format(s.id, clock - s.born, s.hp))
      slimes[c] = nil
      if next(slimes) == nil then
        deadline = nil
        kyubu.info(("pbps: all slimes gone (batch %d)"):format(batch))
        kyubu.info(("pbps: fight over (batch %d): all gone"):format(batch))
        if back then kyubu.channel.send("pet_build_proto:fightend", back, {}) end
      end
    end
  end
end)
kyubu.info("pbps: ready")

-- Probe pet-rooted-0720: a rooted companion. The client sends pet_build_proto:rooted {what =, label =, pet =, owner =, x, y, z (the owner's
-- position), dx, n, set}; every job runs inside sim.world_step (the move and the hits need a step) and logs "pbpr: <label> done" at its end.
--   flags    set the rooted flag (set 1 or 0), log the flags the loader reads back
--   getflags log the flags only
--   hold     write the pet's position once, dx blocks east and dy north of the owner, then watch it for n steps (does it stay, or run back?)
--   walk     write the pet's position every step, 0.15 blocks further east, from dx blocks east of the owner for n steps; at each step read it
--            first, so the read is what the game's own move step left of the previous write
--   killhit  hit the pet for 1e6 (no attacker): a death by a hit, not by an hp write
--   hurthit  hit the pet (no attacker) for its hp above `set`, so its own side lowers it: the regeneration test on a server
--   petkill  the owner hits the first live slime for 1, then the pet hits it for 1e6: a kill by the pet
local job
local function rlog(fmt, ...) kyubu.info("pbpr: " .. fmt:format(...)) end
local function pos_blocks(c) local p = c:get().pos return p.x / U, p.y / U, p.z / U end
local function flags_text(c)
  local f = c:get().flags or {}
  local t = {}
  for k, v in pairs(f) do if v then t[#t + 1] = k end end
  table.sort(t)
  return #t > 0 and table.concat(t, ",") or "none"
end

kyubu.channel.register("pet_build_proto:unseen", function(_, m)
  local c, why = kyubu.game.creature_find(m.id)
  if not c then rlog("unseen %s FAILED: no creature (%s)", m.label, tostring(why)) return end
  local ok, why2 = c:set_flags({ unseen = m.on })
  rlog("unseen %s: %s -> %s; flags now %s", m.label, tostring(m.on), tostring(ok or why2), flags_text(c))
end)

kyubu.channel.register("pet_build_proto:rooted", function(conn, m)
  owner_id = m.owner
  local pet, why = kyubu.game.creature_find(m.pet)
  if not pet then rlog("%s FAILED: no pet %s (%s)", m.label, tostring(m.pet), tostring(why)) return end
  if m.what == "flags" then
    local ok, why2 = pet:set_flags({ rooted = m.set == 1 })
    rlog("%s: set_flags rooted=%s -> %s; flags now %s", m.label, tostring(m.set == 1), tostring(ok or why2), flags_text(pet))
    rlog("%s done", m.label)
  elseif m.what == "getflags" then
    rlog("%s: flags %s", m.label, flags_text(pet))
    rlog("%s done", m.label)
  elseif m.what == "hold" or m.what == "walk" then
    job = { kind = m.what, label = m.label, pet = pet, n = m.n, k = 0, tx = m.x + m.dx * U, ty = m.y + (m.dy or 0) * U, tz = m.z, owner = m.owner,
            maxdxy = 0, minz = math.huge, maxz = -math.huge, lastx = nil, lasty = nil }
  elseif m.what == "target" then
    job = { kind = "target", label = m.label, pet = pet, owner = m.owner, k = 0, n = 600 }
  elseif m.what == "killhit" or m.what == "petkill" or m.what == "hurthit" then
    job = { kind = m.what, label = m.label, pet = pet, owner = m.owner, k = 0, set = m.set }
  end
end)

local function job_step()
  if not job then return end
  local j = job
  local pet = j.pet
  if not pet:valid() then rlog("%s: pet is gone", j.label) job = nil return end
  local owner = kyubu.game.creature_find(j.owner)
  if j.kind == "hold" or j.kind == "walk" then
    local px, py, pz = pos_blocks(pet)
    if j.k == 0 then
      local ok, why = pet:set_state({ pos = { x = j.tx, y = j.ty, z = j.tz } })
      rlog("%s: wrote %.2f %.2f %.2f (pet was at %.2f %.2f %.2f): %s", j.label, j.tx / U, j.ty / U, j.tz / U, px, py, pz, tostring(ok or why))
      j.lastx, j.lasty = j.tx, j.ty
    else
      if j.kind == "walk" then
        local dxy = math.max(math.abs(px - j.lastx / U), math.abs(py - j.lasty / U))
        if dxy > j.maxdxy then j.maxdxy = dxy end
        if pz < j.minz then j.minz = pz end
        if pz > j.maxz then j.maxz = pz end
        j.lastx = j.tx + j.k * 0.15 * U
        pet:set_state({ pos = { x = j.lastx, y = j.ty, z = j.tz } })
      end
      if j.k % 60 == 0 or j.k == j.n then
        local ox, oy = 0, 0
        if owner then ox, oy = pos_blocks(owner) end
        rlog("%s: step %d pet %.2f %.2f %.2f; %.2f from the written point, %.2f from the owner; hp %.1f", j.label, j.k, px, py, pz,
             math.sqrt((px - j.tx / U) ^ 2 + (py - j.ty / U) ^ 2), math.sqrt((px - ox) ^ 2 + (py - oy) ^ 2), pet:get().hp)
      end
    end
    j.k = j.k + 1
    if j.k > j.n then
      if j.kind == "walk" then rlog("%s: largest x/y gap between a written position and the next read %.4f blocks; z from %.2f to %.2f (written %.2f)", j.label, j.maxdxy, j.minz, j.maxz, j.tz / U) end
      rlog("%s done", j.label)
      job = nil
    end
  elseif j.kind == "target" then
    --: what creature_combat_target says for the pet (rooted: the game's own AI step is held), every 60 steps
    if j.k % 60 == 0 then
      local id, why = kyubu.game.creature_combat_target(pet)
      local slime = "none"
      for c, sl in pairs(slimes) do if c:valid() then slime = tostring(sl.id) break end end
      rlog("%s: step %d combat target %s (%s); first live slime %s; flags %s", j.label, j.k, tostring(id), tostring(why or "ok"), slime, flags_text(pet))
    end
    j.k = j.k + 1
    if j.k > j.n then rlog("%s done", j.label) job = nil end
  elseif j.kind == "killhit" then
    local ok, landed = kyubu.game.hit(nil, pet, { damage = 1000000 })
    rlog("%s: hit on the pet: %s %s; hp now %.2f", j.label, tostring(ok), tostring(landed), pet:get().hp)
    rlog("%s done", j.label)
    job = nil
  elseif j.kind == "hurthit" then
    local before = pet:get().hp
    local ok, landed = kyubu.game.hit(nil, pet, { damage = math.max(0, before - (j.set or 0)) })
    rlog("%s: hit on the pet for %.1f: %s %s; hp %.2f -> %.2f", j.label, before - (j.set or 0), tostring(ok), tostring(landed), before, pet:get().hp)
    rlog("%s done", j.label)
    job = nil
  elseif j.kind == "petkill" then
    for c, s in pairs(slimes) do
      if c:valid() then
        local o1 = owner and kyubu.game.hit(owner, c, { damage = 1 })
        local ok, landed = kyubu.game.hit(pet, c, { damage = 1000000 })
        rlog("%s: owner hit %s; pet hit on slime %d: %s %s", j.label, tostring(o1), s.id, tostring(ok), tostring(landed))
        break
      end
    end
    rlog("%s done", j.label)
    job = nil
  end
end

-- the owner hits the first live slime now and then, so that the companion has a target
kyubu.on("lifecycle.register", function()
  kyubu.on("sim.world_step", function()
    job_step()
    steps = steps + 1
    if steps % 50 ~= 0 or not owner_id then return end
    local owner = kyubu.game.creature_find(owner_id)
    if not owner then return end
    if boss_hit_id then   -- the boss fight probe: the owner hits that creature for 1 so that the companion has it as its target
      local b = kyubu.game.creature_find(boss_hit_id)
      if b and b:valid() then
        local ok = kyubu.game.hit(owner, b, { damage = boss_hit_damage })
        kyubu.info(("pbps: owner hit on creature %d: %s"):format(boss_hit_id, tostring(ok)))
      end
      return
    end
    for c, s in pairs(slimes) do
      if c:valid() then
        local ok = kyubu.game.hit(owner, c, { damage = 1 })
        kyubu.info(("pbps: owner hit on slime %d: %s"):format(s.id, tostring(ok)))
        return
      end
    end
  end)
end)

-- Probe pet-despawn-0720: the despawn distance of a mod's still creature. The client sends pet_build_proto:far {what = spawn|check,
-- label, x, y, z (the player's position)}. The slime is not fought by anyone (no owner hit), so only the distance rule can remove it.
local far
kyubu.channel.register("pet_build_proto:far", function(conn, m)
  if m.what == "spawn" then
    local c, why = kyubu.game.creature_spawn({
      type = 38, hostile = 1, level = 1, behavior = "still",
      pos = { x = m.x, y = m.y + 6 * U, z = m.z }, yaw = 0 })
    if not c then kyubu.warn("pbpf: spawn failed: " .. tostring(why)) return end
    far = { c = c, id = c:get().id }
    kyubu.info(("pbpf: %s: far slime %d spawned at %.1f %.1f %.1f"):format(m.label, far.id, m.x / U, (m.y + 6 * U) / U, m.z / U))
  else
    local alive = far and far.c:valid()
    kyubu.info(("pbpf: %s: far slime %s %s"):format(m.label, far and far.id or "none", alive and "still in the World" or "GONE"))
  end
  kyubu.info(("pbpf: %s done"):format(m.label))
end)

-- Probe pet-item-read: the server side's copy of the player's pet slot, read with creature_pet_item_get
kyubu.channel.register("pet_build_proto:read", function(_, m)
  local c = kyubu.game.creature_find(m.id)
  local t, why = c and kyubu.game.creature_pet_item_get(c)
  if not t then kyubu.info(("pbps: %s: server creature_pet_item_get -> nil %s"):format(m.label, tostring(why))) return end
  kyubu.info(("pbps: %s: server pet_item type %d sub %d rarity %d material %d modifier %d level %d"):format(m.label, t.type, t.sub_type, t.rarity, t.material, t.modifier, t.level))
end)

-- Probe pet-built: creature.pet_built. Each event is logged with the pet, its owner and the item; the handler sets the rooted flag
-- (a write at the event must stand), and notes the flags and the hit box it can read in the handler and again 30 steps later.
local built = 0
local later = {}
kyubu.on("lifecycle.register", function()
  kyubu.on("creature.pet_built", function(ev)
    built = built + 1
    local pet = ev.creature
    local it = ev.item
    local g = pet:get()
    local bx = pet:state().box
    kyubu.info(("pbpb: built %d: pet %d owner %d (handle %s) item type %d sub %d material %d modifier %d level %d; hp %.2f; box %.2f %.2f %.2f"):format(
      built, ev.creature_id, ev.owner_id, tostring(ev.owner ~= nil), it.type, it.sub_type, it.material, it.modifier, it.level, g.hp, bx.x, bx.y, bx.z))
    local ok, why = pet:set_flags({ rooted = true })
    kyubu.info(("pbpb: built %d: set_flags rooted -> %s; flags %s"):format(built, tostring(ok or why), flags_text(pet)))
    later[#later + 1] = { n = built, pet = pet, due = steps + 30 }
  end)
  kyubu.on("sim.world_step", function()
    for i = #later, 1, -1 do
      local l = later[i]
      if steps >= l.due then
        if l.pet:valid() then kyubu.info(("pbpb: built %d: 30 steps later flags %s"):format(l.n, flags_text(l.pet)))
        else kyubu.info(("pbpb: built %d: 30 steps later the pet is gone"):format(l.n)) end
        table.remove(later, i)
      end
    end
  end)
end)
