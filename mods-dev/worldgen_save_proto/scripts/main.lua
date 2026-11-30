-- worldgen_save_proto: cube::Serializer::loadZone only runs for a zone that has a saved
-- state, and a fresh world has none. Run A: at the site of the 9th generated zone (the zone thread, before its own saved state), put one block above its centre column with
-- cube::World::setBlock and write the zone with cube::World::saveZone (this = World, zone). Run B (the same sandbox, not
-- recopied): the zone is generated again and the trace sees loadZone. Logs the zone's +0x68/+0x6C/+0x75 round the save.
local ffi = require("ffi")
local side = kyubu.side
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local set_block, save_zone, terrain_height = nil, nil, nil
local seen, done = 0, false

local function state(z) return ("+0x68 %08X +0x6C %08X +0x75 %d"):format(i32(z + 0x68), i32(z + 0x6C), u8(z + 0x75)) end

local function on_zone(ctx)
  seen = seen + 1
  if done or seen < 9 then return end
  done = true
  local w, z = ctx.esi, ctx.edi
  local zx, zy = i32(z + 0x60), i32(z + 0x64)
  local x, y = zx * 256 + 128, zy * 256 + 128
  local h = terrain_height(ffi.cast("void*", w), x, y, ffi.cast("void*", z))
  local zz = math.floor(h) + 4
  kyubu.info(("worldgen_save: zone %d %d (zone %d), block at %d %d %d, before: %s"):format(zx, zy, seen, x, y, zz, state(z)))
  local blk = ffi.new("uint8_t[4]", 255, 0, 0, 6)
  set_block(ffi.cast("void*", w), x, y, zz, blk, ffi.cast("void*", z))
  kyubu.info("worldgen_save: after setBlock: " .. state(z))
  -- saveZone writes nothing unless zone+0x75 is set or the list at +0x68/+0x6C is not empty; setBlock sets neither (seen in run 2)
  ffi.cast("uint8_t*", z + 0x75)[0] = 1
  save_zone(ffi.cast("void*", w), ffi.cast("void*", z))
  kyubu.info("worldgen_save: saved zone " .. zx .. " " .. zy .. ": " .. state(z))
end

kyubu.on("lifecycle.register", function()
  local a, b, c = kyubu.symbol("cube::World::setBlock"), kyubu.symbol("cube::World::saveZone"), kyubu.symbol("cube::World::terrainHeight")
  if a then set_block = ffi.cast("void(__thiscall*)(void*, int32_t, int32_t, int32_t, const uint8_t*, void*)", a) end
  if b then save_zone = ffi.cast("void(__thiscall*)(void*, void*)", b) end
  if c then terrain_height = ffi.cast("float(__thiscall*)(void*, int32_t, int32_t, void*)", c) end
  kyubu.hook_mid("cube::World::zoneGeneratedSite", function(ctx)
    local ok, e = pcall(on_zone, ctx)
    if not ok then kyubu.info("worldgen_save: error " .. tostring(e)) end
  end)
  kyubu.info(("worldgen_save: %s: setBlock %s saveZone %s"):format(side, tostring(a), tostring(b)))
end)
