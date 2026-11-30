-- worldgen_hash_proto: at cube::World::zoneGeneratedSite, after the loader's own hook there
-- (it is installed at boot, before any mod's, so worldgen.zone and its handlers have run), logs one hash per zone of everything a
-- handler could change: every block column (base_z, size, the blocks), the plants, the objects and the spawns. A run with an idle
-- worldgen.zone subscriber and a run without must log the same hash for each zone. Server side only (single-player Cube.exe has
-- both VMs; one hash a zone is enough). It reads only.
local ffi = require("ffi")
local bit = require("bit")
local side = kyubu.side
local LIMIT = 25   -- zones hashed; the rest are only counted

local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end

local function mix(h, v) return bit.tobit(bit.bxor(bit.rol(h, 5), v) + 0x9E3779B9) end
local function mix_range(h, a, words)
  local p = ffi.cast("int32_t*", a)
  for i = 0, words - 1 do h = mix(h, p[i]) end
  return h
end

local function hash_blocks(zone)
  local fields = u32(zone + 0xA8)
  if fields == 0 then return 0, 0 end
  local h, n = 0, 0
  local f = ffi.cast("int32_t*", fields)
  for c = 0, 65535 do
    local base, blocks, size = f[c * 8 + 4], f[c * 8 + 6], f[c * 8 + 7]
    h = mix(mix(h, base), size)
    if size > 0 and blocks ~= 0 then
      h = mix_range(h, blocks < 0 and blocks + 4294967296 or blocks, size)
      n = n + size
    end
  end
  return h, n
end

-- Only mapped fields (the unmapped word at +4 of a plant and of an object differs from run to run: uninitialised). Plants: type and
-- position (std::list, element 8 bytes into each node). Objects: type, position, rotation, size, state. Spawns: hostile type,
-- entity, level, position (the vector holds pointers; their values are hashed, not the pointers).
local function hash_lists(zone)
  local h, hp, ho = 0, 0, 0
  local head, node, np = u32(zone + 0x4), 0, 0
  node = u32(head)
  while node ~= head and np < 200000 do
    h = mix_range(mix(h, i32(node + 8)), node + 8 + 8, 6)
    np = np + 1
    node = u32(node)
  end
  hp, h = h, 0
  local first, last = u32(zone + 0xC), u32(zone + 0x10)
  local no = (last - first) / 0x188
  for i = 0, no - 1 do
    local o = first + i * 0x188
    h = mix_range(mix(h, i32(o)), o + 8, 10)
    h = mix(h, u8(o + 0x30))
  end
  ho, h = h, 0
  local sf, sl = u32(zone + 0x18), u32(zone + 0x1C)
  local ns = (sl - sf) / 4
  for i = 0, ns - 1 do
    local s = u32(sf + i * 4)
    h = mix_range(h, s + 0x10, 6)
    h = mix(mix(mix(h, i32(s + 0x28)), i32(s + 0x2C)), i32(s + 0x34))
  end
  return hp, ho, h, np, no, ns
end

-- cube::World.seed (+0x800164) and generation_seed (+0x800188, openSave's first rand() % 100000 after srand(seed)): the MSVC rand
-- step, in Lua so the game's rand state is untouched. Logged for the first zone, as evidence for the two candidate fields.
local function generation_seed(seed)
  local x = ffi.new("uint32_t[1]", seed)
  x[0] = x[0] * 214013 + 2531011
  return bit.band(bit.rshift(x[0], 16), 0x7FFF) % 100000
end

local zones = 0
local function on_site(ctx)
  local zone = ctx.edi
  local zx, zy = i32(zone + 0x60), i32(zone + 0x64)
  zones = zones + 1
  if zones == 1 then
    local seed, gen = i32(ctx.esi + 0x800164), i32(ctx.esi + 0x800188)
    kyubu.info(("worldgen_hash: %s: World.seed %d, generation_seed %d, from the seed %d: %s"):format(side, seed, gen, generation_seed(seed),
      gen == generation_seed(seed) and "match" or "DIFFER"))
  end
  if zones > LIMIT then return end
  local t0 = os.clock()
  local hb, nb = hash_blocks(zone)
  local hp, ho, hs, np, no, ns = hash_lists(zone)
  kyubu.info(("worldgen_hash: %s: zone %d %d blocks %s (%d) plants %s objects %s spawns %s (plants %d, objects %d, spawns %d) %.0f ms"):format(side, zx, zy,
    bit.tohex(hb), nb, bit.tohex(hp), bit.tohex(ho), bit.tohex(hs), np, no, ns, (os.clock() - t0) * 1000))
  if zones == LIMIT then kyubu.info(("worldgen_hash: %s: %d zones hashed"):format(side, LIMIT)) end
end

kyubu.on("lifecycle.register", function()
  if side ~= "server" then return end
  local id, err = kyubu.hook_mid("cube::World::zoneGeneratedSite", function(ctx)
    local ok, e = pcall(on_site, ctx)
    if not ok then kyubu.info("worldgen_hash: " .. side .. ": error " .. tostring(e)) end
  end)
  kyubu.info(("worldgen_hash: %s: hook %s"):format(side, tostring(id or err)))
end)
