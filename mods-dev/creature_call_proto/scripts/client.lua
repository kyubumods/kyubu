-- creature_call_proto, client side: the player's own state, experience and pet, and a name tag rule.
local say = function(t) kyubu.info("ccc: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end
local g = kyubu.game
local steps, level, tags = 0, nil, {}

local ok, why = g.creature_name_tag_rule(function(text, tag)
  if not tags[tag.id] then
    tags[tag.id] = true
    local i = tag.creature and tag.creature:get()
    say(("name tag of %d: '%s' (creature id %s)"):format(tag.id, text, tostring(i and i.id)))
  end
  return text .. " [cc]"
end)
say(("name tag rule %s %s"):format(tostring(ok), tostring(why)))

kyubu.on("sim.world_step", function()
  local player = g.creature_player()
  if not player then return end
  steps = steps + 1
  if steps == 300 then
    local s = player:state()
    check("player_ground", (s.on_ground or s.in_water) and s.gliding == false, ("ground %s, water %s"):format(tostring(s.on_ground), tostring(s.in_water)))
    local i = player:get()
    level = i.level
    local added, w = g.creature_xp_add(player, 5000)
    local j = player:get()
    check("xp_add", added == true and j.level > level and math.abs(j.hp - j.max_hp) < 0.1,
      ("%s %s: level %d xp %d to level %d xp %d, hp %.1f of %.1f"):format(tostring(added), tostring(w), level, i.xp, j.level, j.xp, j.hp, j.max_hp))
    local equipped, w2 = player:equip_pet({ type = 19, sub_type = 101, level = 1 })
    say(("pet equip %s %s"):format(tostring(equipped), tostring(w2)))
  end
  if steps == 450 then
    local i = player:get()
    local pet = i.pet_id ~= 0 and g.creature_find(i.pet_id)
    local p = pet and pet:get()
    check("pet_id", p ~= nil and p ~= false and p.owner_id == i.id,
      ("pet id %d, the pet's owner %s, hostile %s"):format(i.pet_id, tostring(p and p.owner_id), tostring(p and p.hostile)))
    say(("client done: %d passed, %d failed"):format(passed, failed))
  end
end)
