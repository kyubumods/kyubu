-- draw_calls_lua_proto: the Lua forms of the 1.6 drawing members. "dl: <name> ok" or "dl: <name> FAIL", then "dl: done".
local g = kyubu.game
local U = 65536
local passed, failed, steps = 0, 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  kyubu.info(("dl: %s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end

local lit, seen_fog, paint = 0, nil, false
kyubu.on("render.lighting", function(ev)
  lit = lit + 1
  if paint == "check" then
    seen_fog = { ev.fog[1], ev.fog[2], ev.fog[3] }
    return
  end
  if paint then
    ev.fog[1], ev.fog[2], ev.fog[3] = 1, 0, 1
    ev.sky[1] = { 1, 0, 1, 1 }
    ev.time_ms = 0
  end
end)

local pushes, mine, cancel = 0, nil, false
kyubu.on("particle.push", function(ev)
  if ev.from_game then return end
  pushes = pushes + 1
  mine = { count = ev.count, scale = ev.scale, pos = ev.pos, color = ev.color }
  ev.count = 2
  if cancel then ev:cancel() end
end)

local copy
kyubu.on("sim.world_step", function()
  steps = steps + 1
  if steps < 450 then return end
  local t = steps - 450
  local c = g.creature_player()
  if not c then return end
  local p = c:get()
  if t == 0 then
    check("lighting", lit > 10, lit .. " calls")
    g.particle_spawn({ pos = { p.pos.x, p.pos.y, p.pos.z + 3 * U }, count = 7, scale = 0.25, color = { 0, 1, 0 } })
  elseif t == 30 then
    check("particle", pushes == 1 and mine and mine.count == 7 and math.abs(mine.color[2] - 1) < 0.01 and mine.pos[1] == p.pos.x,
      ("%d pushes, count %s"):format(pushes, tostring(mine and mine.count)))
    check("tint", g.creature_set_tint(c, { 0.3, 0.3, 1 }) == true, "set")
    check("marker", g.creature_marker_set(c, 0x347, 0.2) == true, "set")
    check("freeze", g.creature_pose_freeze(c, true) == true, "on")
    local why
    copy, why = g.creature_copy_set(c, { pos = { p.pos.x + 2 * U, p.pos.y, p.pos.z }, color = { 1, 0.4, 0.4 }, opacity = 0.8 })
    check("copy", type(copy) == "number" and copy > 0, tostring(copy or why))
    check("copy_move", g.creature_copy_set(c, { pos = { p.pos.x - 2 * U, p.pos.y, p.pos.z } }, copy) == copy, "moved")
    local head, w2 = g.creature_part_transform(c, 3)
    check("part", head ~= nil and #head.matrix == 16 and math.abs(head.pos[3] - p.pos.z) < 3 * U and head.model_size[1] > 0,
      head and ("model %d %d %d"):format(head.model_size[1], head.model_size[2], head.model_size[3]) or tostring(w2))
    local bad, w3 = g.creature_part_transform(c, 99)
    check("part_bad", bad == nil, tostring(w3))
    paint = true
  elseif t == 90 then
    kyubu.info("dl: shot")
  elseif t == 150 then
    paint = false
    cancel = true
    g.particle_spawn({ pos = { p.pos.x, p.pos.y, p.pos.z + 3 * U } })
  elseif t == 180 then
    check("clear", g.creature_set_tint(c, nil) == true and g.creature_marker_set(c, nil) == true and g.creature_pose_freeze(c, false) == true
      and g.creature_copy_remove(copy) == true, "all ended")
    check("cancel", pushes == 2, pushes .. " pushes")
    kyubu.info(("dl: done: %d passed, %d failed"):format(passed, failed))
  end
end)
