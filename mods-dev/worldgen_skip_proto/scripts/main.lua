-- worldgen_skip_proto: a function hook on cube::World::generateDungeon that returns
-- without building when `large` is 0, which is the call generateZone makes for a kind-3 zone cell (the palace call passes 1
-- and is left alone). Server side only (single-player Cube.exe has one), as the worldgen event. Logs each skipped zone.
local ffi = require("ffi")
local bit = require("bit")
local side = kyubu.side
local skipped, built = 0, 0

local function i32(a) return ffi.cast("int32_t*", a)[0] end

kyubu.on("lifecycle.register", function()
  if side ~= "server" then return end
  local id, err = kyubu.hook("cube::World::generateDungeon",
    "void(__thiscall*)(void*, void*, void*, int32_t, int32_t, int32_t, int32_t)",
    function(next, world, zone, region, x, y, variant, large)
      local z = tonumber(ffi.cast("uint32_t", zone))
      if bit.band(large, 0xFF) == 0 then
        skipped = skipped + 1
        kyubu.info(("worldgen_skip: %s: skipped zone %d %d variant %d (skipped %d, built %d)"):format(side, i32(z + 0x60),
          i32(z + 0x64), variant, skipped, built))
        return
      end
      built = built + 1
      kyubu.info(("worldgen_skip: %s: built zone %d %d variant %d large (skipped %d, built %d)"):format(side, i32(z + 0x60),
        i32(z + 0x64), variant, skipped, built))
      return next(world, zone, region, x, y, variant, large)
    end)
  kyubu.info(("worldgen_skip: %s: hook %s"):format(side, tostring(id or err)))
end)
