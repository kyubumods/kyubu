-- worldgen_event_proto: an idle worldgen.zone handler. It writes nothing to the game. Per zone
-- it logs the payload, and checks: the zone pointer's own coordinates equal the payload's, the seed's derived generation seed matches
-- (the MSVC rand() after srand(seed), done here in Lua so the game's rand state is not touched), the thread is not the frame thread,
-- who owns cube::World.lock at that moment (the deadlock question of the design's Risks), and that a game call made inside the event
-- is refused with KY_E_PHASE. Its own mid hook at the site (after the loader's) counts the site passes: one event per pass.
local ffi = require("ffi")
local bit = require("bit")
local side = kyubu.side
ffi.cdef("unsigned long __stdcall GetCurrentThreadId(void);")

local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end

local LOCK = 0x8000C0          -- cube::World.lock, a CRITICAL_SECTION: RecursionCount +8, OwningThread +0xC
local GEN_SEED = 0x800188      -- cube::World.generation_seed

-- srand(seed); rand() % 100000, the way msvcr's rand runs: x = x * 214013 + 2531011, the result (x >> 16) & 0x7FFF.
local function generation_seed(seed)
  local x = ffi.new("uint32_t[1]", seed)
  x[0] = x[0] * 214013 + 2531011
  return bit.band(bit.rshift(x[0], 16), 0x7FFF) % 100000
end

local main_thread = tonumber(ffi.C.GetCurrentThreadId())
local events, twice, bad, phase_ok, phase_bad, locked, sites, mismatch = 0, 0, 0, 0, 0, 0, 0, 0
local seen, threads = {}, {}

local function on_zone(ev)
  local tid = tonumber(ffi.C.GetCurrentThreadId())
  threads[tid] = (threads[tid] or 0) + 1
  events = events + 1
  local key = ev.zone_x .. " " .. ev.zone_y
  if seen[key] then twice = twice + 1 end
  seen[key] = (seen[key] or 0) + 1
  local zone, world = ev.zone, ev.world
  local zx, zy = i32(zone + 0x60), i32(zone + 0x64)
  local gen, want = i32(world + GEN_SEED), generation_seed(ev.seed)
  local ok = zx == ev.zone_x and zy == ev.zone_y and gen == want
  if not ok then bad = bad + 1 end
  local owner, depth = u32(world + LOCK + 0xC), i32(world + LOCK + 0x8)
  if owner == tid then locked = locked + 1 end
  local v, why = kyubu.game.world_block(ev.zone_x * 256 + 128, ev.zone_y * 256 + 128, 100)
  local refused = v == nil and type(why) == "string" and why:find("worldgen.zone", 1, true) ~= nil
  if refused then phase_ok = phase_ok + 1 else phase_bad = phase_bad + 1 end
  if events <= 3 or not ok or not refused then
    kyubu.info(("worldgen_event: %s: zone %s seed %d (generation seed %d, expected %d) thread %d (main %d) lock owner %d depth %d; world_block inside: %s %s; %s")
      :format(side, key, ev.seed, gen, want, tid, main_thread, owner, depth, tostring(v), tostring(why), ok and "ok" or "BAD"))
  end
  local list = {}
  for t, c in pairs(threads) do list[#list + 1] = ("%d: %d"):format(t, c) end
  kyubu.info(("worldgen_event: %s: total %d events, %d zones, %d twice, %d bad, phase refused %d / not %d, lock held by this thread %d, threads %s")
    :format(side, events, events - twice, twice, bad, phase_ok, phase_bad, locked, table.concat(list, ", ")))
end

-- After the loader's own entry at the site (installed at boot, before any mod's): this zone's event has run, so the passes and the
-- events must be equal.
local function on_site()
  sites = sites + 1
  if sites ~= events then mismatch = mismatch + 1 end
  if sites == 25 then
    kyubu.info(("worldgen_event: %s: 25 site passes checked: %d events, %d mismatched, %d zones twice, %d bad, phase refused %d / not %d, off the main thread %s, World.lock held %d of %d")
      :format(side, events, mismatch, twice, bad, phase_ok, phase_bad, threads[main_thread] and "no" or "yes", locked, events))
  end
end

kyubu.on("lifecycle.register", function()
  if side ~= "server" then return end
  local id, err = kyubu.hook_mid("cube::World::zoneGeneratedSite", function()
    local ok, e = pcall(on_site)
    if not ok then kyubu.info("worldgen_event: " .. side .. ": error " .. tostring(e)) end
  end)
  kyubu.info(("worldgen_event: %s: site hook %s"):format(side, tostring(id or err)))
end)

kyubu.on("worldgen.zone", function(ev)
  local ok, e = pcall(on_zone, ev)
  if not ok then kyubu.info("worldgen_event: " .. side .. ": error " .. tostring(e)) end
end)

-- Outside the event the frame thread's game calls still pass (the mark is per thread): one world_block, logged once.
local outside = false
kyubu.on("frame.begin", function()
  if outside then return end
  local p = kyubu.game.creature_player and kyubu.game.creature_player()
  if not p then return end
  outside = true
  local v, why = kyubu.game.world_block(0, 0, 0)
  kyubu.info(("worldgen_event: %s: world_block on the frame thread in a world: %s %s"):format(side, tostring(v), tostring(why)))
end)
kyubu.info(("worldgen_event: %s: subscribed, main thread %d"):format(side, main_thread))
