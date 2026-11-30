-- worldgen_proto: at cube::World::zoneGeneratedSite (ESI the World, EDI the Zone), on
-- whatever thread generates the zone, logs one line per zone (coordinates, tile kind, sizes of the plant, object and spawn
-- lists, the thread), checks that every element lies inside the zone's block square, and for the first zones with objects and
-- the first dungeon zones prints samples of each list. It also compares cube::World::terrainHeight with the columns'
-- cube::Field columns on a 10 by 10 grid of the zone. It reads only; nothing is written to the game.
local ffi = require("ffi")
local bit = require("bit")
local BLOCK = 65536
local side = kyubu.side
ffi.cdef("unsigned long __stdcall GetCurrentThreadId(void);")

local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end
local function f32(a) return ffi.cast("float*", a)[0] end
local function i64(a) return tonumber(ffi.cast("int64_t*", a)[0]) end
local function blocks(a) return i64(a) / BLOCK end

local terrain_height = nil
local get_region = nil
local site_kinds, record_kinds, record_lines = {}, {}, 0
local zones, dumped, dungeons, terrain_done = 0, 0, 0, 0
local threads = {}
local global_seen = {}
local totals = { plants = 0, objects = 0, spawns = 0, outside = 0, bad = 0 }

local function count_keys(t)
  local keys = {}
  for k in pairs(t) do keys[#keys + 1] = k end
  table.sort(keys)
  local out = {}
  for _, k in ipairs(keys) do out[#out + 1] = ("%d x%d"):format(k, t[k]) end
  return table.concat(out, ", ")
end

local function count_keys_s(t)
  local keys = {}
  for k in pairs(t) do keys[#keys + 1] = k end
  table.sort(keys)
  local out = {}
  for _, k in ipairs(keys) do out[#out + 1] = ("%s x%d"):format(k, t[k]) end
  return table.concat(out, ", ")
end

local function inside(zx, zy, x, y)
  return math.floor(x / 256) == zx and math.floor(y / 256) == zy
end

-- cube::Zone.plants: a std::list (head at +4, size at +8) of cube::Plant, the element 8 bytes into each node.
local function walk_plants(zone, zx, zy, sample)
  local head, size = u32(zone + 0x4), u32(zone + 0x8)
  local n, out, bad, kinds, lines = 0, 0, 0, {}, {}
  local node = u32(head)
  while node ~= head and n < 200000 do
    local p = node + 8
    local kind = i32(p)
    kinds[kind] = (kinds[kind] or 0) + 1
    if kind < 0 or kind > 63 then bad = bad + 1 end
    local x, y, z = blocks(p + 0x8), blocks(p + 0x10), blocks(p + 0x18)
    if not inside(zx, zy, x, y) then out = out + 1 end
    if sample and kind >= 13 and #lines < 4 then
      lines[#lines + 1] = ("plant type %d at %.1f %.1f %.1f scale %.4f rot %.0f color %.2f %.2f %.2f flags %d"):format(kind, x, y, z,
        f32(p + 0x20), f32(p + 0x24), f32(p + 0x2C), f32(p + 0x30), f32(p + 0x34), u32(p + 0x38))
    end
    n = n + 1
    node = u32(node)
  end
  return n, size, out, bad, kinds, lines
end

-- cube::Zone.objects: a std::vector (first +0xC, last +0x10) of cube::ZoneObject, 0x188 bytes each.
local function walk_objects(zone, zx, zy, sample)
  local first, last = u32(zone + 0xC), u32(zone + 0x10)
  local n = (last - first) / 0x188
  local out, bad, kinds, lines, seen = 0, 0, {}, {}, {}
  for i = 0, n - 1 do
    local o = first + i * 0x188
    local kind = i32(o)
    kinds[kind] = (kinds[kind] or 0) + 1
    local rot, state = i32(o + 0x20), u8(o + 0x30)
    if kind < 0 or kind > 77 or state > 2 then bad = bad + 1 end
    local x, y, z = blocks(o + 0x8), blocks(o + 0x10), blocks(o + 0x18)
    if not inside(zx, zy, x, y) then out = out + 1 end
    if not global_seen[kind] then
      global_seen[kind] = true
      kyubu.info(("worldgen_proto: %s: first object of type %d: zone %d %d index %d at %.1f %.1f %.1f rot %d size %.1f %.1f %.1f state %d linked %d"):format(side, kind, zx, zy, i, x, y, z,
        rot, f32(o + 0x24), f32(o + 0x28), f32(o + 0x2C), state, i32(o + 0x178)))
    end
    if i32(o + 0x178) >= 0 then
      kyubu.info(("worldgen_proto: %s: linked object: zone %d %d index %d type %d state %d -> index %d"):format(side, zx, zy, i, kind, state, i32(o + 0x178)))
    end
    if sample and not seen[kind] and #lines < 8 then
      seen[kind] = true
      lines[#lines + 1] = ("object %d type %d at %.1f %.1f %.1f rot %d size %.1f %.1f %.1f state %d linked %d"):format(i, kind, x, y, z,
        rot, f32(o + 0x24), f32(o + 0x28), f32(o + 0x2C), state, i32(o + 0x178))
    end
  end
  return n, out, bad, kinds, lines
end

-- cube::Zone.spawns: a std::vector (first +0x18, last +0x1C) of cube::Spawn*.
local function walk_spawns(zone, zx, zy, sample)
  local first, last = u32(zone + 0x18), u32(zone + 0x1C)
  local n = (last - first) / 4
  local out, bad, kinds, lines, seen = 0, 0, {}, {}, {}
  for i = 0, n - 1 do
    local s = u32(first + i * 4)
    local hostile, entity, level = i32(s + 0x28), i32(s + 0x2C), i32(s + 0x34)
    kinds[hostile] = (kinds[hostile] or 0) + 1
    if hostile < 0 or hostile > 10 or level < 0 or level > 100000 then bad = bad + 1 end
    local x, y, z = blocks(s + 0x10), blocks(s + 0x18), blocks(s + 0x20)
    if not inside(zx, zy, x, y) then out = out + 1 end
    local key = hostile * 1000 + entity
    if sample and not seen[key] and #lines < 6 then
      seen[key] = true
      lines[#lines + 1] = ("spawn %d hostile %d entity %d level %d at %.1f %.1f %.1f radius %.1f rot %.0f id %.0f"):format(i, hostile,
        entity, level, x, y, z, f32(s + 0x8), f32(s + 0x54), i64(s + 0x48))
    end
  end
  return n, out, bad, kinds, lines
end

-- terrainHeight against the zone's columns, on a 10 by 10 grid; with the zone and with a null zone.
local function terrain(world, zone, zx, zy)
  local fields = u32(zone + 0xA8)
  if fields == 0 or not terrain_height then return nil end
  local w, z = ffi.cast("void*", world), ffi.cast("void*", zone)
  local n, max_null = 0, 0
  local top_hist, ground_hist = {}, {}
  local first = nil
  for i = 0, 9 do
    for j = 0, 9 do
      local cx, cy = 12 + i * 25, 12 + j * 25
      local f = fields + (cx + cy * 256) * 0x20
      local base, ground, size = i32(f + 0x10), i32(f + 0x14), i32(f + 0x1C)
      local x, y = zx * 256 + cx, zy * 256 + cy
      local h = terrain_height(w, x, y, z)
      local h0 = terrain_height(w, x, y, nil)
      if math.abs(h - h0) > max_null then max_null = math.abs(h - h0) end
      local dt, dg = base + size - math.floor(h), ground - math.floor(h)
      top_hist[dt] = (top_hist[dt] or 0) + 1
      ground_hist[dg] = (ground_hist[dg] or 0) + 1
      first = first or ("column %d %d: terrainHeight %.2f, null zone %.2f, ground_z %d, base_z %d, size %d"):format(x, y, h, h0, ground,
        base, size)
      n = n + 1
    end
  end
  return n, count_keys(top_hist), count_keys(ground_hist), max_null, first
end

-- The zone's scenery record (cube::MissionData, kind at +0x18): region + 0x14018 + 0x68 * ((zx / 8 % 8) * 8 + zy / 8 % 8),
-- the record generateZone hands to generateHouse for kinds 1 (settlement) and 5 (ruins).
local function site_record(world, zx, zy)
  if not get_region then return nil end
  local region = tonumber(ffi.cast("uint32_t", get_region(ffi.cast("void*", world), math.floor(zx / 64), math.floor(zy / 64))))
  if region == 0 then return nil end
  local r = region + 0x14018 + 0x68 * ((math.floor(zx / 8) % 8) * 8 + math.floor(zy / 8) % 8)
  return r, u32(r + 0x18), blocks(r), blocks(r + 8), f32(r + 0x10)
end

local function on_zone(ctx)
  local world, zone = ctx.esi, ctx.edi
  local zx, zy = i32(zone + 0x60), i32(zone + 0x64)
  local kind, style = u8(zone + 0x78), u8(zone + 0x79)
  local tid = tonumber(ffi.C.GetCurrentThreadId())
  threads[tid] = (threads[tid] or 0) + 1
  zones = zones + 1
  local dungeon = kind == 3 or kind == 5
  local objects_n = (u32(zone + 0x10) - u32(zone + 0xC)) / 0x188
  local sample = (dungeon and dungeons < 2) or (objects_n > 0 and dumped < 3)
  local pn, psize, pout, pbad, pkinds, plines = walk_plants(zone, zx, zy, sample)
  local on, oout, obad, okinds, olines = walk_objects(zone, zx, zy, sample)
  local sn, sout, sbad, skinds, slines = walk_spawns(zone, zx, zy, sample)
  totals.plants, totals.objects, totals.spawns = totals.plants + pn, totals.objects + on, totals.spawns + sn
  totals.outside = totals.outside + pout + oout + sout
  totals.bad = totals.bad + pbad + obad + sbad + (pn == psize and 0 or 1)
  kyubu.info(("worldgen_proto: %s: zone %d %d kind %d style %d thread %d world %08X: plants %d (list size %d), objects %d, spawns %d, base spawns %d; outside %d, bad %d")
    :format(side, zx, zy, kind, style, tid, world, pn, psize, on, sn, i32(zone + 0xA0), pout + oout + sout, pbad + obad + sbad))
  if sample then
    if dungeon then dungeons = dungeons + 1 else dumped = dumped + 1 end
    local tag = ("worldgen_proto: %s: zone %d %d%s: "):format(side, zx, zy, dungeon and " (dungeon)" or "")
    kyubu.info(tag .. "object types: " .. count_keys(okinds))
    kyubu.info(tag .. "plant types: " .. count_keys(pkinds))
    kyubu.info(tag .. "spawn hostile types: " .. count_keys(skinds))
    for _, l in ipairs(olines) do kyubu.info(tag .. l) end
    for _, l in ipairs(plines) do kyubu.info(tag .. l) end
    for _, l in ipairs(slines) do kyubu.info(tag .. l) end
    if dungeon then kyubu.info(("worldgen_proto: %s: dungeon zone dumped"):format(side)) end
  end
  if terrain_done < 3 then
    local n, top_hist, ground_hist, max_null, first = terrain(world, zone, zx, zy)
    if n then
      terrain_done = terrain_done + 1
      kyubu.info(("worldgen_proto: %s: terrain zone %d %d: %d columns; column top (base_z + size) minus floor(terrainHeight): %s; ground_z minus floor(terrainHeight): %s; |with zone - null zone| max %.2f; %s")
        :format(side, zx, zy, n, top_hist, ground_hist, max_null, first))
    end
  end
  local rec, rkind, rcx, rcy, rradius = site_record(world, zx, zy)
  if rec then
    local key = ("tile %d / record %d"):format(kind, rkind)
    site_kinds[key] = (site_kinds[key] or 0) + 1
    record_kinds[rkind] = (record_kinds[rkind] or 0) + 1
    if (rkind == 1 or rkind == 5) and record_lines < 4 then
      record_lines = record_lines + 1
      kyubu.info(("worldgen_proto: %s: zone %d %d scenery record %08X kind %d centre %.1f %.1f radius %.1f"):format(side, zx, zy, rec, rkind, rcx, rcy, rradius))
    end
    kyubu.info(("worldgen_proto: %s: site kinds: %s"):format(side, count_keys_s(site_kinds)))
  else
    kyubu.info(("worldgen_proto: %s: zone %d %d: no scenery record (getRegion %s)"):format(side, zx, zy, tostring(get_region)))
  end
  local list = {}
  for t, c in pairs(threads) do list[#list + 1] = ("%d: %d"):format(t, c) end
  kyubu.info(("worldgen_proto: %s: total %d zone(s), %d plants, %d objects, %d spawns, %d outside, %d bad, threads %s"):format(side, zones,
    totals.plants, totals.objects, totals.spawns, totals.outside, totals.bad, table.concat(list, ", ")))
end

kyubu.on("lifecycle.register", function()
  local a = kyubu.symbol("cube::World::terrainHeight")
  if a then terrain_height = ffi.cast("float(__thiscall*)(void*, int32_t, int32_t, void*)", a) end
  local g = kyubu.symbol("cube::World::getRegion")
  if g then get_region = ffi.cast("void*(__thiscall*)(void*, int32_t, int32_t)", g) end
  local id, err = kyubu.hook_mid("cube::World::zoneGeneratedSite", function(ctx)
    local ok, e = pcall(on_zone, ctx)
    if not ok then kyubu.info("worldgen_proto: " .. side .. ": error " .. tostring(e)) end
  end)
  kyubu.info(("worldgen_proto: %s: hook %s, terrainHeight %s, main thread %d"):format(side, tostring(id or err),
    a and ("0x%X"):format(a) or "missing", tonumber(ffi.C.GetCurrentThreadId())))
end)
