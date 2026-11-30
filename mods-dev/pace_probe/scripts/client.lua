-- pace_probe, client side (single-player). Counted in World steps (about 10 ms of game time each), so no machine speed matters.
-- Sleeps for 100 steps, then (awake) measures idle regen, hits a monster so it holds the player, measures while "chased", kills it
-- without a hit and measures before and after the delay. Then sleeps across 04:00 twice, and once in a bed.
-- Rates: the day clock per ms of World clock, and health per second as a share of the health the player was set below.
local ffi = require("ffi")
local MODE, HP, DAY_TIME, CLOCK = 0x68, 0x16C, 0x80015C, 0x8000BC
local SLEEP = 0x54
local steps, monster_id, full, window = 0, nil, nil, nil

kyubu.channel.register("pace_probe:spawned", function(_, m) monster_id = m.id end)

-- The monster's cube::Creature, found by its id in cube::World.creatures (World+4: a std::map, node left +0, parent +4, right +8,
-- isnil +0xD, key +0x10, value +0x18), for its death without a hit.
local monster_address
local function find_creature(node, id)
  if ffi.cast("uint8_t*", node + 0xD)[0] ~= 0 then return nil end
  if tonumber(ffi.cast("int64_t*", node + 0x10)[0]) == id then return ffi.cast("uint8_t**", node + 0x18)[0] end
  return find_creature(ffi.cast("uint8_t**", node)[0], id) or find_creature(ffi.cast("uint8_t**", node + 8)[0], id)
end

local HOUR = 3600000
local function clock_text(world)
  local t = ffi.cast("int32_t*", world + DAY_TIME)[0]
  return ("%02d:%02d:%02d"):format(math.floor(t / HOUR), math.floor(t / 60000) % 60, math.floor(t / 1000) % 60)
end

-- Turns the next static object the World steps into a bed (type 19) under the player, with the player as its occupant.
local BED = 19
local bed = {}
kyubu.on("lifecycle.register", function()
  kyubu.hook_mid("pace_probe:object_step_site", function(ctx)
    local me = bed.wanted
    if not me then return end
    bed.wanted = nil
    bed.object = ffi.cast("uint8_t*", ctx.edi)
    ffi.cast("int32_t*", bed.object)[0] = BED
    ffi.copy(bed.object + 8, me + 0x10, 24)
    local size = ffi.cast("float*", bed.object + 0x24)
    size[0], size[1], size[2] = 1, 1, 0.5
    ffi.copy(bed.object + 0x40, me + 8, 8)
  end)
end)

local function player_address(world) return ffi.cast("uint8_t**", world + 0xB8)[0] end

local function open(label, world, hp)
  window = { label = label, hp = hp, time = ffi.cast("int32_t*", world + DAY_TIME)[0], clock = ffi.cast("int32_t*", world + CLOCK)[0] }
end

local function close(world, hp)
  local dt = ffi.cast("int32_t*", world + CLOCK)[0] - window.clock
  local dtime = ffi.cast("int32_t*", world + DAY_TIME)[0] - window.time
  kyubu.info(("pace_probe: %s: day clock x%.2f, health %.4f of max per second (%d ms)"):format(window.label, dtime / dt,
    (hp - window.hp) / full / (dt / 1000), dt))
  window = nil
end

kyubu.on("sim.world_step", function(ev)
  local world = ffi.cast("uint8_t*", ev.world)
  local me = player_address(world)
  if me == nil then return end
  local player = kyubu.game.creature_player()
  local info = player and player:get()
  if not info then return end
  local hp = ffi.cast("float*", me + HP)
  local mode = me + MODE
  steps = steps + 1
  if steps == 50 then
    full = hp[0]
    kyubu.info(("pace_probe: full health %.2f"):format(full))
    kyubu.channel.send("pace_probe:spawn", kyubu.channel.SERVER, { x = info.pos.x, y = info.pos.y, z = info.pos.z })
  elseif steps == 100 then
    mode[0] = SLEEP
    hp[0] = full * 0.1
  elseif steps == 110 then
    open("sleeping", world, hp[0])
  elseif steps == 160 then
    kyubu.info(("pace_probe: mode while sleeping %d"):format(mode[0]))
    close(world, hp[0])
    mode[0] = 0
  elseif steps == 2200 then
    hp[0] = full * 0.3
    open("idle", world, hp[0])
  elseif steps == 2300 then
    close(world, hp[0])
    -- Hit the monster: the game puts the player in its threat map, and a "still" creature never gives it up.
    local monster = monster_id and kyubu.game.creature_find(monster_id)
    if not monster then
      kyubu.error("pace_probe: no monster to hit")
      return
    end
    local landed = kyubu.game.hit(player, monster, { damage = 1 })
    kyubu.info("pace_probe: hit on the monster landed " .. tostring(landed))
    hp[0] = full * 0.3
  elseif steps == 2310 then
    open("just after a hit dealt", world, hp[0])
  elseif steps == 2410 then
    close(world, hp[0])
  elseif steps == 4800 then
    open("25 s after the hit, still chased", world, hp[0])
  elseif steps == 4900 then
    close(world, hp[0])
    kyubu.info("pace_probe: looking for monster id " .. tostring(monster_id))
    local head = ffi.cast("uint8_t**", world + 4)[0]
    monster_address = find_creature(ffi.cast("uint8_t**", head + 4)[0], tonumber(monster_id))
    if monster_address then
      ffi.cast("float*", monster_address + HP)[0] = 0
      kyubu.info("pace_probe: the chaser is dead, with no hit")
    else
      kyubu.error("pace_probe: the monster's address was not seen")
    end
  elseif steps == 5900 then
    open("10 s after the fight", world, hp[0])
  elseif steps == 6000 then
    close(world, hp[0])
  elseif steps == 7100 then
    open("22 s after the fight", world, hp[0])
  elseif steps == 7200 then
    close(world, hp[0])
  -- The 04:00 wake: asleep a little before it, then asleep again just after (kept), then a little before it once more.
  elseif steps == 7300 or steps == 7600 then
    mode[0] = SLEEP
    ffi.cast("int32_t*", world + DAY_TIME)[0] = 4 * HOUR - 300000
    kyubu.info("pace_probe: asleep at " .. clock_text(world))
  elseif steps == 7400 or steps == 7700 then
    kyubu.info(("pace_probe: mode %d at %s"):format(mode[0], clock_text(world)))
    if steps == 7400 then mode[0] = SLEEP end
  elseif steps == 7500 then
    kyubu.info(("pace_probe: slept again: mode %d at %s"):format(mode[0], clock_text(world)))
    mode[0] = 0
  elseif steps == 7800 then
    mode[0] = 0
    bed.wanted = me
  -- A real bed: the game's own object step holds its occupant asleep.
  elseif steps == 7850 then
    kyubu.info(("pace_probe: in the bed: mode %d, occupied %s"):format(mode[0], tostring(bed.object ~= nil and ffi.cast("uint32_t*", bed.object + 0x40)[0] ~= 0)))
    ffi.cast("int32_t*", world + DAY_TIME)[0] = 4 * HOUR - 300000
  elseif steps == 7950 then
    kyubu.info(("pace_probe: bed at %s: mode %d, occupied %s"):format(clock_text(world), mode[0],
      tostring(ffi.cast("uint32_t*", bed.object + 0x40)[0] ~= 0)))
    kyubu.info("pace_probe: done")
  end
end)
