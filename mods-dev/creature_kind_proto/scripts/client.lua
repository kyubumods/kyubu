-- creature_kind_proto, client side. Console commands, each logging "ckp: ..." and ending with "ckp: <label> done":
--   creature_kind_proto:spawn <tag> <beast|plain|slime>   ask the server for one 7 blocks south of the player
--   creature_kind_proto:unknown                          ask the server for a kind nobody registered
--   creature_kind_proto:hit <tag>                        the player hits it dead (the server side)
--   creature_kind_proto:read <label>                     the kinds, the player's xp and the creatures of a kind on this side
--   creature_kind_proto:pet <label>                      equip a pet item of the first kind's number
local U = 65536
local g = kyubu.game
local function say(fmt, ...) kyubu.info("ckp: " .. fmt:format(...)) end

local function ask(m)
  local p = g.creature_player()
  local i = p:get()
  m.player, m.x, m.y, m.z = i.id, i.pos.x, i.pos.y - 7 * U, i.pos.z + U
  local ok, why = kyubu.channel.send("creature_kind_proto:ask", kyubu.channel.SERVER, m)
  if not ok then say("send FAILED: %s", tostring(why)) end
end

kyubu.command("creature_kind_proto:spawn", "spawn <tag> <beast|plain|slime>", function(args)
  local tag, kind = args:match("^(%S+)%s+(%S+)$")
  ask({ what = "spawn", tag = tag, kind = kind })
end)
kyubu.command("creature_kind_proto:unknown", "unknown", function() ask({ what = "unknown" }) end)
kyubu.command("creature_kind_proto:hit", "hit <tag>", function(tag) ask({ what = "hit", tag = tag }) end)

kyubu.command("creature_kind_proto:read", "read <label>", function(label)
  for _, k in ipairs(g.creature_kind_list() or {}) do
    say("%s: registered %s number %d like %s name '%s'", label, k.id, k.number, tostring(k.like), k.name)
  end
  local i = g.creature_player():get()
  say("%s: player level %d xp %d", label, i.level, i.xp)
  for _, c in ipairs(g.creature_list() or {}) do
    local k = c:get()
    if k and k.type > 155 then
      local s = c:state()
      say("%s: id %d type %d hostile %d kind %s name '%s' box %.2f %.2f %.2f", label, k.id, k.type, k.hostile,
          tostring(g.creature_kind_of(c)), tostring(g.creature_name_get(c)), s.box.x, s.box.y, s.box.z)
    end
  end
  say("%s done", label)
end)

kyubu.command("creature_kind_proto:pet", "pet <label>", function(label)
  local k = g.creature_kind_list()[1]
  local ok, why = g.creature_pet_item_equip(g.creature_player(), { type = 19, sub_type = k.number, level = 1 })
  say("%s: pet %d -> %s", label, k.number, tostring(ok or why))
  say("%s done", label)
end)

local entered, answered, frames = false, false, 0
kyubu.channel.register("creature_kind_proto:pong", function() answered = true end)
kyubu.on("frame.begin", function()
  if entered then return end
  local p = g.creature_player()
  local i = p and p:get()
  if not i or i.pos.z == 0 then return end
  if not answered then
    frames = frames + 1
    if frames % 30 == 1 then kyubu.channel.send("creature_kind_proto:ask", kyubu.channel.SERVER, { what = "ping" }) end
    return
  end
  entered = true
  say("player in the world")
end)
