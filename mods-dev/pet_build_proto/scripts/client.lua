-- pet_build_proto, client side (probe pet-build-0720).
-- Writes a pet item (type 0x13) into the player's pet slot (Creature+0x1020) from the mid-hook cube::World::worldStepSite, which runs
-- before the equipment-driven companion step of cube::World::update, and logs what the game builds: the mid-hook
-- cube::World::initCompanionEndSite sees every build (EDI the companion, [EBP+4] which caller), and a per-step watch logs the changes of
-- the player's pet id, the companion's hp and its time since the last ability (the 20 s return). Commands:
--   pet_build_proto:equip <sub_type> <level> [xp] [material]   write that pet item into the pet slot at the next step
--   pet_build_proto:unequip                                    clear the pet slot (type 0)
--   pet_build_proto:kill                                       set the companion's hp to 0 at the next step
--   pet_build_proto:hurt <hp>                                  set the companion's hp to <hp> at the next step, to watch the regeneration
--   pet_build_proto:owner <level>                              set the player's level (Creature+0x190), to test the cap
--   pet_build_proto:state <label>                              log the pet slot and the companion, then "<label> done"
--   pet_build_proto:read <label>                               (probe pet-item-read) creature_pet_item_get on the player, on this side and
--                                                              on the server side, next to the raw slot; then "<label> done"
--   pet_build_proto:stats <label>                              (probe pet-stats-0720) the companion's is_giant_creature, max hp, armor,
--                                                              resistance, damage stat, appearance flags (+0x7E) and size (+0x80)
--   pet_build_proto:slime <entity> <level> [count]             spawn hostile monster-behaviour creatures (server side) 6 blocks north of the player for
--                                                              the pet to fight; the server script logs their hp each time it changes
--   pet_build_proto:mark                                       (probe pet-equip) stand-in for a pet's name: five upgrade entries of 0x5A bytes in the slot
--   pet_build_proto:fillbag                                    every empty slot of the pets tab (3) gets a pet item (sub_type 200), so the tab has no room
--   pet_build_proto:bags <type> <sub_type>                     log each change of the player's stacks of that item over every bag tab
--   pet_build_proto:swap <sub_type> <level> <xp> <mat> <label> creature_pet_item_equip (Lua, c:equip_pet) of that pet item on the player: logs the slot
--                                                              and the pets tab before and after, and how many bag stacks equal the old slot item
-- One queued job runs per World step, so a state queued after an equip is read after the step that built the companion.
-- Raw offsets of a Creature (07-20, as the code reads them): +0x10 position (3 x int64), +0x60 hostile type, +0x64 entity type,
-- +0x6C time since ability, +0x140 class bytes, +0x16C hp, +0x178..+0x188 multipliers (5 floats), +0x190 level, +0x194 xp, +0x198 owner
-- id, +0x1020 the pet item, +0x1138 Pet Taming skill, +0x11C8 the pet's id (an owner's), +0x13E4 behaviour, +0x1D44 / +0x1D48 the
-- skill level and the pet item as the step saw them last.
local ffi = require("ffi")

local GC_WORLD, GC_PLAYER = 0x2E4, 0x8006D0
local PET_ITEM, ITEM_SIZE = 0x1020, 0x118

local function u8(a)  return ffi.cast("uint8_t*", a)[0] end
local function u16(a) return ffi.cast("uint16_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end
local function i32(a) return ffi.cast("int32_t*", a)[0] end
local function i64(a) return tonumber(ffi.cast("int64_t*", a)[0]) end
local function f32(a) return ffi.cast("float*", a)[0] end
local function num(p) return tonumber(ffi.cast("uint32_t", p)) end
local function log(fmt, ...) kyubu.info("pbp: " .. fmt:format(...)) end

local by_id, max_hp
local function setup()
  if by_id then return end
  by_id = ffi.cast("void*(__thiscall*)(void*, const int64_t*)", num(assert(kyubu.symbol("cube::World::creatureByID"))))
  max_hp = ffi.cast("float(__thiscall*)(void*)", num(assert(kyubu.symbol("cube::Creature::maxHp"))))
end

local function game()
  local gc = u32(num(assert(kyubu.symbol("cube::game_controller"))))
  if gc == 0 then return 0, 0 end
  return gc + GC_WORLD, u32(gc + GC_PLAYER)
end

local function creature(world, id)
  setup()
  local box = ffi.new("int64_t[1]", id)
  local c = by_id(ffi.cast("void*", world), box)
  return c ~= nil and num(c) or 0
end

local function describe_item(a)
  return ("item type %d sub %d modifier %d material %d level %d upgrades %d"):format(
    u8(a), u8(a + 1), u32(a + 4), u8(a + 0xD), ffi.cast("int16_t*", a + 0x10)[0], u32(a + 0x114))
end

local function describe(c, label)
  setup()
  local name = ffi.string(ffi.cast("char*", c + 0x1168), 16)
  name = name:match("^[^%z]*")
  log("%s: creature 0x%08X id %d hostile %d entity %d level %d xp %d owner %d hp %.2f max %.2f time %d class %04X behaviour 0x%08X name '%s'",
      label, c, i64(c + 8), u8(c + 0x60), i32(c + 0x64), i32(c + 0x190), u32(c + 0x194), i64(c + 0x198), f32(c + 0x16C),
      max_hp(ffi.cast("void*", c)), i32(c + 0x6C), u16(c + 0x140), u32(c + 0x13E4), name)
  log("%s: multipliers %.3f %.3f %.3f %.3f %.3f; pos %.2f %.2f %.2f blocks", label, f32(c + 0x178), f32(c + 0x17C), f32(c + 0x180),
      f32(c + 0x184), f32(c + 0x188), i64(c + 0x10) / 65536, i64(c + 0x18) / 65536, i64(c + 0x20) / 65536)
end

local function state(label)
  local world, p = game()
  if p == 0 then log("%s: no player", label) return end
  log("%s: owner level %d skill %d pet id %d; slot %s; last skill %d, last %s", label, i32(p + 0x190), i32(p + 0x1138),
      i64(p + 0x11C8), describe_item(p + PET_ITEM), i32(p + 0x1D44), describe_item(p + 0x1D48))
  local id = i64(p + 0x11C8)
  if id ~= 0 then
    local c = creature(world, id)
    if c ~= 0 then describe(c, label .. " companion") else log("%s: id %d is not a creature", label, id) end
  end
end


local fns
local function stat_fns()
  if fns then return fns end
  local function sym(n) return num(assert(kyubu.symbol(n))) end
  fns = {
    is_boss = ffi.cast("uint8_t(__fastcall*)(void*)", sym("is_giant_creature")),
    armor = ffi.cast("float(__thiscall*)(void*)", sym("cube::Creature::armor")),
    resistance = ffi.cast("float(__thiscall*)(void*)", sym("cube::Creature::resistance")),
    damage = ffi.cast("float(__fastcall*)(void*)", sym("creature_damage")),
  }
  return fns
end

local function stats(label)
  local world, p = game()
  if p == 0 then log("%s: no player", label) return end
  local id = i64(p + 0x11C8)
  local c = id ~= 0 and creature(world, id) or 0
  if c == 0 then log("%s: no companion", label) return end
  setup()
  local f = stat_fns()
  local v = ffi.cast("void*", c)
  log("%s stats: entity %d level %d isBoss %d maxHp %.3f armor %.3f resistance %.3f damage %.4f; flags %04X size %.3f %.3f %.3f",
      label, i32(c + 0x64), i32(c + 0x190), f.is_boss(v), max_hp(v), f.armor(v), f.resistance(v), f.damage(v),
      u16(c + 0x7E), f32(c + 0x80), f32(c + 0x84), f32(c + 0x88))
end

-- the player's bags (Creature+0x11DC): a vector of tabs (12 bytes each), a tab a vector of slots of 0x11C bytes (the count at +0, the item at +4)
local function bag_tab(p, t)
  local tabs = u32(p + 0x11DC)
  return u32(tabs + t * 12), u32(tabs + t * 12 + 4)
end
-- an ItemData with its padding bytes (2, 3, 0xF, 0x12, 0x13) zeroed: the game's copy leaves them as they were in the slot it writes to
local PADDING = { [2] = true, [3] = true, [0xF] = true, [0x12] = true, [0x13] = true }
local function item_bytes(a)
  local t = {}
  local p = ffi.cast("uint8_t*", a)
  for i = 0, ITEM_SIZE - 1 do t[i + 1] = PADDING[i] and 0 or p[i] end
  return t
end
local function bag_report(p, t, old)
  local first, last = bag_tab(p, t)
  local used, equal = 0, 0
  for a = first, last - 1, 0x11C do
    if i32(a) ~= 0 then
      used = used + 1
      if old then
        local cur = item_bytes(a + 4)
        local diff = {}
        for i = 1, ITEM_SIZE do if cur[i] ~= old[i] then diff[#diff + 1] = ("%X:%02X>%02X"):format(i - 1, old[i], cur[i]) end end
        if #diff == 0 then equal = equal + 1 end
        if u8(a + 4) == 19 and u8(a + 5) == old[2] then
          log("bag stack tab %d: count %d, %s; bytes outside the padding that differ from the old slot item: %s", t, i32(a), describe_item(a + 4),
              #diff == 0 and "none" or table.concat(diff, " ", 1, math.min(#diff, 12)))
        end
      end
    end
  end
  return (last - first) / 0x11C, used, equal
end

local pending = {}
local fight = { on = false, step = 0 }
local watch = { id = 0, alive = nil, time = nil }

-- A pet's sub_type from a number, or from a creature kind's id ("draconix:dragon_pet"): its type number in this world.
local function sub_of(text)
  if tonumber(text) then return tonumber(text) end
  for _, k in ipairs(kyubu.game.creature_kind_list and kyubu.game.creature_kind_list() or {}) do
    if k.id == text and k.number ~= 0 then return k.number end
  end
end

kyubu.command("pet_build_proto:equip", "equip <sub_type> <level> [xp] [material]: write that pet item into the pet slot", function(args, print)
  local sub, level, xp, mat = args:match("^%s*([%w_:]+)%s+(%d+)%s*(%d*)%s*(%d*)")
  sub = sub and sub_of(sub)
  if not sub then print("usage: equip <sub_type|kind id> <level> [xp] [material]") return end
  pending[#pending + 1] = { what = "equip", sub = sub, level = tonumber(level), xp = tonumber(xp) or 0, mat = tonumber(mat) or 0 }
  print("queued")
end)
kyubu.command("pet_build_proto:unequip", "unequip: clear the pet slot", function(_, print)
  pending[#pending + 1] = { what = "unequip" }
  print("queued")
end)
kyubu.command("pet_build_proto:mark", "mark: write a stand-in for a pet's name (upgrade entries) into the pet slot", function(_, print)
  pending[#pending + 1] = { what = "mark" }
  print("queued")
end)
kyubu.command("pet_build_proto:fillbag", "fillbag: fill every empty slot of the pets tab with a pet item", function(_, print)
  pending[#pending + 1] = { what = "fillbag" }
  print("queued")
end)
kyubu.command("pet_build_proto:swap", "swap <sub_type> <level> <xp> <material> <label>: creature_pet_item_equip on the player", function(args, print)
  local sub, level, xp, mat, label = args:match("^%s*([%w_:]+)%s+(%d+)%s+(%d+)%s+(%d+)%s+(%S+)")
  sub = sub and sub_of(sub)
  if not sub then print("usage: swap <sub_type|kind id> <level> <xp> <material> <label>") return end
  pending[#pending + 1] = { what = "swap", sub = sub, level = tonumber(level), xp = tonumber(xp), mat = tonumber(mat), label = label }
  print("queued")
end)
kyubu.command("pet_build_proto:kill", "kill: set the companion's hp to 0", function(_, print)
  pending[#pending + 1] = { what = "kill" }
  print("queued")
end)
kyubu.command("pet_build_proto:hurt", "hurt <hp>: set the companion's hp", function(args, print)
  local hp = args:match("^%s*(%d+)")
  if not hp then print("usage: hurt <hp>") return end
  pending[#pending + 1] = { what = "hurt", hp = tonumber(hp) }
  print("queued")
end)
kyubu.command("pet_build_proto:owner", "owner <level>: set the player's level", function(args, print)
  local level = args:match("^%s*(%d+)")
  if not level then print("usage: owner <level>") return end
  pending[#pending + 1] = { what = "owner", level = tonumber(level) }
  print("queued")
end)
kyubu.command("pet_build_proto:state", "state <label>: log the pet slot and the companion", function(args, print)
  pending[#pending + 1] = { what = "state", label = args:match("^%s*(%S+)") or "state" }
  print("queued")
end)

--, probe pet-ride-0720: the game's riding state, written and read raw (+0x68 mode, 106 = riding; +0x6C time in the mode;
-- +0x113C Pet Riding points; +0x1198 riding stamina; +0x5C state bits, 1 on the ground, 2 in water; +0x13BC height the fall began).
--   ride on <label>      start riding; each later change of the mode is logged as "ride <label>: mode A -> B"
--   ride off <label>     end the ride at once (mode 0), as eating or the glider does: in the air the rider falls
--   ride skill <n>       set the Pet Riding points
--   ride stamina <x>     set the riding stamina
--   ride drop <blocks>   lift the player that many blocks, velocity 0; "ride drop landed" when it is on the ground or in water again
--   ride heal <label>    full hp, no stun
--   ride log <label>     log the mode, stamina, hp, stun, height and ground state
local ride = { label = nil, mode = nil, drop = false, air = false }
kyubu.command("pet_build_proto:ride", "ride <on|off|skill|stamina|drop|heal|log> <value or label>: the riding state, raw", function(args, print)
  local op, value = args:match("^%s*(%a+)%s+(%S+)")
  if not op then print("usage: ride <on|off|skill|stamina|drop|heal|log> <value or label>") return end
  pending[#pending + 1] = { what = "ride", op = op, value = value }
  print("queued")
end)

-- Probes pet-ride-rule-0720 and player-stamina-0720: the loader's own ride rule and player stamina, called from Lua.
--   rule <yes|no|off|log> <label>   yes/no: pet_ride_rule(101, fn) with a rule that answers that; off: remove it; log: how often it was asked
--                                   and what it was told (race, pet_id, whether the query held a pet creature), "rule <label>: ..."
--   stam <hold value|off|log> <label>  holds the player's stamina each step with creature_stamina_set, lets it go, or logs it
local rule = { answer = false, calls = 0, last = nil }
local function rule_fn(q)
  rule.calls = rule.calls + 1
  rule.last = q
  return rule.answer
end
kyubu.command("pet_build_proto:rule", "rule <yes|no|off|log> <label>: pet_ride_rule(101) with a rule that says yes or no, or remove it", function(args, print)
  local op, label = args:match("^%s*(%a+)%s+(%S+)")
  if not op then print("usage: rule <yes|no|off|log> <label>") return end
  if op == "yes" or op == "no" then
    rule.answer = op == "yes"
    local ok, why = kyubu.game.pet_ride_rule(101, rule_fn)
    log("rule %s: set %s: %s %s", label, op, tostring(ok), tostring(why))
  elseif op == "off" then
    local ok, why = kyubu.game.pet_ride_rule(101, nil)
    log("rule %s: removed: %s %s", label, tostring(ok), tostring(why))
  else
    local q = rule.last
    log("rule %s: asked %d times, last race %s pet_id %s pet %s", label, rule.calls, q and tostring(q.race) or "-", q and tostring(q.pet_id) or "-",
        q and (q.pet and "yes" or "no") or "-")
  end
end)
local stam = { hold = nil }
kyubu.command("pet_build_proto:stam", "stam <hold value|off|log> <label>: the player's stamina", function(args, print)
  local words = {}
  for w in args:gmatch("%S+") do words[#words + 1] = w end
  local me = kyubu.game.creature_player()
  if words[1] == "hold" then
    stam.hold = tonumber(words[2])
    local ok, why = kyubu.game.creature_stamina_set(me, stam.hold)
    log("stam %s: hold %s: %s %s", words[3] or "-", words[2], tostring(ok), tostring(why))
  elseif words[1] == "off" then
    stam.hold = nil
    log("stam %s: off", words[2] or "-")
  else
    log("stam %s: value %.3f", words[2] or "-", kyubu.game.creature_stamina_get(me) or -1)
  end
end)
kyubu.hook_mid("cube::World::worldStepSite", function()
  if stam.hold then kyubu.game.creature_stamina_set(kyubu.game.creature_player(), stam.hold) end
end)

kyubu.command("pet_build_proto:flag", "flag <disarmed|unseen> <0|1> <label>: creature_set_flags on the player", function(args, print)
  local name, v, label = args:match("^%s*(%a+)%s+([01])%s+(%S+)")
  if not name then print("usage: flag <disarmed|unseen> <0|1> <label>") return end
  local me = kyubu.game.creature_player()
  if name == "disarmed" then
    local ok, why = me:set_flags({ disarmed = v == "1" })
    log("flag %s: disarmed %s: %s %s", label, v, tostring(ok), tostring(why))
  else
    kyubu.channel.send("pet_build_proto:unseen", kyubu.channel.SERVER, { id = me:get().id, on = v == "1", label = label })
  end
end)

kyubu.command("pet_build_proto:read", "read <label>: creature_pet_item_get on this side and the server side, next to the raw slot", function(args, print)
  pending[#pending + 1] = { what = "read", label = args:match("^%s*(%S+)") or "read" }
  print("queued")
end)

kyubu.command("pet_build_proto:stats", "stats <label>: log the companion's isBoss, max hp, armor, resistance, damage, flags, size", function(args, print)
  pending[#pending + 1] = { what = "stats", label = args:match("^%s*(%S+)") or "stats" }
  print("queued")
end)
kyubu.command("pet_build_proto:slime", "slime <entity> <level> [count]: spawn still hostile creatures for the pet to fight", function(args, print)
  local race, level, count = args:match("^%s*(%d+)%s+(%d+)%s*(%d*)")
  if not race then print("usage: slime <entity> <level> [count]") return end
  local _, p = game()
  if p == 0 then print("no player") return end
  local ok, why = kyubu.channel.send("pet_build_proto:slime", kyubu.channel.SERVER, {
    race = tonumber(race), level = tonumber(level), count = tonumber(count) or 1,
    owner = i64(p + 0x08), x = i64(p + 0x10), y = i64(p + 0x18), z = i64(p + 0x20) })
  fight.on = true
  print(ok and "sent" or ("not sent: " .. tostring(why)))
end)

kyubu.command("pet_build_proto:hitboss", "hitboss <creature id|0> [damage]: the owner hits that creature (for 1, or damage) every 50 steps (0 stops)", function(args, print)
  local a, b = args:match("^%s*(-?%d+)%s*(%S*)")
  local id = tonumber(a)
  if not id then print("usage: hitboss <creature id|0> [damage]") return end
  local _, p = game()
  if p == 0 then print("no player") return end
  local ok, why = kyubu.channel.send("pet_build_proto:hitboss", kyubu.channel.SERVER, { owner = i64(p + 0x08), id = id, damage = tonumber(b) or 1 })
  print(ok and "sent" or ("not sent: " .. tostring(why)))
end)

-- Probe pet-rooted-0720: root <what> <a> <b> <label> [dy] (dy: blocks north of the owner for hold and walk), what flags (a = 1 or 0), getflags, hold and walk (a = blocks east of the owner, b = steps),
-- killhit, petkill; the server side does the work inside a World step and logs "pbpr: <label> done"
kyubu.command("pet_build_proto:root", "root <flags|getflags|hold|walk|killhit|hurthit|petkill> [a] [b] <label>: the rooted-companion jobs (server side)", function(args, print)
  local what, rest = args:match("^%s*(%S+)%s*(.*)")
  if not what then print("usage: root <what> [a] [b] <label>") return end
  local a, b, label, dy
  if what == "flags" or what == "hurthit" then a, label = rest:match("^(%d+)%s+(%S+)")
  elseif what == "hold" or what == "walk" then a, b, label, dy = rest:match("^(%-?%d+)%s+(%d+)%s+(%S+)%s*(%-?%d*)")
  else label = rest:match("^(%S+)") end
  if not label then print("usage: root <what> [a] [b] <label>") return end
  local _, p = game()
  if p == 0 then print("no player") return end
  local pet = i64(p + 0x11C8)
  local ok, why = kyubu.channel.send("pet_build_proto:rooted", kyubu.channel.SERVER, {
    what = what, label = label, set = tonumber(a), dx = tonumber(a) or 0, dy = tonumber(dy) or 0, n = tonumber(b) or 0, pet = pet, owner = i64(p + 0x08),
    x = i64(p + 0x10), y = i64(p + 0x18), z = i64(p + 0x20) })
  print(ok and "sent" or ("not sent: " .. tostring(why)))
end)

-- Probe pet-despawn-0720: far <spawn|check|tp> ...: a still creature that nobody fights, and the player moved away from it
--   far spawn <label>          the server spawns a still slime (entity 38) 6 blocks north of the player; no owner hits it
--   far check <label>          the server logs whether it is still in the World
--   far tp <dx> <steps> <label> the player is written dx blocks east of where it stood at the first tp, every World step for <steps> steps
-- (a mod's creature_teleport, with the velocity zeroed); the server side logs "pbpf: <label> done"
local tp = { home = nil, job = nil }
kyubu.command("pet_build_proto:far", "far <spawn|check|tp> ...: the despawn-distance probe", function(args, print)
  local what, rest = args:match("^%s*(%S+)%s*(.*)")
  local _, p = game()
  if p == 0 then print("no player") return end
  if what == "tp" then
    local dx, n, label = rest:match("^(%-?%d+)%s+(%d+)%s+(%S+)")
    if not label then print("usage: far tp <dx> <steps> <label>") return end
    if not tp.home then tp.home = { i64(p + 0x10), i64(p + 0x18), i64(p + 0x20) } end
    tp.job = { dx = tonumber(dx), n = tonumber(n), k = 0, label = label }
    print("queued")
  elseif what == "spawn" or what == "check" then
    local label = rest:match("^(%S+)") or what
    local ok, why = kyubu.channel.send("pet_build_proto:far", kyubu.channel.SERVER, {
      what = what, label = label, x = i64(p + 0x10), y = i64(p + 0x18), z = i64(p + 0x20) })
    print(ok and "sent" or ("not sent: " .. tostring(why)))
  else print("usage: far <spawn|check|tp> ...") end
end)

kyubu.channel.register("pet_build_proto:fightend", function() fight.on = false; fight.step = 0 end)

local function run(job)
  local world, p = game()
  assert(p ~= 0, "no player")
  if job.what == "equip" then
    local item = ffi.cast("uint8_t*", p + PET_ITEM)
    ffi.fill(item, ITEM_SIZE, 0)
    item[0] = 0x13
    item[1] = job.sub
    ffi.cast("uint32_t*", p + PET_ITEM + 4)[0] = job.xp
    item[0xD] = job.mat
    ffi.cast("int16_t*", p + PET_ITEM + 0x10)[0] = job.level
    log("equip: wrote %s", describe_item(p + PET_ITEM))
  elseif job.what == "mark" then
    local item = ffi.cast("uint8_t*", p + PET_ITEM)
    ffi.fill(item + 0x14, 0x20 * 5, 0x5A)
    ffi.cast("uint32_t*", item + 0x114)[0] = 5
    log("mark: slot now %s", describe_item(p + PET_ITEM))
  elseif job.what == "fillbag" then
    local first, last = bag_tab(p, 3)
    local n = 0
    for a = first, last - 1, 0x11C do
      if i32(a) == 0 then
        ffi.fill(ffi.cast("void*", a), 0x11C, 0)
        ffi.cast("int32_t*", a)[0] = 1
        local it = ffi.cast("uint8_t*", a + 4)
        it[0] = 0x13
        it[1] = 200
        ffi.cast("int16_t*", a + 4 + 0x10)[0] = 1
        n = n + 1
      end
    end
    local size, used = bag_report(p, 3)
    log("fillbag: %d slots filled; pets tab %d slots, %d used", n, size, used)
  elseif job.what == "swap" then
    local old = item_bytes(p + PET_ITEM)
    local size0, used0, equal0 = bag_report(p, 3, old)
    log("%s: before: slot %s; pets tab %d slots, %d used, %d equal to the slot item", job.label, describe_item(p + PET_ITEM), size0, used0, equal0)
    local me = kyubu.game.creature_player()
    local ok, why = me:equip_pet({ type = 19, sub_type = job.sub, level = job.level, modifier = job.xp, material = job.mat })
    log("%s: equip_pet -> %s %s", job.label, tostring(ok), tostring(why))
    local size1, used1, equal1 = bag_report(p, 3, old)
    log("%s: after: slot %s; pets tab %d slots, %d used, %d equal to the old slot item; pet id %d", job.label, describe_item(p + PET_ITEM), size1, used1, equal1, i64(p + 0x11C8))
    log("%s done", job.label)
  elseif job.what == "unequip" then
    ffi.fill(ffi.cast("void*", p + PET_ITEM), ITEM_SIZE, 0)
    log("unequip: slot cleared (pet id %d)", i64(p + 0x11C8))
  elseif job.what == "kill" then
    local id = i64(p + 0x11C8)
    local c = id ~= 0 and creature(world, id) or 0
    assert(c ~= 0, "no companion")
    ffi.cast("float*", c + 0x16C)[0] = 0
    log("kill: companion %d hp set to 0", id)
  elseif job.what == "hurt" then
    local id = i64(p + 0x11C8)
    local c = id ~= 0 and creature(world, id) or 0
    assert(c ~= 0, "no companion")
    ffi.cast("float*", c + 0x16C)[0] = job.hp
    log("hurt: companion %d hp set to %d", id, job.hp)
  elseif job.what == "owner" then
    ffi.cast("int32_t*", p + 0x190)[0] = job.level
    log("owner: level set to %d", job.level)
  elseif job.what == "stats" then
    stats(job.label)
    log("%s done", job.label)
  elseif job.what == "read" then
    local function show(side, t, why)
      if not t then log("%s: %s creature_pet_item_get -> nil %s", job.label, side, tostring(why)) return end
      log("%s: %s pet_item type %d sub %d rarity %d material %d modifier %d level %d", job.label, side, t.type, t.sub_type, t.rarity, t.material, t.modifier, t.level)
    end
    local me = kyubu.game.creature_player()
    show("client", kyubu.game.creature_pet_item_get(me))
    show("client(method)", me:pet_item())
    log("%s: raw %s", job.label, describe_item(p + PET_ITEM))
    kyubu.channel.send("pet_build_proto:read", kyubu.channel.SERVER, { id = me:get().id, label = job.label })
  elseif job.what == "state" then
    state(job.label)
    log("%s done", job.label)
  elseif job.what == "ride" then
    setup()
    if job.op == "on" then
      ffi.cast("uint8_t*", p + 0x68)[0] = 106
      ffi.cast("int32_t*", p + 0x6C)[0] = 0
      ride.label, ride.mode = job.value, 106
      log("ride %s: on", job.value)
    elseif job.op == "off" then   -- the mode the game leaves a ride with when the rider eats or opens the glider: off at once, in the air too
      ffi.cast("uint8_t*", p + 0x68)[0] = 0
      ffi.cast("int32_t*", p + 0x6C)[0] = 0
      log("ride off %s: mode 0, z %.2f", job.value, i64(p + 0x20) / 65536)
    elseif job.op == "skill" then
      ffi.cast("int32_t*", p + 0x113C)[0] = tonumber(job.value)
      log("ride skill: %d", i32(p + 0x113C))
    elseif job.op == "stamina" then
      ffi.cast("float*", p + 0x1198)[0] = tonumber(job.value)
      log("ride stamina: %.4f", f32(p + 0x1198))
    elseif job.op == "drop" then
      ffi.cast("int64_t*", p + 0x20)[0] = ffi.cast("int64_t*", p + 0x20)[0] + tonumber(job.value) * 65536
      ffi.fill(ffi.cast("void*", p + 0x34), 12, 0)
      ride.drop, ride.air = true, false
      log("ride drop: up %s blocks, hp %.1f of %.1f, z %.2f", job.value, f32(p + 0x16C), max_hp(ffi.cast("void*", p)), i64(p + 0x20) / 65536)
    elseif job.op == "heal" then
      ffi.cast("float*", p + 0x16C)[0] = max_hp(ffi.cast("void*", p))
      ffi.cast("int32_t*", p + 0x12C)[0] = 0
      log("ride heal %s: hp %.1f", job.value, f32(p + 0x16C))
    elseif job.op == "log" then
      local mode = u8(p + 0x68)
      log("ride %s: mode %d %s, stamina %.4f, hp %.1f of %.1f, stun %d, z %.2f, fall start %.2f, state bits 0x%X", job.value, mode,
          mode == 106 and "riding" or "not riding", f32(p + 0x1198), f32(p + 0x16C), max_hp(ffi.cast("void*", p)), i32(p + 0x12C),
          i64(p + 0x20) / 65536, f32(p + 0x13BC), u32(p + 0x5C))
    else
      log("ride: unknown op %s", job.op)
    end
  end
end

-- the per-step watch: the player's pet id, the companion's hp and time since ability
local steps = 0
local id, err = kyubu.hook_mid("cube::World::worldStepSite", function()
  if tp.job then
    local ok, why = pcall(function()
      local _, p = game()
      if p == 0 then return end
      local j = tp.job
      local ffi_p = ffi.cast("int64_t*", p + 0x10)
      ffi_p[0] = tp.home[1] + j.dx * 65536
      ffi_p[1] = tp.home[2]
      ffi_p[2] = tp.home[3]
      ffi.fill(ffi.cast("void*", p + 0x34), 12, 0)  -- velocity (cuwo 0x24 + 0x10)
      j.k = j.k + 1
      if j.k == 1 or j.k == j.n then log("far tp %s: step %d, player at %.2f %.2f %.2f", j.label, j.k, i64(p + 0x10) / 65536, i64(p + 0x18) / 65536, i64(p + 0x20) / 65536) end
      if j.k >= j.n then tp.job = nil log("far tp %s done", j.label) end
    end)
    if not ok then log("far tp FAILED: %s", tostring(why)) tp.job = nil end
  end
  if #pending > 0 then
    local job = table.remove(pending, 1)
    local ok, why = pcall(run, job)
    if not ok then log("%s FAILED: %s", job.what, tostring(why)) end
  end
  local ok, why = pcall(function()
    local world, p = game()
    if p == 0 then return end
    steps = steps + 1
    if ride.label and u8(p + 0x68) ~= ride.mode then
      log("ride %s: mode %d -> %d (stamina %.4f)", ride.label, ride.mode, u8(p + 0x68), f32(p + 0x1198))
      ride.mode = u8(p + 0x68)
    end
    if ride.drop then
      local bits = u32(p + 0x5C)
      if bit.band(bits, 3) == 0 then
        ride.air = true
      elseif ride.air then
        ride.drop = false
        log("ride drop landed: mode %d, hp %.1f, stun %d, z %.2f, state bits 0x%X", u8(p + 0x68), f32(p + 0x16C), i32(p + 0x12C), i64(p + 0x20) / 65536, bits)
      end
    end
    if fight.on then
      fight.step = fight.step + 1
      local fid = i64(p + 0x11C8)
      local fc = fid ~= 0 and creature(world, fid) or 0
      if fc ~= 0 and fight.step % 60 == 1 then
        log("fight: pet at %.2f %.2f %.2f (player %.2f %.2f %.2f), hp %.2f", i64(fc + 0x10) / 65536, i64(fc + 0x18) / 65536, i64(fc + 0x20) / 65536,
            i64(p + 0x10) / 65536, i64(p + 0x18) / 65536, i64(p + 0x20) / 65536, f32(fc + 0x16C))
      end
    end
    local pid = i64(p + 0x11C8)
    if pid ~= watch.id then
      log("watch: pet id %d -> %d at step %d", watch.id, pid, steps)
      watch.id, watch.alive, watch.time = pid, nil, nil
    end
    if pid ~= 0 then
      local c = creature(world, pid)
      if c == 0 then
        if watch.alive ~= "gone" then log("watch: creature %d is not in the map", pid) watch.alive = "gone" end
      else
        local alive = f32(c + 0x16C) > 0
        if alive ~= watch.alive then
          log("watch: companion %d %s%s (hp %.2f, time %d, level %d, item level %d xp %d)", pid, alive and "alive" or "dead", (alive and watch.alive == false) and " REVIVED" or "",
              f32(c + 0x16C), i32(c + 0x6C), i32(c + 0x190), ffi.cast("int16_t*", p + PET_ITEM + 0x10)[0], u32(p + PET_ITEM + 4))
          watch.alive = alive
        end
        if not alive then
          local t = i32(c + 0x6C)
          if watch.time == nil or t - watch.time >= 4000 then log("watch: dead companion time since ability %d ms", t) watch.time = t end
        end
      end
    end
  end)
  if not ok then log("watch FAILED: %s", tostring(why)) end
end)
log("worldStepSite hook %s", id and "installed" or ("FAILED: " .. tostring(err)))

local sid, serr = kyubu.hook_mid("cube::World::initCompanionEndSite", function(ctx)
  local ok, why = pcall(function()
    local ebp = num(ctx.ebp)
    local ret = u32(ebp + 4)
    -- the exe is relocated: the site's address minus its file address is the shift of every code address
    local shift = num(assert(kyubu.symbol("cube::World::initCompanionEndSite"))) - 0x5EEA1F
    local kind = ({ [0x60E6BD] = "rebuild", [0x60E901] = "new companion", [0x617012] = "taming feed" })[ret - shift] or "unknown"
    log("initCompanion end: caller 0x%08X = file 0x%08X (%s), owner id %d, world 0x%08X", ret, ret - shift, kind, i64(ebp + 8), u32(ebp - 0x14))
    describe(num(ctx.edi), "built")
  end)
  if not ok then log("initCompanionEndSite FAILED: %s", tostring(why)) end
end)
log("initCompanionEndSite hook %s", sid and "installed" or ("FAILED: " .. tostring(serr)))
log("ready")

--, probe rider-flags-raw-0720 (before the candidate entries are raised): the loader's DISARMED hook body, written in Lua on the
-- still-candidate sites, to see that they do what the loader's C++ will do.
--   disarmed: attackInputSite sets the controller's build-mode byte (+0x800704) so the attacks block is skipped, attackBlockEndSite puts it back.
--   raw disarm <0|1> <label>, raw log <label>
local raw = { disarm = false, build = nil, n = { atk = 0, atk_end = 0 } }
local function raw_hook(name, fn)
  local id, err = kyubu.hook_mid(name, fn)
  log("raw hook %s: %s", name, id and "installed" or tostring(err))
end
raw_hook("cube::GameController::attackInputSite", function(ctx)
  raw.n.atk = raw.n.atk + 1
  if raw.disarm then
    raw.build = u8(ctx.edi + 0x800704)
    ffi.cast("uint8_t*", ctx.edi + 0x800704)[0] = 1
  end
end)
raw_hook("cube::GameController::attackBlockEndSite", function(ctx)
  raw.n.atk_end = raw.n.atk_end + 1
  if raw.build ~= nil then
    ffi.cast("uint8_t*", ctx.edi + 0x800704)[0] = raw.build
    raw.build = nil
  end
end)
-- The loader's FLYING hook body on the still-candidate sites: gravityStartSite ([EBP-0x2B14] the creature, before every gravity path) holds the
-- written vertical velocity, gravityEndSite puts it back and keeps the fall start at the height.
--   raw fly <0|1> <label>, raw vz <blocks/s> <label>, raw lift <blocks> <label>, raw watch <game ms> <label>,
--   raw drop <blocks>:<game ms> <label> (a lift and a watch that start in the same step)
local VEL_Z, POS_Z, FALL_START, HP = 0x3C, 0x20, 0x13BC, 0x16C
local fly = { on = false, vz = 0, saved = nil, lift = nil, watch = nil }
local function raw_player()
  local gc = u32(num(assert(kyubu.symbol("cube::game_controller"))))
  return gc ~= 0 and u32(gc + GC_PLAYER) or 0
end
raw_hook("cube::World::gravityStartSite", function(ctx)
  local c = u32(ctx.ebp - 0x2B14)
  if c == 0 or c ~= raw_player() then return end
  if fly.lift then
    ffi.cast("int64_t*", c + POS_Z)[0] = ffi.cast("int64_t*", c + POS_Z)[0] + math.floor(fly.lift.blocks * 65536)
    ffi.cast("float*", c + VEL_Z)[0] = 0
    log("raw lift %s: applied, z %.2f", fly.lift.label, i64(c + POS_Z) / 65536)
    if fly.lift.ms then fly.watch = { ms = fly.lift.ms, label = fly.lift.label, t = 0 } end
    fly.lift = nil
  end
  if fly.on then
    ffi.cast("float*", c + VEL_Z)[0] = fly.vz
    fly.saved = fly.vz
  end
  local w = fly.watch
  if w then
    if not w.z0 then w.z0, w.hp0 = i64(c + POS_Z) / 65536, f32(c + HP) end
    w.t = w.t + i32(ctx.ebp + 8)
    if w.t >= w.ms then
      local z, hp = i64(c + POS_Z) / 65536, f32(c + HP)
      local dz = z - w.z0
      log("raw watch %s: %s, %s; z %.3f to %.3f in %d ms (%.2f blocks/s), hp %.1f to %.1f, fall start %.2f, vz %.2f", w.label,
          math.abs(dz) <= 0.05 and "flat" or (dz > 0 and "up" or "down"), hp < w.hp0 - 0.5 and "hp lost" or "hp kept",
          w.z0, z, w.t, dz * 1000 / w.t, w.hp0, hp, f32(c + FALL_START), f32(c + VEL_Z))
      fly.watch = nil
    end
  end
end)
raw_hook("cube::World::gravityEndSite", function(ctx)
  if fly.saved == nil or ctx.esi ~= raw_player() then return end
  ffi.cast("float*", ctx.esi + VEL_Z)[0] = fly.saved
  ffi.cast("float*", ctx.esi + FALL_START)[0] = i64(ctx.esi + POS_Z) / 65536
  fly.saved = nil
end)
-- Probe flag-flying: the loader's KY_CREATURE_FLYING holds the velocity; this mod only writes it each World step, as a mod using the flag does.
raw_hook("cube::World::worldStepSite", function()
  if not fly.api then return end
  local p = raw_player()
  if p ~= 0 then ffi.cast("float*", p + VEL_Z)[0] = fly.vz end
end)
kyubu.command("pet_build_proto:raw", "raw <disarm|fly|flag|vz|lift|drop|watch|log> <value> <label>: the rider-flag prototype", function(args, print)
  local op, value, label = args:match("^%s*(%a+)%s+(%S+)%s*(%S*)")
  if not op then print("usage: raw <disarm|fly|flag|vz|lift|drop|watch|log> <value> <label>") return end
  if op == "disarm" then raw.disarm = value == "1" log("raw disarm: %s", value == "1" and "on" or "off")
  elseif op == "fly" then fly.on = value == "1" fly.saved = nil log("raw fly %s: %s", label, fly.on and "on" or "off")
  elseif op == "flag" then
    fly.api = value == "1"
    local ok, why = kyubu.game.creature_player():set_flags({ flying = fly.api })
    log("raw flag %s: flying %s: %s %s", label, value, tostring(ok), tostring(why))
  elseif op == "vz" then fly.vz = tonumber(value) log("raw vz %s: %.2f", label, fly.vz)
  elseif op == "lift" then fly.lift = { blocks = tonumber(value), label = label }
  elseif op == "drop" then
    local blocks, ms = value:match("^([%d.]+):(%d+)$")
    fly.lift = { blocks = tonumber(blocks), ms = tonumber(ms), label = label }
  elseif op == "watch" then fly.watch = { ms = tonumber(value), label = label, t = 0 }
  else
    local _, p = game()
    local gc = u32(num(assert(kyubu.symbol("cube::game_controller"))))
    log("raw log %s: attack block entries %d, ends %d, build byte %d; hp %.1f, mode %d, stun %d",
        value, raw.n.atk, raw.n.atk_end, u8(gc + 0x800704), f32(p + 0x16C), u8(p + 0x68), i32(p + 0x12C))
  end
end)


-- The local player's stacks of one item kind, over every bag tab.
--   bags <type> <sub_type>   watch them: each change is logged as "bags: type T sub S: A -> B stack(s), N item(s)" (the first from -1)
local bags = { type = nil, sub = nil, stacks = -1, items = -1, step = 0 }
local function bag_count(p, ty, sub)
  local tabs, tabs_end = u32(p + 0x11DC), u32(p + 0x11E0)
  local stacks, items = 0, 0
  if tabs == 0 or tabs_end < tabs or tabs_end - tabs > 12 * 16 then return 0, 0 end
  for t = tabs, tabs_end - 12, 12 do
    local first, last = u32(t), u32(t + 4)
    if first ~= 0 and last >= first and last - first <= 0x11C * 512 then
      for a = first, last - 1, 0x11C do
        local n = i32(a)
        if n ~= 0 and u8(a + 4) == ty and u8(a + 5) == sub then
          stacks = stacks + 1
          items = items + n
        end
      end
    end
  end
  return stacks, items
end
kyubu.command("pet_build_proto:bags", "bags <type> <sub_type>: log each change of the player's stacks of that item", function(args, print)
  local ty, sub = args:match("^%s*(%d+)%s+(%d+)")
  if not ty then print("usage: bags <type> <sub_type>") return end
  bags.type, bags.sub, bags.stacks, bags.items = tonumber(ty), tonumber(sub), -1, -1
  print("watching")
end)
local bid, berr = kyubu.hook_mid("cube::World::worldStepSite", function()
  if not bags.type then return end
  bags.step = bags.step + 1
  if bags.step % 10 ~= 0 then return end
  local _, p = game()
  if p == 0 then return end
  local s, n = bag_count(p, bags.type, bags.sub)
  if s ~= bags.stacks or n ~= bags.items then
    log("bags: type %d sub %d: %d -> %d stack(s), %d item(s)", bags.type, bags.sub, bags.stacks, s, n)
    bags.stacks, bags.items = s, n
  end
end)
if not bid then log("bags watch hook: %s", tostring(berr)) end
