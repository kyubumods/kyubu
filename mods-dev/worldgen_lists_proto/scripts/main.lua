-- worldgen_lists_proto: worldgen_object_add, worldgen_light_add and worldgen_spawn_add in
-- the game. In each generated zone the handler finds the ground of column (120, 120) of the zone, adds a chest (type 10) standing
-- on it, a lit yellow torch (plant 54) two blocks over it, and a level 7 skeleton (+2, dungeon flag 0x1000) beside it, and checks
-- the refusals: a chest one column west of the zone, a torch one column south. On the server side, after generation, on the game thread (sim.tick), looks up every
-- skeleton by the id the call returned once the game has made it (a player within the spawn's radius), and checks its type,
-- level and hostile type. It calls worldgen_object_add from sim.tick too, which must be refused with KY_E_PHASE.
local side = kyubu.side
local game = kyubu.game
local B = 65536
local SKELETON, LEVEL = 17, 7
local WANT = 5               -- skeletons found before the verdict

local ids, order = {}, {}    -- id -> {key, found}
local events, objects_ok, lights_ok, spawns_ok, refused_ok, bad = 0, 0, 0, 0, 0, 0
local found, wrong = 0, 0
local phase_checked, verdict = false, false

local function on_zone(ev)
  events = events + 1
  local x0, y0 = ev.zone_x * 256, ev.zone_y * 256
  local cx, cy = x0 + 120, y0 + 120
  local top = nil
  for z = 300, -60, -1 do
    local t = game.worldgen_block_get(cx, cy, z)
    if t and t % 32 ~= 0 and t % 32 ~= 2 then top = z + 1; break end
  end
  top = top or 100
  local function at(bx, by, bz) return {bx * B + B / 2, by * B + B / 2, bz * B} end
  local index, why = game.worldgen_object_add{type = 10, pos = at(cx, cy, top), box = {1, 1, 1}, state = 1}
  if index then objects_ok = objects_ok + 1 end
  local lit, lwhy = game.worldgen_light_add{type = 54, pos = at(cx + 1, cy, top + 2), color = {0.8, 0.7, 0.2}}
  if lit then lights_ok = lights_ok + 1 end
  local id, swhy = game.worldgen_spawn_add{type = SKELETON, level = LEVEL, pos = at(cx + 3, cy, top), radius = 600,
                                           flags = 0x1000, power_base = 2}
  if id then
    spawns_ok = spawns_ok + 1
    local key = ev.zone_x .. " " .. ev.zone_y
    if not ids[id] then order[#order + 1] = id end
    ids[id] = {key = key, found = false}
  end
  -- refusals: a chest one column west of the zone, a torch one column south of it
  local r1, w1 = game.worldgen_object_add{type = 10, pos = at(x0 - 1, cy, top), box = {1, 1, 1}}
  local r2, w2 = game.worldgen_light_add{type = 54, pos = at(cx, y0 - 1, top)}
  if r1 == nil and w1 == "outside" and r2 == nil and w2 == "outside" then refused_ok = refused_ok + 1 end
  local good = index ~= nil and lit ~= nil and (id ~= nil or side ~= "server")
  if not good then bad = bad + 1 end
  if events <= 3 or not good then
    kyubu.info(("worldgen_lists: %s: zone %d %d ground %d: chest %s %s, torch %s %s, skeleton %s %s; west chest %s %s, south torch %s %s")
      :format(side, ev.zone_x, ev.zone_y, top, tostring(index), tostring(why), tostring(lit), tostring(lwhy), tostring(id),
              tostring(swhy), tostring(r1), tostring(w1), tostring(r2), tostring(w2)))
  end
end

local function on_tick()
  if not phase_checked then
    phase_checked = true
    local r, why = game.worldgen_object_add{type = 10, pos = {0, 0, 0}, box = {1, 1, 1}}
    kyubu.info(("worldgen_lists: %s: worldgen_object_add outside the event: %s %s"):format(side, tostring(r), tostring(why)))
  end
  if verdict then return end
  for _, id in ipairs(order) do
    local e = ids[id]
    if not e.found then
      local c = game.creature_find(id)
      if c then
        e.found = true
        found = found + 1
        local info = c:get()
        local okc = info and info.type == SKELETON and info.level == LEVEL and info.hostile == 1
        if not okc then wrong = wrong + 1 end
        if found <= 3 or not okc then
          kyubu.info(("worldgen_lists: %s: skeleton %.0f of zone %s made: type %s level %s hostile %s"):format(side, id, e.key,
            tostring(info and info.type), tostring(info and info.level), tostring(info and info.hostile)))
        end
      end
    end
  end
  if found >= WANT then
    verdict = true
    kyubu.info(("worldgen_lists: %s: %d skeletons found, %d wrong; events %d, chests %d, torches %d, spawns %d, refusals right %d, bad %d")
      :format(side, found, wrong, events, objects_ok, lights_ok, spawns_ok, refused_ok, bad))
  end
end

kyubu.on("worldgen.zone", function(ev)
  local okc, e = pcall(on_zone, ev)
  if not okc then kyubu.info("worldgen_lists: " .. side .. ": error " .. tostring(e)) end
end)

if side == "server" then
  kyubu.on("sim.tick", function()
    local okc, e = pcall(on_tick)
    if not okc then kyubu.info("worldgen_lists: " .. side .. ": error " .. tostring(e)) end
  end)
end
kyubu.info(("worldgen_lists: %s: subscribed"):format(side))
