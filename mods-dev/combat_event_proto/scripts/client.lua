-- combat_event_proto, client side. A joined client computes its own player's attacks and receives the monsters' hits on it, so
-- here those events are logged, and an attack of the player is changed: nothing is taken off it and its damage is doubled. In
-- single-player every event goes to the server side, so nothing is logged here.
local say = function(t) kyubu.info("cep client: " .. t) end

local function player()
  local c = kyubu.game.creature_player()
  return c and c:get()
end

local received = 0

kyubu.on("combat.hit_defense", function(ev)
  local p = player()
  if not p or ev.attacker_id ~= p.id then return end
  say(("defense of my attack on %d: damage %.3f, taken %.3f, written 0"):format(ev.target_id, ev.damage, ev.defense))
  ev.defense = 0
end)

kyubu.on("combat.hit", function(ev)
  local p = player()
  if not p or ev.attacker_id ~= p.id then return end
  say(("my hit on %d: damage %.3f, written %.3f"):format(ev.target_id, ev.damage, ev.damage * 2))
  ev.damage = ev.damage * 2
end)

kyubu.on("combat.hit_applied", function(ev)
  local p = player()
  if not p or ev.target_id ~= p.id then return end
  received = received + 1
  if received <= 5 then say(("received hit %d from %d: damage %.3f"):format(received, ev.attacker_id, ev.damage)) end
end)
