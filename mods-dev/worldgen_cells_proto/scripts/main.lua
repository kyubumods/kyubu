-- worldgen_cells_proto. Server side only (single-player Cube.exe has one).
-- At cube::World::dungeonCellSite (ECX the cube::Region, EAX 0x10 * cell index, EDI the Zone):
--   * the first time a region is seen, lists its cube::Region.cells of kind 3 (dungeon) and 5 (palace) from the array;
--   * checks that the site's cell is the one at (zone_x % 64) * 64 + zone_y % 64 and that its 16 bytes equal the zone's copy
--     at cube::Zone + 0x78 (tile_kind, tile_style, tile_seed, level, power_base);
--   * for a kind-3 zone, checks the copy against the listed cell.
-- At cube::World::zoneGeneratedSite, for each kind-3 zone: the zone's stored block count, objects, spawns and spawns with
-- the dungeon appearance flag 0x1000 (cube::Spawn + 0x7A), so a run with worldgen_skip_proto can be compared.
-- Over all zones it counts the flagged spawns too. It reads only.
local ffi = require("ffi")
local bit = require("bit")
local cw = require("cubeworld")
local side = kyubu.side

local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local function u16(a) return ffi.cast("uint16_t*", a)[0] end
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end

local regions = {}         -- region pointer -> { rx, ry, cells = { [index] = { kind, style, seed, level, rarity } } }
local dungeon_zones = {}   -- "zx zy" -> listed cell
local sites, bad, dungeons_seen, dungeons_done, flagged_all = 0, 0, 0, 0, 0

local function fn(name)
  local addr, why = kyubu.symbol(name)
  if not addr then error(("symbol %s: %s"):format(name, tostring(why)), 0) end
  return ffi.cast(cw.functions[name], addr)
end

-- The climate functions at each dungeon cell of a region, and the game's own style rule
-- against them: style 4 or 5 (temple, pyramid) exactly where the temperature is above 0.8.
local function climate_of(world, r)
  local nearest, fire, temp = fn("cube::World::nearestRegionRecord"), fn("cube::World::blendedFirelands"),
    fn("cube::World::blendedTemperature")
  local w = ffi.cast("cube_World*", world)
  local n, broken = 0, 0
  for i, c in pairs(r.cells) do
    if c.kind == 3 then
      local zx, zy = r.rx * 64 + math.floor(i / 64), r.ry * 64 + i % 64
      local x, y = zx * 256 + 128, zy * 256 + 128
      local record = ffi.cast("uintptr_t", nearest(w, nil, x, y))
      local height = record ~= 0 and i32(tonumber(record) + 0x18) or nil
      local f, t = fire(w, nil, x, y), temp(w, nil, x, y)
      local ok = height ~= nil and (t > 0.8) == (c.style >= 4) and f >= 0 and f <= 1
      n = n + 1
      if not ok then broken = broken + 1 end
      kyubu.info(("worldgen_cells: %s: climate zone %d %d: style %d temperature %.3f firelands %.3f record height %s: %s"):format(
        side, zx, zy, c.style, t, f, tostring(height), ok and "ok" or "RULE BROKEN"))
    end
  end
  kyubu.info(("worldgen_cells: %s: climate of region %d %d: %d dungeon cells, %d broken"):format(side, r.rx, r.ry, n, broken))
end

-- One example region of each climate near the first one met, from the game's own climate records (made on demand, as region
-- generation makes them), so a replay can teleport there. Once.
local scanned = {}
local function scan(world, rx0, ry0)
  if not kyubu.symbol("cube::World::generateRegionRecord") then return end   -- mapped for Cube.exe only
  local w = ffi.cast("cube_World*", world)
  local seed = tonumber(w.seed)
  if scanned[seed] then return end
  scanned[seed] = true
  local record = fn("cube::World::generateRegionRecord")
  local best = {}
  for dx = -30, 30 do
    for dy = -30, 30 do
      local p = tonumber(ffi.cast("uintptr_t", record(w, nil, rx0 + dx, ry0 + dy)))
      if p ~= 0 then
        local f = ffi.cast("float*", p)
        local fire, h, t, height = u8(p + 8), f[3], f[4], i32(p + 0x18)
        local kind = height < 0 and "ocean" or fire == 1 and "lava" or t > 0.8 and (h > 0.8 and "jungle" or "desert")
          or t < 0.2 and "snow" or "normal"
        local d = dx * dx + dy * dy
        if d >= 4 and (not best[kind] or d < best[kind].d) then best[kind] = { d = d, x = i32(p), y = i32(p + 4) } end
      end
    end
  end
  for kind, b in pairs(best) do
    kyubu.info(("worldgen_cells: %s: seed %d: example %s region: teleport:tp %d %d"):format(side, seed, kind, b.x, b.y))
  end
end

local function cell_at(region, index)
  local c = region + 0x18 + 0x10 * index
  return { kind = u8(c), style = u8(c + 1), seed = i32(c + 4), level = i32(c + 8), rarity = u8(c + 0xC) }
end

local function list_region(region, zx, zy)
  local rx, ry = math.floor(zx / 64), math.floor(zy / 64)
  local r = { rx = rx, ry = ry, cells = {} }
  regions[region] = r
  local n3, n4, n5, n1 = 0, 0, 0, 0
  for i = 0, 4095 do
    local c = cell_at(region, i)
    if c.kind == 1 then n1 = n1 + 1 elseif c.kind == 4 then n4 = n4 + 1 end
    if c.kind == 3 or c.kind == 5 then
      if c.kind == 3 then n3 = n3 + 1 else n5 = n5 + 1 end
      r.cells[i] = c
      local czx, czy = rx * 64 + math.floor(i / 64), ry * 64 + i % 64
      kyubu.info(("worldgen_cells: %s: region %d %d cell %d (zone %d %d): kind %d style %d seed %d level %d rarity %d"):format(side,
        rx, ry, i, czx, czy, c.kind, c.style, c.seed, c.level, c.rarity))
    end
  end
  kyubu.info(("worldgen_cells: %s: region %d %d (%08X): %d dungeon cells, %d palace, %d portal, %d city quarter%s"):format(side, rx,
    ry, region, n3, n5, n4, n1, n3 > 16 and " (MORE THAN 16)" or ""))
  if n3 > 16 then bad = bad + 1 end
end

local function on_cell(ctx)
  local region, off, zone = ctx.ecx, ctx.eax, ctx.edi
  local zx, zy = i32(zone + 0x60), i32(zone + 0x64)
  sites = sites + 1
  if not regions[region] then
    list_region(region, zx, zy)
    climate_of(ctx.esi, regions[region])
    scan(ctx.esi, regions[region].rx, regions[region].ry)
  end
  local index = (zx % 64) * 64 + zy % 64
  local ok = off == index * 0x10
  for k = 0, 15 do
    if u8(region + 0x18 + off + k) ~= u8(zone + 0x78 + k) then ok = false end
  end
  local c = cell_at(region, index)
  if not ok then
    bad = bad + 1
    kyubu.info(("worldgen_cells: %s: zone %d %d: BAD cell offset 0x%X (index %d) or copy differs"):format(side, zx, zy, off, index))
  end
  if c.kind == 3 then
    local listed = regions[region].cells[index]
    local same = listed and listed.kind == u8(zone + 0x78) and listed.style == u8(zone + 0x79) and listed.seed == i32(zone + 0x7C)
      and listed.level == i32(zone + 0x80) and listed.rarity == u8(zone + 0x84)
    if not same then bad = bad + 1 end
    dungeon_zones[zx .. " " .. zy] = c
    dungeons_seen = dungeons_seen + 1
    kyubu.info(("worldgen_cells: %s: dungeon cell at zone %d %d: listed %s; zone copy tile_kind %d tile_style %d tile_seed %d level %d power_base %d: %s"):format(
      side, zx, zy, listed and "yes" or "no", u8(zone + 0x78), u8(zone + 0x79), i32(zone + 0x7C), i32(zone + 0x80), u8(zone + 0x84),
      same and "match" or "MISMATCH"))
  end
end

local function on_zone(ctx)
  local zone = ctx.edi
  local zx, zy = i32(zone + 0x60), i32(zone + 0x64)
  local first, last = u32(zone + 0x18), u32(zone + 0x1C)
  local spawns, flagged = (last - first) / 4, 0
  for i = 0, spawns - 1 do
    local s = u32(first + i * 4)
    if bit.band(u16(s + 0x7A), 0x1000) ~= 0 then flagged = flagged + 1 end
  end
  flagged_all = flagged_all + flagged
  local c = dungeon_zones[zx .. " " .. zy]
  if not c then return end
  local fields, blocks = u32(zone + 0xA8), 0
  if fields ~= 0 then
    for i = 0, 65535 do blocks = blocks + i32(fields + i * 0x20 + 0x1C) end
  end
  local objects = (u32(zone + 0x10) - u32(zone + 0xC)) / 0x188
  dungeons_done = dungeons_done + 1
  kyubu.info(("worldgen_cells: %s: dungeon zone %d %d style %d level %d: blocks %d, objects %d, spawns %d, dungeon-flag spawns %d"):format(
    side, zx, zy, c.style, c.level, blocks, objects, spawns, flagged))
  kyubu.info(("worldgen_cells: %s: totals: %d cell sites, %d regions, %d dungeon cells met, %d dungeon zones done, %d dungeon-flag spawns in all zones, %d bad"):format(
    side, sites, (function() local n = 0 for _ in pairs(regions) do n = n + 1 end return n end)(), dungeons_seen, dungeons_done,
    flagged_all, bad))
  kyubu.info(("worldgen_cells: %s: dungeon zone done"):format(side))
end

kyubu.on("lifecycle.register", function()
  if side ~= "server" then return end
  local a, ea = kyubu.hook_mid("cube::World::dungeonCellSite", function(ctx)
    local ok, e = pcall(on_cell, ctx)
    if not ok then kyubu.info("worldgen_cells: " .. side .. ": error " .. tostring(e)) end
  end)
  local b, eb = kyubu.hook_mid("cube::World::zoneGeneratedSite", function(ctx)
    local ok, e = pcall(on_zone, ctx)
    if not ok then kyubu.info("worldgen_cells: " .. side .. ": error " .. tostring(e)) end
  end)
  kyubu.info(("worldgen_cells: %s: hooks %s, %s"):format(side, tostring(a or ea), tostring(b or eb)))
end)
