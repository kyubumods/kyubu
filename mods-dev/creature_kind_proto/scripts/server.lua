-- creature_kind_proto, server side. Spawns and hits run one a World step. Logs "ckps: ...".
local g = kyubu.game
local function say(fmt, ...) kyubu.info("ckps: " .. fmt:format(...)) end

local made, jobs = {}, {}

local function spawn(m)
  local t = { hostile = 1, level = 1, yaw = 180, pos = { x = m.x, y = m.y, z = m.z } }
  if m.kind == "slime" then t.type = 37 else t.kind = "creature_kind_proto:" .. m.kind end
  local c, why = g.creature_spawn(t)
  if not c then say("%s: spawn FAILED: %s", m.tag, tostring(why)) return end
  made[m.tag] = c
  local i, s = c:get(), c:state()
  say("%s: spawned type %d kind %s name '%s' max %.1f box %.2f %.2f %.2f", m.tag, i.type, tostring(g.creature_kind_of(c)),
      tostring(g.creature_name_get(c)), i.max_hp, s.box.x, s.box.y, s.box.z)
end

local function hit(m)
  local c = made[m.tag]
  local player = g.creature_find(m.player)
  if not c or not c:valid() or not player then say("%s: hit FAILED: no creature or player", m.tag) return end
  local ok, landed = g.hit(player, c, { damage = 1000000, ignore_defense = true })
  say("%s: hit -> %s %s", m.tag, tostring(ok), tostring(landed or ""))
end

local function unknown(m)
  local c, why = g.creature_spawn({ kind = "creature_kind_proto:unicorn", hostile = 1, level = 1, pos = { x = m.x, y = m.y, z = m.z } })
  say("unknown: %s %s", tostring(c), tostring(why))
end

kyubu.channel.register("creature_kind_proto:ask", function(conn, m)
  if m.what == "ping" then
    kyubu.channel.send("creature_kind_proto:pong", conn, {})
  else
    jobs[#jobs + 1] = m
  end
end)

-- With the option `greet`, a creature of a kind stands 7 blocks south of the first player from the moment the server has one, which
-- is while the client is still loading.
local greeted = false
local function greet()
  for _, c in ipairs(g.creature_list() or {}) do
    local i = c:get()
    if i and i.hostile == 0 and i.pos.z ~= 0 then
      greeted = true
      spawn({ tag = "greet", kind = "beast", x = i.pos.x, y = i.pos.y - 7 * 65536, z = i.pos.z + 65536 })
      return
    end
  end
end

kyubu.on("lifecycle.register", function()
  kyubu.on("sim.world_step", function()
    if not greeted and kyubu.config.get("greet") then greet() end
    local m = table.remove(jobs, 1)
    if not m then return end
    if m.what == "spawn" then spawn(m) elseif m.what == "hit" then hit(m) else unknown(m) end
  end)
end)
