-- worldgen_blocks_proto: the block calls of worldgen.zone in the game.
-- In each generated zone the handler finds the ground of column (100, 100) of the zone with worldgen_block_get, stamps a 4 x 4 x 4
-- cube of one colour 8 blocks above it (worldgen_stamp, interior), reads the 64 blocks back inside the event, writes one block one
-- column outside the zone (worldgen_block_set: must be refused) and fills a 4-block bar across the zone's west border (2 written, 2
-- clipped). After generation, on the game thread (sim.tick), it reads every stamped cube back with world_block once the zone is
-- loaded, and checks that the blocks outside the zone were not written (where that zone is loaded). It also calls
-- worldgen_block_set from sim.tick, which must be refused with KY_E_PHASE.
local side = kyubu.side
local game = kyubu.game
local R, G, B, TYPE = 17, 34, 51, 1            -- the cube's colour and kind; written with the interior bit (0x41)
local WANT = 20                                 -- zones checked after generation before the verdict

local zones = {}       -- key -> {x, y, z (the cube's lowest corner), ox (the outside column), done}
local order = {}
local events, bad_event, refused_outside, fill_ok = 0, 0, 0, 0
local checked, ok, bad, outside_clean, outside_written, outside_unknown = 0, 0, 0, 0, 0, 0
local phase_checked, verdict = false, false

local function is_ours(t, r, g, b) return t == TYPE + 0x40 and r == R and g == G and b == B end

local function on_zone(ev)
  events = events + 1
  local x0, y0 = ev.zone_x * 256, ev.zone_y * 256
  local cx, cy = x0 + 100, y0 + 100
  -- the ground of the column: the first block from z 300 down that is neither air nor water
  local top = nil
  for z = 300, -60, -1 do
    local t = game.worldgen_block_get(cx, cy, z)
    if t and t % 32 ~= 0 and t % 32 ~= 2 then top = z + 1; break end
  end
  local cz = (top or 100) + 8
  local voxels = string.rep(string.char(R, G, B, TYPE), 64)
  local w, c = game.worldgen_stamp({size_x = 4, size_y = 4, size_z = 4, voxels = voxels}, cx, cy, cz, 0, {interior = true})
  local back = 0
  for z = cz, cz + 3 do
    for y = cy, cy + 3 do
      for x = cx, cx + 3 do
        local t, r, g, b = game.worldgen_block_get(x, y, z)
        if is_ours(t, r, g, b) then back = back + 1 end
      end
    end
  end
  -- one column outside the zone (west): refused, nothing written
  local s, why = game.worldgen_block_set(x0 - 1, cy, cz, TYPE + 0x40, R, G, B)
  if s == nil and why == "outside" then refused_outside = refused_outside + 1 end
  -- a bar across the west border, 2 cells in, 2 out
  local fw, fc = game.worldgen_fill(x0 - 2, cy + 6, cz, x0 + 2, cy + 7, cz + 1, TYPE + 0x40, R, G, B)
  if fw == 2 and fc == 2 then fill_ok = fill_ok + 1 end
  local good = w == 64 and c == 0 and back == 64
  if not good then bad_event = bad_event + 1 end
  local key = ev.zone_x .. " " .. ev.zone_y
  if not zones[key] then order[#order + 1] = key end
  zones[key] = {x = cx, y = cy, z = cz, ox = x0 - 1, done = false}
  if events <= 3 or not good then
    kyubu.info(("worldgen_blocks: %s: zone %s ground %s, cube at %d %d %d: stamp %s %s, read back %d of 64, outside %s %s, fill %s %s; %s")
      :format(side, key, tostring(top), cx, cy, cz, tostring(w), tostring(c), back, tostring(s), tostring(why), tostring(fw),
              tostring(fc), good and "ok" or "BAD"))
  end
end

local function check_zone(z)
  local n, unknown = 0, false
  for dz = 0, 3 do
    for dy = 0, 3 do
      for dx = 0, 3 do
        local t, r, g, b = game.world_block(z.x + dx, z.y + dy, z.z + dz)
        if t == nil then unknown = true elseif is_ours(t, r, g, b) then n = n + 1 end
      end
    end
  end
  if unknown then return false end   -- the zone is not in its region slot yet
  z.done = true
  checked = checked + 1
  if n == 64 then ok = ok + 1 else bad = bad + 1 end
  -- outside: the refused block and the 2 clipped cells of the bar, in the zone to the west
  local o = {{z.ox, z.y, z.z}, {z.ox, z.y + 6, z.z}, {z.ox - 1, z.y + 6, z.z}}
  for _, p in ipairs(o) do
    local t, r, g, b = game.world_block(p[1], p[2], p[3])
    if t == nil then outside_unknown = outside_unknown + 1
    elseif is_ours(t, r, g, b) then outside_written = outside_written + 1
    else outside_clean = outside_clean + 1 end
  end
  if checked <= 3 or n ~= 64 then
    kyubu.info(("worldgen_blocks: %s: after generation, cube at %d %d %d: %d of 64 read back"):format(side, z.x, z.y, z.z, n))
  end
  return true
end

local function on_tick()
  if not phase_checked then
    phase_checked = true
    local s, why = game.worldgen_block_set(0, 0, 0, 1, 0, 0, 0)
    kyubu.info(("worldgen_blocks: %s: worldgen_block_set outside the event: %s %s"):format(side, tostring(s), tostring(why)))
  end
  if verdict then return end
  for _, key in ipairs(order) do
    local z = zones[key]
    if not z.done then check_zone(z) end
  end
  if checked >= WANT then
    verdict = true
    kyubu.info(("worldgen_blocks: %s: %d zones checked: %d ok, %d bad; events %d, bad in the event %d, outside refused %d, fill clipped right %d; outside after generation clean %d, written %d, unknown %d")
      :format(side, checked, ok, bad, events, bad_event, refused_outside, fill_ok, outside_clean, outside_written, outside_unknown))
  end
end

kyubu.on("worldgen.zone", function(ev)
  local okc, e = pcall(on_zone, ev)
  if not okc then kyubu.info("worldgen_blocks: " .. side .. ": error " .. tostring(e)) end
end)

if side == "server" then
  kyubu.on("sim.tick", function()
    local okc, e = pcall(on_tick)
    if not okc then kyubu.info("worldgen_blocks: " .. side .. ": error " .. tostring(e)) end
  end)
end
kyubu.info(("worldgen_blocks: %s: subscribed"):format(side))
