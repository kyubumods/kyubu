-- progression_proto, client side (Cube.exe): the character events, item.use, the item rules and the formulas.
-- "pp client: <name> ok" or "FAIL", then "pp client: done".
local g = kyubu.game
local say = function(t) kyubu.info("pp client: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end

local loaded_player, selected, saves = nil, nil, 0
kyubu.on("character.select", function(ev)
  selected = ev.slot
  say(("character.select slot %d, level %d"):format(ev.slot, ev.level))
end)
kyubu.on("character.loaded", function(ev)
  if not ev.player then return end
  say(("character.loaded player: slot %d, level %d, xp %d"):format(ev.slot, ev.level, ev.xp))
  loaded_player = { level = ev.level, xp = ev.xp }
  ev.xp = 5
end)
kyubu.on("character.created", function(ev) say(("character.created slot %d new %s"):format(ev.slot, tostring(ev["new"]))) end)
kyubu.on("character.saving", function(ev)
  saves = saves + 1
  say(("character.saving slot %d, player %s, new %s"):format(ev.slot, tostring(ev.player), tostring(ev["new"])))
end)

local paid
kyubu.on("sim.xp_reward", function(ev)
  if ev.source ~= "reward_paid" then return end
  say(("xp_reward reward_paid: amount %d, quantity %d"):format(ev.amount, ev.quantity))
  local c = g.creature_player()
  if c then paid = { xp = c:get().xp, steps = 0 } end
  ev.amount = 2
end)

local uses, last = 0, nil
kyubu.on("item.use", function(ev)
  uses = uses + 1
  last = ev.item
  say(("item.use: type %d level %d, player level %d"):format(ev.item.type, ev.item.level, ev.player_level))
  ev:cancel()
end)

local rule, asked, equip_asked, away = "level100", 0, 0, false
local keys = 0
kyubu.on("input.key", function(ev)
  if ev.down and not ev.is_repeat and ev.vk == 0x51 then keys = keys + 1 end
end)

local steps, phase, wait, pressed = 0, "start", 0, 0
kyubu.on("sim.world_step", function()
  steps = steps + 1
  local c = g.creature_player()
  if not c then return end
  if paid then
    paid.steps = paid.steps + 1
    if paid.steps == 20 then
      say(("reward paid: xp %d before, %d after"):format(paid.xp, c:get().xp))
      paid = nil
    end
  end
  -- far from the start once the combat checks are over, so that new zones with spawns and area loot are generated
  if not away and steps == 1200 then
    away = true
    local p = c:get()
    local ok, why = g.creature_teleport(c, p.pos.x + 20000 * 65536, p.pos.y + 20000 * 65536, p.pos.z + 200 * 65536)
    say("teleport: " .. tostring(ok) .. " " .. tostring(why))
  end
  if steps < 500 then return end
  if phase == "start" then
    local p = c:get()
    check("character events", selected ~= nil and loaded_player ~= nil, tostring(selected))
    check("character.loaded written", p.xp >= 5, p.xp)
    local n = g.creature_recipe_count(c)
    check("recipe_count", n ~= nil and n > 0, n)
    if n and n > 0 then
      local r = g.creature_recipe_get(c, 0)
      local was = r.level
      r.level = 77
      local ok, why = g.creature_recipe_set(c, 0, r)
      check("recipe_set", ok == true and g.creature_recipe_get(c, 0).level == 77, why or "77")
      r.level = was
      g.creature_recipe_set(c, 0, r)
      check("recipe_get past the end", g.creature_recipe_get(c, n) == nil, n)
    end
    check("item_use_rule", g.item_use_rule(function(q)
      asked = asked + 1
      if rule == "level100" then return q.item.level == 100 and "yes" or "no" end
      return rule
    end) == true, "set")
    check("item_equip_rule", g.item_equip_rule(function() equip_asked = equip_asked + 1 end) == true, "set")
    local ok, why = g.creature_give_item(c, { type = 1, sub_type = 1, level = 100, material = 0, rarity = 0, modifier = 0 })
    say("consumable given: " .. tostring(ok) .. " " .. tostring(why))
    phase, wait = "yes", 0
    say("ready for q")
  elseif phase == "yes" and keys >= 1 then
    wait = wait + 1
    if wait == 100 then
      check("use rule yes lets Q use a level 100 item, and only it", uses == 1 and last.level == 100 and asked > 0,
        uses .. " uses, asked " .. asked)
      rule, asked, phase, wait = "no", 0, "no", 0
      pressed = uses
      say("ready for q again")
    end
  elseif phase == "no" and keys >= 2 then
    wait = wait + 1
    if wait == 100 then
      check("use rule no keeps Q from using it", uses == pressed and asked > 0, uses .. " uses, asked " .. asked)
      g.item_use_rule(nil)
      phase = "bags"
      say("ready for bags")
      wait = 0
    end
  elseif phase == "bags" then
    wait = wait + 1
    if wait < 300 and equip_asked == 0 then return end
    say("equip rule asked " .. equip_asked .. " times")
    phase = "done"
    say(("done: %d passed, %d failed, %d saves"):format(passed, failed, saves))
  end
end)
