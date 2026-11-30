-- drop_item_proto, client side (probe world-drop-item-0720).
-- Calls cube::World::dropItem (0x59AEB0, thiscall (World, const Item*, const Fixed3* position, float rotation, float scale,
-- std::set<Zone*>* changedZones), ret 0x14) from the mid-hook cube::World::worldStepSite, where EBP-0x2BE8 is the step's
-- changed-zone set. The function is not in the symbol map yet, so its address is item_name's moved by the
-- distance of the two in the file. Commands:
--   drop_item_proto:drop <type> <sub_type> [blocks east, default 2]   queue a drop of a copy of that item from the bags
--   drop_item_proto:count <type> <sub_type>                           how many of that item the bags hold
--   drop_item_proto:zone                                              the item vector of the player's zone
local ffi = require("ffi")

local GC_WORLD, GC_PLAYER = 0x2E4, 0x8006D0   -- cube::GameController: the embedded World, the player
local P_INV = 0x11DC                          -- the player's bags: a vector of tabs (12 bytes each), a tab a vector of slots
local SLOT, ITEM = 0x11C, 0x118               -- a slot is a count word then the 0x118-byte ItemData
local ZONE_ITEMS = 0x30                       -- cube::Zone: the std::vector of ground items (read at dropItem 0x59B13A)
local ZITEM = 0x148                           -- ZoneItem: item, 3 x int64 position (0x118), rotation, scale, flags, dropTime, hidden, dropDay
local UNITS = 65536
local ZONE_UNITS = 2 ^ 24
local DROP_DELTA = 0x59AEB0 - 0x598A50        -- dropItem minus item_name

local function u8(a)  return ffi.cast("uint8_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function i64(a) return tonumber(ffi.cast("int64_t*", a)[0]) end
local function f32(a) return ffi.cast("float*", a)[0] end
local function num(p) return tonumber(ffi.cast("uint32_t", p)) end
local function log(fmt, ...) kyubu.info("dip: " .. fmt:format(...)) end

local drop_fn, zone_fn
local function setup()
  if drop_fn then return end
  local base = num(assert(kyubu.symbol("item_name")))
  drop_fn = ffi.cast("void(__thiscall*)(void*, const void*, const void*, float, float, void*)", base + DROP_DELTA)
  zone_fn = ffi.cast("void*(__thiscall*)(void*, int32_t, int32_t)", num(assert(kyubu.symbol("cube::World::getZone"))))
  log("dropItem at 0x%08X (item_name 0x%08X)", base + DROP_DELTA, base)
end

local function player_ptr()
  local gc = u32(num(assert(kyubu.symbol("cube::game_controller"))))
  return gc, gc ~= 0 and u32(gc + GC_PLAYER) or 0
end

-- calls fn(slot_address) for every slot of the bags, in order, until it returns true
local function each_slot(fn)
  local _, p = player_ptr()
  if p == 0 then return end
  local inv = p + P_INV
  local first_tab, last_tab = u32(inv), u32(inv + 4)
  for t = 0, (last_tab - first_tab) / 12 - 1 do
    local first, last = u32(first_tab + t * 12), u32(first_tab + t * 12 + 4)
    for s = 0, (last - first) / SLOT - 1 do
      if fn(first + s * SLOT, t, s) then return end
    end
  end
end

local function count_of(ty, sub)
  local n = 0
  each_slot(function(a)
    if u8(a + 4) == ty and u8(a + 5) == sub then n = n + i32(a) end
  end)
  return n
end

local function zone_items(world, zx, zy)
  local zone = zone_fn(ffi.cast("void*", world), zx, zy)
  if zone == nil then return nil end
  local z = num(zone)
  local first, last = u32(z + ZONE_ITEMS), u32(z + ZONE_ITEMS + 4)
  return z, first, last
end

local function describe(e)
  log("  item %d/%d  pos %.3f, %.3f, %.3f blocks  rotation %.1f  scale %.4f  flags %d  dropTime %d  hidden %d  dropDay %d",
      u8(e), u8(e + 1), i64(e + 0x118) / UNITS, i64(e + 0x120) / UNITS, i64(e + 0x128) / UNITS,
      f32(e + 0x130), f32(e + 0x134), u8(e + 0x138), i32(e + 0x13C), i32(e + 0x140), i32(e + 0x144))
end

local pending = nil
local drops = 0

kyubu.command("drop_item_proto:drop", "drop <type> <sub_type> [blocks east]: queue World::dropItem of a copy from the bags", function(args, print)
  local ty, sub, dx = args:match("^%s*(%d+)%s+(%d+)%s*(%-?%d*)")
  if not ty then print("usage: drop <type> <sub_type> [blocks east]") return end
  pending = { ty = tonumber(ty), sub = tonumber(sub), dx = tonumber(dx) or 2 }
  print("queued")
  log("queued a drop of %d/%d, %d blocks east", pending.ty, pending.sub, pending.dx)
end)

kyubu.command("drop_item_proto:count", "count <type> <sub_type>: how many the bags hold", function(args, print)
  local ty, sub = args:match("^%s*(%d+)%s+(%d+)")
  if not ty then print("usage: count <type> <sub_type>") return end
  log("bags hold %d of %d/%d", count_of(tonumber(ty), tonumber(sub)), tonumber(ty), tonumber(sub))
end)

kyubu.command("drop_item_proto:zone", "zone: the ground items of the player's zone", function(_, print)
  setup()
  local gc = player_ptr()
  local player = kyubu.game.creature_player()
  local p = player and player:get()
  if not p then log("no player") return end
  local zx, zy = math.floor(p.pos.x / ZONE_UNITS), math.floor(p.pos.y / ZONE_UNITS)
  local z, first, last = zone_items(gc + GC_WORLD, zx, zy)
  if not z then log("zone %d,%d not loaded", zx, zy) return end
  log("zone %d,%d at 0x%08X holds %.2f items (vector %d bytes)", zx, zy, z, (last - first) / ZITEM, last - first)
  local n = (last - first) / ZITEM
  for i = math.max(0, n - 3), n - 1 do describe(first + i * ZITEM) end
end)

local id, err = kyubu.hook_mid("cube::World::worldStepSite", function(ctx)
  if not pending then return end
  local job = pending
  pending = nil
  local ok, why = pcall(function()
    setup()
    local ebp = num(ctx.ebp)
    local world = u32(ebp - 0x2B18)
    local set = ebp - 0x2BE8
    local gc = player_ptr()
    assert(world == gc + GC_WORLD, ("World 0x%08X is not the controller's 0x%08X"):format(world, gc + GC_WORLD))
    local src
    each_slot(function(a)
      if u8(a + 4) == job.ty and u8(a + 5) == job.sub and i32(a) > 0 then src = a + 4 return true end
    end)
    assert(src, "the bags hold no such item")
    local item = ffi.new("uint8_t[?]", ITEM)
    ffi.copy(item, ffi.cast("void*", src), ITEM)
    local player = kyubu.game.creature_player()
    local p = player:get()
    local pos = ffi.new("int64_t[3]", math.floor(p.pos.x + job.dx * UNITS), math.floor(p.pos.y), math.floor(p.pos.z))
    local zy = math.floor(p.pos.y / ZONE_UNITS)
    local zx = math.floor(tonumber(pos[0]) / ZONE_UNITS)
    local z, first, last = zone_items(world, zx, zy)
    assert(z, "the target zone is not loaded")
    local n0 = (last - first) / ZITEM
    log("set before: head 0x%08X size %d; zone 0x%08X holds %.2f items; world day %d", u32(set), u32(set + 4), z, n0, i32(world + 0x800160))
    log("player at %.3f, %.3f, %.3f blocks; asking for %.3f, %.3f, %.3f", p.pos.x / UNITS, p.pos.y / UNITS, p.pos.z / UNITS,
        tonumber(pos[0]) / UNITS, tonumber(pos[1]) / UNITS, tonumber(pos[2]) / UNITS)
    drop_fn(ffi.cast("void*", world), item, pos, 45.0, 1.0, ffi.cast("void*", set))
    local _, first2, last2 = zone_items(world, zx, zy)
    local n1 = (last2 - first2) / ZITEM
    log("set after: size %d; zone holds %.2f items (was %.2f); vector %d bytes", u32(set + 4), n1, n0, last2 - first2)
    describe(first2 + (math.floor(n1) - 1) * ZITEM)
    drops = drops + 1
    log("dropped %d/%d, bags hold %d of it; drop %d", job.ty, job.sub, count_of(job.ty, job.sub), drops)
  end)
  if not ok then log("drop FAILED: %s", tostring(why)) end
end)
log("worldStepSite hook %s", id and "installed" or ("FAILED: " .. tostring(err)))
