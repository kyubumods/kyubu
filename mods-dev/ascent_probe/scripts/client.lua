-- ascent_probe, client side (single-player): asks for the creatures, then hits with fixed numbers inside World steps.
-- Everything is counted in World steps, so the run does not depend on how fast the machine is.
local steps, ids, asked, done = 0, nil, false, false
local hit_step, hit_targets = nil, {}

kyubu.channel.register("ascent_probe:spawned", function(_, m) ids = m end)

local function hit(label, attacker, target, damage, stun_ms)
  local before = target:get().hp
  local landed, why = kyubu.game.hit(attacker, target, { damage = damage, stun_ms = stun_ms })
  local info = target:get()
  local state = kyubu.game.creature_state_get(target)
  kyubu.info(("ascent_probe: hit %s: landed %s%s, damage dealt %.3f, stun left %d"):format(label, tostring(landed),
    why and (" (" .. tostring(why) .. ")") or "", info and before - info.hp or -1, state and state.stun_ms or -1))
end

-- The roll test: an attacker, then the player's roll time held at a value for 600 World steps each (0: no roll, the control). 100 ms left is 500 ms into the roll;
-- 300 ms left is inside every difficulty's window. A hit that counts lowers the hp, which is put back.
local ffi = require("ffi")
local ROLL_TIME, HP = 0x128, 0x16C
local holds, phase, count, hits, me, full = { 0, 100, 300 }, 0, 0, 0, nil, nil
kyubu.on("lifecycle.register", function()
  kyubu.hook_mid("cube::World::abilityDispatchSite", function(ctx)
    local c = ctx.eax
    if c ~= 0 and ffi.cast("uint32_t*", c + 0x64)[0] == 109 then ffi.cast("float*", c + 0x178)[0] = 2500 end
    if c == 0 or ffi.cast("uint8_t*", c + 0x60)[0] ~= 0 then return end
    me = c
    if phase >= 1 and phase <= #holds then ffi.cast("int32_t*", c + ROLL_TIME)[0] = holds[phase] end
  end)
end)

function roll_step()
  if not me or phase > #holds then return end
  local hp = ffi.cast("float*", me + HP)
  if phase == 0 then
    local p = kyubu.game.creature_player():get()
    full = hp[0]
    kyubu.channel.send("ascent_probe:attack", kyubu.channel.SERVER, { x = p.pos.x, y = p.pos.y, z = p.pos.z })
    phase = 1
    return
  end
  count = count + 1
  if hp[0] < full - 0.01 then hits = hits + 1 end
  hp[0] = full
  if count == 600 then
    kyubu.info(("ascent_probe: roll time held at %d ms: %d hits counted"):format(holds[phase], hits))
    phase, count, hits = phase + 1, 0, 0
    if phase > #holds then
      kyubu.channel.send("ascent_probe:natural", kyubu.channel.SERVER, {})
      kyubu.info("ascent_probe: roll done")
    end
  end
end

kyubu.on("sim.world_step", function()
  -- Ascent shortens a stun at the World step after the hit: read it again then (a step is 20 ms)
  if hit_step then
    hit_step = hit_step + 1
    if hit_step == 5 then
      -- both were hit in one step with 3000 ms, so the difference does not depend on the step lengths
      local left = {}
      for i, c in ipairs(hit_targets) do
        local state = kyubu.game.creature_state_get(c)
        left[i] = state and state.stun_ms or -1
      end
      kyubu.info(("ascent_probe: stun left after 5 steps: monster %d, animal %d, the monster's %d ms shorter"):format(
        left[1], left[2], left[2] - left[1]))
      hit_step = nil
    end
  end
  if done then roll_step() return end
  local player = kyubu.game.creature_player()
  if not player then return end
  local info = player:get()
  if not info then return end
  steps = steps + 1
  if steps == 50 and not asked then
    asked = true
    kyubu.channel.send("ascent_probe:spawn", kyubu.channel.SERVER, { x = info.pos.x, y = info.pos.y, z = info.pos.z })
    return
  end
  if steps < 200 or not ids then return end
  done = true
  local monster = kyubu.game.creature_find(ids.monster)
  local animal = kyubu.game.creature_find(ids.animal)
  local pet = kyubu.game.creature_find(ids.pet)
  if not (monster and animal and pet) then
    kyubu.error("ascent_probe: a spawned creature is gone")
    return
  end
  kyubu.info(("ascent_probe: player max hp %.2f"):format(info.hp))
  hit("monster on player", monster, player, 10, 0)
  hit("monster on pet", monster, pet, 10, 0)
  hit("player on monster", player, monster, 1, 3000)
  hit("pet on animal", pet, animal, 1, 3000)
  hit_step, hit_targets = 0, { monster, animal }
  kyubu.info("ascent_probe: done")
end)
