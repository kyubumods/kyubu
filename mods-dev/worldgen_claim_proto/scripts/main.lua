-- worldgen_claim_proto (probe worldgen-claim-0720). Server side only (single-player Cube.exe
-- has one). Its structures/claim.structure.toml claims every ordinary dungeon site (placement vanilla_dungeon, every biome, weight 100).
--   * structure.built: logs each instance's part (zone, anchor, blocks).
--   * worldgen.zone: worldgen_site() of the zone; a claimed one (claimed, structure) is remembered with its cell's level and +N;
--     an unclaimed dungeon is logged too (its layout failed, or its style or level was filtered).
--   * cube::World::zoneGeneratedSite (a mod's mid hook runs after the loader's build and the event): for a claimed zone, its
--     stored blocks, objects, spawns, and the spawns with the dungeon flag 0x1000, each checked against the zone's level
--     (cube::Zone + 0x80) and +N (+0x84). It reads only.
local ffi = require("ffi")
local bit = require("bit")
local side = kyubu.side
local game = kyubu.game

local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local function u16(a) return ffi.cast("uint16_t*", a)[0] end
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end

local claimed = {}   -- "zx zy" -> { structure, level, power }
local built, claims, done, bad = 0, 0, 0, 0

local function on_built(ev)
  built = built + 1
  kyubu.info(("worldgen_claim: %s: built %s in zone %d %d, anchor %d %d %d: %d pieces, %d props, %d blocks"):format(side, ev.id,
    ev.zone_x, ev.zone_y, ev.anchor[1], ev.anchor[2], ev.anchor[3], ev.pieces, ev.props, ev.blocks))
end

local function on_zone(ev)
  local s, why = game.worldgen_site()
  if not s then
    bad = bad + 1
    kyubu.info(("worldgen_claim: %s: zone %d %d: worldgen_site failed: %s"):format(side, ev.zone_x, ev.zone_y, tostring(why)))
    return
  end
  if s.claimed then
    claims = claims + 1
    claimed[ev.zone_x .. " " .. ev.zone_y] = { structure = s.structure, level = s.cell_level, power = s.cell_power }
    kyubu.info(("worldgen_claim: %s: zone %d %d claimed by %s (cell kind %d style %d level %d +%d; dungeon flag %s)"):format(side,
      ev.zone_x, ev.zone_y, tostring(s.structure), s.cell_kind, s.cell_style, s.cell_level, s.cell_power, tostring(s.dungeon)))
  elseif s.dungeon then
    kyubu.info(("worldgen_claim: %s: zone %d %d: the game's dungeon stands (style %d level %d)"):format(side, ev.zone_x, ev.zone_y,
      s.cell_style, s.cell_level))
  end
end

local function on_site(ctx)
  local zone = ctx.edi
  local zx, zy = i32(zone + 0x60), i32(zone + 0x64)
  local c = claimed[zx .. " " .. zy]
  if not c then return end
  local level, power = i32(zone + 0x80), u8(zone + 0x84)
  local first, last = u32(zone + 0x18), u32(zone + 0x1C)
  local spawns, flagged, wrong = (last - first) / 4, 0, 0
  for i = 0, spawns - 1 do
    local sp = u32(first + i * 4)
    if bit.band(u16(sp + 0x7A), 0x1000) ~= 0 then
      flagged = flagged + 1
      local sl, spow = i32(sp + 0x34), u8(sp + 0x58)
      if sl ~= level or spow ~= power then
        wrong = wrong + 1
        kyubu.info(("worldgen_claim: %s: zone %d %d: spawn %d level %d +%d, the zone's %d +%d: LEVEL MISMATCH"):format(side, zx, zy, i,
          sl, spow, level, power))
      end
    end
  end
  local fields, blocks = u32(zone + 0xA8), 0
  if fields ~= 0 then
    for i = 0, 65535 do blocks = blocks + i32(fields + i * 0x20 + 0x1C) end
  end
  local objects = (u32(zone + 0x10) - u32(zone + 0xC)) / 0x188
  if c.level ~= level or c.power ~= power then wrong = wrong + 1 end
  bad = bad + wrong
  done = done + 1
  kyubu.info(("worldgen_claim: %s: claimed zone %d %d (%s) level %d +%d: blocks %d, objects %d, spawns %d, dungeon-flag spawns %d, %s"):format(
    side, zx, zy, c.structure, level, power, blocks, objects, spawns, flagged, (wrong == 0 and flagged > 0) and "levels ok" or "LEVELS BAD"))
  kyubu.info(("worldgen_claim: %s: totals: %d built, %d claims, %d claimed zones done, %d bad"):format(side, built, claims, done, bad))
  kyubu.info(("worldgen_claim: %s: claimed zone done, level %d +%d"):format(side, level, power))
end

kyubu.on("structure.built", function(ev)
  if side ~= "server" then return end
  local ok, e = pcall(on_built, ev)
  if not ok then kyubu.info("worldgen_claim: " .. side .. ": error " .. tostring(e)) end
end)

kyubu.on("worldgen.zone", function(ev)
  if side ~= "server" then return end
  local ok, e = pcall(on_zone, ev)
  if not ok then kyubu.info("worldgen_claim: " .. side .. ": error " .. tostring(e)) end
end)

kyubu.on("lifecycle.register", function()
  if side ~= "server" then return end
  local h, eh = kyubu.hook_mid("cube::World::zoneGeneratedSite", function(ctx)
    local ok, e = pcall(on_site, ctx)
    if not ok then kyubu.info("worldgen_claim: " .. side .. ": error " .. tostring(e)) end
  end)
  kyubu.info(("worldgen_claim: %s: hooks %s"):format(side, tostring(h or eh)))
end)
