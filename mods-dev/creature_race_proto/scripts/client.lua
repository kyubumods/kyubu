-- creature_race_proto, client side (probes creature-race-above-155-*). Console commands:
--   creature_race_proto:spawn <tag> <race> [behavior] [quest]   ask the server side for a creature 7 blocks south of the player
--   creature_race_proto:hold <tag> / release                    keep it 6 blocks ahead on the crosshair (the game then shows its plate)
--   creature_race_proto:hit <tag> <damage>                      the player hits it (server side, the game's own hitCreature)
--   creature_race_proto:read <label>                            every creature of this side's World with a type above 155
--   creature_race_proto:pet <race>                              equip a pet item (type 19) of that sub type
--   creature_race_proto:petread <label>                         the pet item and the companion the game built from it
-- Each logs "crp: ..." and ends with "crp: <label> done".
local ffi = require("ffi")
local U = 65536
local g = kyubu.game
local function say(fmt, ...) kyubu.info("crp: " .. fmt:format(...)) end
local function num(p) return tonumber(ffi.cast("uint32_t", p)) end

local by_id
local function address(id)
  local gc = ffi.cast("uint32_t*", num(assert(kyubu.symbol("cube::game_controller"))))[0]
  if gc == 0 then return 0 end
  by_id = by_id or ffi.cast("void*(__thiscall*)(void*, const int64_t*)", num(assert(kyubu.symbol("cube::World::creatureByID"))))
  local c = by_id(ffi.cast("void*", gc + 0x2E4), ffi.new("int64_t[1]", id))
  return c ~= nil and num(c) or 0
end

-- the part models of the appearance (Creature+0x78): head, hair, hand, foot, body, tail, shoulder2, wing
local function parts(a)
  if a == 0 then return "?" end
  local t = {}
  for off = 0x14, 0x22, 2 do t[#t + 1] = tostring(ffi.cast("int16_t*", a + 0x78 + off)[0]) end
  return table.concat(t, " ")
end

local function player()
  return g.creature_player()
end

local function ask(m)
  local p = player()
  if p then m.player = p:get().id end
  local ok, why = kyubu.channel.send("creature_race_proto:ask", kyubu.channel.SERVER, m)
  if not ok then say("send FAILED: %s", tostring(why)) end
end

kyubu.command("creature_race_proto:spawn", "spawn <tag> <race> [behavior] [quest]", function(args)
  local tag, race, behavior, quest = args:match("^(%S+)%s+(%d+)%s*(%S*)%s*(%S*)$")
  local p = player()
  if not tag or not p then say("usage, or no player") return end
  local pos = p:get().pos
  ask({ what = "spawn", tag = tag, race = tonumber(race), behavior = behavior ~= "" and behavior or "still",
        quest = quest == "quest" or nil, x = pos.x, y = pos.y - 7 * U, z = pos.z + U })
end)

kyubu.command("creature_race_proto:hold", "hold <tag>", function(args)
  local p = player()
  local s, i = p:state(), p:get()
  local h = math.sqrt(s.aim.x * s.aim.x + s.aim.y * s.aim.y)
  if h < 0.1 then say("hold FAILED: looking straight up or down") return end
  ask({ what = "hold", tag = args, x = i.pos.x + math.floor(s.aim.x / h * 6 * U), y = i.pos.y + math.floor(s.aim.y / h * 6 * U),
        z = i.pos.z + U })
end)

kyubu.command("creature_race_proto:release", "release", function() ask({ what = "release" }) end)

kyubu.command("creature_race_proto:hit", "hit <tag> <damage>", function(args)
  local tag, damage = args:match("^(%S+)%s+(%d+)$")
  ask({ what = "hit", tag = tag, damage = tonumber(damage) })
end)

kyubu.command("creature_race_proto:read", "read <label>", function(label)
  local n = 0
  for _, c in ipairs(g.creature_list() or {}) do
    local i = c:get()
    if i and i.type > 155 then
      n = n + 1
      local a = address(i.id)
      local box = c:state()
      say("%s: id %d type %d hostile %d level %d hp %.1f max %.1f owner %d name '%s' parts %s box %.2f %.2f %.2f", label, i.id, i.type,
          i.hostile, i.level, i.hp, i.max_hp, i.owner_id, tostring(g.creature_name_get(c)), parts(a),
          a ~= 0 and ffi.cast("float*", a + 0x80)[0] or -1, a ~= 0 and ffi.cast("float*", a + 0x84)[0] or -1,
          a ~= 0 and ffi.cast("float*", a + 0x88)[0] or -1)
    end
  end
  say("%s: %d above 155", label, n)
  say("%s done", label)
end)

kyubu.command("creature_race_proto:pet", "pet <race>", function(args)
  local ok, why = g.creature_pet_item_equip(player(), { type = 19, sub_type = tonumber(args), level = 1 })
  say("pet %s -> %s", args, tostring(ok or why))
end)

kyubu.command("creature_race_proto:petread", "petread <label>", function(label)
  local p = player()
  local item = g.creature_pet_item_get(p)
  local i = p:get()
  say("%s: pet item type %s sub %s level %s; pet id %d", label, tostring(item and item.type), tostring(item and item.sub_type),
      tostring(item and item.level), i.pet_id)
  if i.pet_id ~= 0 then
    local c = g.creature_find(i.pet_id)
    if c then
      local k = c:get()
      say("%s: companion type %d hostile %d hp %.1f max %.1f parts %s", label, k.type, k.hostile, k.hp, k.max_hp, parts(address(k.id)))
    end
  end
  say("%s done", label)
end)

-- First-draw cost: Model::draw is timed per model. `time start` before the creature exists, `time mark` just before
-- it is spawned (models first drawn after the mark are its pieces), `time report` once they have been drawn ten times.
ffi.cdef("int QueryPerformanceCounter(int64_t*); int QueryPerformanceFrequency(int64_t*);")
local models, marked, hooked = {}, false, false
local tick, freq = ffi.new("int64_t[1]"), ffi.new("int64_t[1]")
local function now_us()
  ffi.C.QueryPerformanceCounter(tick)
  return tonumber(tick[0]) * 1e6 / tonumber(freq[0])
end

kyubu.command("creature_race_proto:time", "time start|mark|report", function(what)
  if what == "start" and not hooked then
    hooked = true
    ffi.C.QueryPerformanceFrequency(freq)
    kyubu.hook("Model::draw", "void(__thiscall*)(void*)", function(nxt, model)
      local key = num(model)
      local m = models[key]
      if not m then m = { n = 0, after = marked } models[key] = m end
      if m.n >= 10 then return nxt(model) end
      m.n = m.n + 1
      local t = now_us()
      nxt(model)
      local d = now_us() - t
      if m.n == 1 then m.first = d elseif m.n == 10 then m.tenth = d end
    end)
    say("time: hooked")
  elseif what == "mark" then
    marked = true
    say("time: marked")
  elseif what == "report" then
    local n, first, tenth, worst, before = 0, 0, 0, 0, 0
    for _, m in pairs(models) do
      if not m.after then
        before = before + 1
      elseif m.tenth then
        n, first, tenth = n + 1, first + m.first, tenth + m.tenth
        if m.first > worst then worst = m.first end
      end
    end
    say("time: %d models seen before the mark; %d new ones drawn 10 times: first draws %.1f us together (worst %.1f), tenth draws %.1f us together",
        before, n, first, worst, tenth)
    say("time done")
  end
end)

-- "player in the world" waits for a player with a height and for the server side to answer a ping: on a joined client the
-- channels come up after the connection, and the player stands at z 0 until its zone is there.
local entered, answered, frames = false, false, 0
kyubu.channel.register("creature_race_proto:pong", function() answered = true end)
kyubu.on("frame.begin", function()
  if entered then return end
  local p = player()
  local i = p and p:get()
  if not i or i.pos.z == 0 then return end
  if not answered then
    frames = frames + 1
    if frames % 30 == 1 then
      local ok, why = kyubu.channel.send("creature_race_proto:ask", kyubu.channel.SERVER, { what = "ping" })
      if frames % 600 == 1 then say("ping %s", tostring(ok or why)) end
    end
    return
  end
  entered = true
  say("player in the world at %.1f %.1f %.1f", i.pos.x / U, i.pos.y / U, i.pos.z / U)
end)
