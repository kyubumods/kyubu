-- emtweaks_swap_proto, client side (probe emtweaks-draw-0720). Once the player stands still: a ring on the ground and an upright
-- one, both holding still (speed 0, long life), then the blocks round the player marked as metal. Markers tell the replay when to look.
local ffi = require("ffi")
local BLOCK = 65536

pcall(ffi.cdef, [[
typedef struct EmShockwaveDef {
  uint32_t size; uint32_t flags;
  int64_t pos[3];
  float facing[3];
  float inner_radius, thickness, expansion;
  uint32_t life_ticks, fade_on_tick;
  float fade_speed;
  float color[4];
} EmShockwaveDef;
typedef struct EmShockwaveApi {
  uint32_t size, version;
  uint32_t (*spawn)(const EmShockwaveDef*);
  int (*cancel)(uint32_t);
  uint32_t (*count)(void);
  void (*clear)(void);
} EmShockwaveApi;
typedef struct EmMetalBlock { int32_t x, y, z; } EmMetalBlock;
typedef struct EmMetalDef { uint32_t size, flags; const EmMetalBlock* blocks; uint32_t count; float color[3]; } EmMetalDef;
typedef struct EmMetalApi {
  uint32_t size, version;
  uint32_t (*add)(const EmMetalDef*);
  int (*remove)(uint32_t);
  int (*update)(uint32_t, const EmMetalBlock*, uint32_t);
  uint32_t (*count)(void);
  void (*clear)(void);
} EmMetalApi;
]])

local function iface(name, ctype)
  local p = kyubu.interface(name, 1)
  return p and ffi.cast(ctype, p) or nil
end

local function ring(sw, at, dz, facing, inner, r, g, b)
  local d = ffi.new("EmShockwaveDef")
  d.size = ffi.sizeof(d)
  d.pos[0], d.pos[1], d.pos[2] = at.x, at.y, at.z + dz * BLOCK
  d.facing[0], d.facing[1], d.facing[2] = facing[1], facing[2], facing[3]
  d.inner_radius, d.thickness, d.expansion = inner, 0.6, 0
  d.life_ticks, d.fade_on_tick, d.fade_speed = 60000, 60000, 0
  d.color[0], d.color[1], d.color[2], d.color[3] = r, g, b, 0.8
  return sw.spawn(d)
end

local function metal(mt, at)
  local px, py, pz = math.floor(tonumber(at.x) / BLOCK), math.floor(tonumber(at.y) / BLOCK), math.floor(tonumber(at.z) / BLOCK)
  local list = {}
  for x = -5, 5 do
    for y = -5, 5 do
      for z = -6, -1 do list[#list + 1] = { px + x, py + y, pz + z } end
    end
  end
  local blocks = ffi.new("EmMetalBlock[?]", #list)
  for i, b in ipairs(list) do blocks[i - 1].x, blocks[i - 1].y, blocks[i - 1].z = b[1], b[2], b[3] end
  local d = ffi.new("EmMetalDef")
  d.size = ffi.sizeof(d)
  d.blocks, d.count = blocks, #list
  d.color[0], d.color[1], d.color[2] = 1.0, 0.75, 0.2
  return mt.add(d)
end

local t, stage, next_at = 0, 0, 0
local last_z, still_since, at = nil, 0, nil
kyubu.on("frame.begin", function(ev)
  t = t + (ev.dt or 0) / 1000
  local c = kyubu.game and kyubu.game.creature_player()
  if not c then return end
  local info = c:get()
  if not info then return end
  if last_z == nil or math.abs(info.pos.z - last_z) > 0.05 * BLOCK then last_z, still_since = info.pos.z, t end
  if stage == 0 then
    if info.pos.z < 1 * BLOCK or t - still_since < 2.0 then return end
    local sw = iface("emtweaks:shockwave", "EmShockwaveApi*")
    if not sw then kyubu.warn("swap-proto: no shockwave interface"); stage = -1; return end
    at = { x = info.pos.x, y = info.pos.y, z = info.pos.z }
    ring(sw, at, 0, { 0, 0, 1 }, 3.0, 1.0, 0.5, 0.0)
    ring(sw, at, 1, { 0, 1, 0 }, 2.0, 0.1, 0.8, 1.0)
    kyubu.info(("swap-proto: rings at %.2f %.2f %.2f"):format(tonumber(at.x) / BLOCK, tonumber(at.y) / BLOCK, tonumber(at.z) / BLOCK))
    stage, next_at = 1, t + 8
  elseif stage == 1 and t >= next_at then
    local mt = iface("emtweaks:metal", "EmMetalApi*")
    if not mt then kyubu.warn("swap-proto: no metal interface"); stage = -1; return end
    kyubu.info(("swap-proto: metal set %d"):format(metal(mt, at)))
    stage, next_at = 2, t + 8
  elseif stage == 2 and t >= next_at then
    kyubu.info("swap-proto: done")
    stage = 3
  end
end)
