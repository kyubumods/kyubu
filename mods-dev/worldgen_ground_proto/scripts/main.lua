-- worldgen_ground_proto: worldgen_ground_height and worldgen_site in the game.
-- In each generated zone, on the 10 by 10 grid of columns probe worldgen-site-0720 used (12 + 25 i), the handler asks the ground
-- from the zone's columns and from the terrain function, and checks:
-- - the rule of the spec: the block at the ground is solid, the one above it is not (worldgen_block_get);
-- - how the two answers differ (0 on plain columns; above 0 under trees and houses);
-- - that the terrain answer for a column is the same asked from its own zone and from a neighbouring zone generated earlier
--   or later (the same 100 columns of the four neighbours are asked too);
-- - that a column of another zone gives "outside" without the terrain flag.
-- It reads worldgen_site and compares its cell kind and style with the zone's own copy of its cell (cube::Zone + 0x78, read
-- here through ffi), and counts the settlement and ruins zones (the record's kinds 1 and 5, where generateHouse runs). On the
-- game thread (sim.tick) both calls must be refused with KY_E_PHASE. After WANT zones it logs a verdict.
local ffi = require("ffi")
local side = kyubu.side
local game = kyubu.game
local WANT = 9

local function u8(a) return ffi.cast("uint8_t*", a)[0] end

local events, rule_ok, rule_bad, outside_ok, terrain_missing = 0, 0, 0, 0, 0
local diffs = {}                -- column ground minus terrain ground -> count
local own, asked = {}, {}       -- column key -> terrain answer from its own zone / from a neighbour
local same, differ, regen_differ = 0, 0, 0
local site_calls, site_ok, site_why, cell_same, cell_differ = 0, 0, nil, 0, 0
local site_kinds, settlements = {}, 0
local phase_checked, verdict = false, false

local function solid(t) return t ~= nil and t % 32 ~= 0 and t % 32 ~= 2 end

local seed = 0
local seeds = {}                -- seed -> zones
local function key(x, y) return seed .. ":" .. x .. " " .. y end

local function note(store, other, k, v)
  if store[k] ~= nil and store[k] ~= v then
    regen_differ = regen_differ + 1   -- the same column asked twice from the same side (a zone generated again)
  end
  store[k] = v
  local o = other[k]
  if o ~= nil then
    if o == v then same = same + 1 else differ = differ + 1 end
    if o ~= v and differ <= 3 then
      kyubu.info(("worldgen_ground: %s: column %s terrain %d from its zone, %d from a neighbour"):format(side, k,
        store == own and v or o, store == own and o or v))
    end
  end
end

local function grid(zx, zy, fn)
  for i = 0, 9 do
    for j = 0, 9 do fn(zx * 256 + 12 + i * 25, zy * 256 + 12 + j * 25) end
  end
end

local function count_keys(t)
  local ks = {}
  for k in pairs(t) do ks[#ks + 1] = k end
  table.sort(ks, function(a, b) return tostring(a) < tostring(b) end)
  local out = {}
  for _, k in ipairs(ks) do out[#out + 1] = tostring(k) .. " x" .. t[k] end
  return table.concat(out, ", ")
end

local function on_zone(ev)
  events = events + 1
  local zx, zy = ev.zone_x, ev.zone_y
  seed = ev.seed
  seeds[seed] = (seeds[seed] or 0) + 1
  local first = nil
  grid(zx, zy, function(x, y)
    local g, why = game.worldgen_ground_height(x, y)
    local t, twhy = game.worldgen_ground_height(x, y, true)
    if g then
      local at, above = game.worldgen_block_get(x, y, g), game.worldgen_block_get(x, y, g + 1)
      if solid(at) and not solid(above) then rule_ok = rule_ok + 1 else rule_bad = rule_bad + 1 end
    else
      rule_bad = rule_bad + 1
    end
    if g and t then
      diffs[g - t] = (diffs[g - t] or 0) + 1
      note(own, asked, key(x, y), t)
    else
      terrain_missing = terrain_missing + 1
    end
    first = first or ("column %d %d: ground %s %s, terrain %s %s"):format(x, y, tostring(g), tostring(why), tostring(t), tostring(twhy))
  end)
  -- the four neighbours' grids, with the terrain flag (and once without, which must be "outside")
  for _, d in ipairs({{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) do
    grid(zx + d[1], zy + d[2], function(x, y)
      local t = game.worldgen_ground_height(x, y, true)
      if t then note(asked, own, key(x, y), t) else terrain_missing = terrain_missing + 1 end
    end)
    local g, why = game.worldgen_ground_height((zx + d[1]) * 256 + 100, (zy + d[2]) * 256 + 100)
    if g == nil and why == "outside" then outside_ok = outside_ok + 1 end
  end
  -- the site
  site_calls = site_calls + 1
  local s, swhy = game.worldgen_site()
  if s then
    site_ok = site_ok + 1
    local kind, style = u8(ev.zone + 0x78), u8(ev.zone + 0x79)
    if s.cell_kind == kind and s.cell_style == style then cell_same = cell_same + 1 else cell_differ = cell_differ + 1 end
    local k = ("cell %d / record %d"):format(s.cell_kind, s.record_kind)
    site_kinds[k] = (site_kinds[k] or 0) + 1
    if s.settlement or s.ruins then
      settlements = settlements + 1
      kyubu.info(("worldgen_ground: %s: zone %d %d: settlement %s ruins %s, record %d, cell %d level %d"):format(side, zx, zy,
        tostring(s.settlement), tostring(s.ruins), s.record_kind, s.cell_kind, s.cell_level))
    end
  else
    site_why = site_why or tostring(swhy)
  end
  if events <= 12 then
    kyubu.info(("worldgen_ground: %s: zone %d %d seed %d: %s; site %s"):format(side, zx, zy, ev.seed, first,
      s and ("cell %d style %d level %d +%d record %d flags %d"):format(s.cell_kind, s.cell_style, s.cell_level, s.cell_power,
        s.record_kind, s.flags) or tostring(swhy)))
  end
end

local function on_tick()
  if not phase_checked then
    phase_checked = true
    local g, why = game.worldgen_ground_height(0, 0)
    local s, swhy = game.worldgen_site()
    kyubu.info(("worldgen_ground: %s: outside the event: ground %s %s, site %s %s"):format(side, tostring(g), tostring(why),
      tostring(s), tostring(swhy)))
  end
  if verdict or events < WANT then return end
  verdict = true
  kyubu.info(("worldgen_ground: %s: verdict: %d zones, rule held %d, broken %d; column minus terrain: %s; terrain missing %d; same from a neighbour %d, differ %d; asked again and different %d; seeds %s; outside right %d of %d")
    :format(side, events, rule_ok, rule_bad, count_keys(diffs), terrain_missing, same, differ, regen_differ, count_keys(seeds),
            outside_ok, events * 4))
  kyubu.info(("worldgen_ground: %s: site: %d of %d calls answered (%s); cell same as the zone's copy %d, differ %d; kinds: %s; settlement or ruins zones %d")
    :format(side, site_ok, site_calls, tostring(site_why), cell_same, cell_differ, count_keys(site_kinds), settlements))
end

kyubu.on("worldgen.zone", function(ev)
  local okc, e = pcall(on_zone, ev)
  if not okc then kyubu.info("worldgen_ground: " .. side .. ": error " .. tostring(e)) end
end)

kyubu.on("sim.tick", function()
  local okc, e = pcall(on_tick)
  if not okc then kyubu.info("worldgen_ground: " .. side .. ": error " .. tostring(e)) end
end)
kyubu.info(("worldgen_ground: %s: subscribed"):format(side))
