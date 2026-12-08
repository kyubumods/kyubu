-- creature_race_proto, server side (probes creature-race-above-155-*).
-- creature_spawn takes only the game's own types, so the number is written by a hook on creature_appearance_for_type before the
-- game's switch reads it: the switch then falls through and the appearance stays as the constructor made it.
local U = 65536
local g = kyubu.game
local function say(fmt, ...) kyubu.info("crps: " .. fmt:format(...)) end

local armed
kyubu.hook("creature_appearance_for_type", "void(__cdecl*)(uint32_t*, void*, const void*)", function(nxt, kind, appearance, style)
  if armed then
    kind[0] = armed
    armed = nil
  end
  return nxt(kind, appearance, style)
end)

local made = {}    -- tag -> { c =, id =, race =, hp = }
local jobs = {}    -- run one a World step: spawn and hit need to be inside one
local held         -- { tag =, x =, y =, z = }: kept on that point (the crosshair, for the plate)

local function slime_type()
  for _, v in ipairs(assert(g.enum("cube::EntityType"))) do
    if v.name == "GREEN_SLIME" then return v.value end
  end
  error("no GREEN_SLIME")
end

local function spawn(m, conn)
  local over = m.race > 155
  if over then armed = m.race end
  local t = { type = over and slime_type() or m.race, hostile = 1, level = 1, behavior = m.behavior, yaw = 180,
              pos = { x = m.x, y = m.y, z = m.z } }
  if m.quest then t.quest_zone = { math.floor(m.x / U / 256), math.floor(m.y / U / 256) } end
  local c, why = g.creature_spawn(t)
  if not c then say("%s: spawn FAILED: %s", m.tag, tostring(why)) return end
  if armed then say("%s: spawn FAILED: the hook did not run", m.tag) armed = nil return end
  if over then
    local ok, why2 = c:set_box(2, 2, 2.5)
    if not ok then say("%s: set_box FAILED: %s", m.tag, tostring(why2)) end
    ok, why2 = g.creature_name_set(c, "Probe" .. m.race)
    if not ok then say("%s: name FAILED: %s", m.tag, tostring(why2)) end
    c:set_state({ hp = c:get().max_hp })
  end
  local i = c:get()
  made[m.tag] = { c = c, id = i.id, race = i.type, hp = i.hp }
  say("%s: spawned id %d type %d hp %.1f max %.1f box %s quest %s", m.tag, i.id, i.type, i.hp, i.max_hp,
      over and "2x2x2.5" or "the game's", tostring(m.quest or false))
end

local function hit(m)
  local e = made[m.tag]
  local player = g.creature_find(m.player)
  if not e or not e.c:valid() or not player then say("%s: hit FAILED: no creature or player", m.tag) return end
  local before = player:get()
  local ok, landed = g.hit(player, e.c, { damage = m.damage, ignore_defense = true })
  local after = player:get()
  local hp = e.c:valid() and e.c:get().hp or 0
  say("%s: hit for %.0f -> landed %s %s; type %d hp %.1f; player level %d xp %d -> level %d xp %d", m.tag, m.damage, tostring(ok),
      tostring(landed or ""), e.race, hp, before.level, before.xp, after.level, after.xp)
end

kyubu.channel.register("creature_race_proto:ask", function(conn, m)
  if m.what == "ping" then
    kyubu.channel.send("creature_race_proto:pong", conn, {})
  elseif m.what == "spawn" or m.what == "hit" then
    jobs[#jobs + 1] = { m = m, conn = conn }
  elseif m.what == "hold" then
    held = { tag = m.tag, x = m.x, y = m.y, z = m.z }
    say("%s: held", m.tag)
  elseif m.what == "release" then
    held = nil
  end
end)

kyubu.on("lifecycle.register", function()
  kyubu.on("sim.world_step", function()
    local job = table.remove(jobs, 1)
    if job then
      if job.m.what == "spawn" then spawn(job.m, job.conn) else hit(job.m) end
    end
    if held then
      local e = made[held.tag]
      if e and e.c:valid() and e.c:get().hp > 0 then
        e.c:set_state({ pos = { x = held.x, y = held.y, z = held.z }, velocity = { x = 0, y = 0, z = 0 } })
      end
    end
  end)
end)

say("ready")
