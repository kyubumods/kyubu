-- ambient_proto, client side: the 1.6 sound, option, camera, time and particle members. "amb: <name> ok" or "amb: <name> FAIL",
-- then "amb: client done". The live particles are read with FFI (full trust), by their nominal sizes, to check what the loader
-- wrote into them. On a joined game only the time and a sound are checked.
local ffi = require("ffi")
local U = 65536
local say = function(t) kyubu.info("amb: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end
local g = kyubu.game
local steps, done = 0, false
local FILE = "ambient_proto_tone.wav"      -- 22 bytes: the long form of the game's string

local function sounds()
  local ok, why = g.sound_play(FILE)
  check("sound_mod_file", ok == true, tostring(why))
  ok, why = g.sound_play("hit.wav", { volume = 0.5, pitch = 1.5 })
  check("sound_game_file", ok == true, tostring(why))
  ok, why = g.sound_play("amb_nowhere.wav")
  check("sound_missing", ok == nil and tostring(why):find("loads no sound", 1, true) ~= nil, tostring(why))
  local p = g.creature_player():get()
  ok, why = g.sound_play(FILE, { pos = { p.pos.x + 20 * U, p.pos.y, p.pos.z }, range = 40 })
  check("sound_placed", ok == true, tostring(why))
  ok, why = g.sound_play_game(29)
  check("sound_game_id", ok == true, tostring(why))
  ok, why = g.sound_play_game(11, { pos = { p.pos.x + 5 * U, p.pos.y, p.pos.z }, volume = 1 })
  check("sound_game_id_placed", ok == true, tostring(why))
  ok, why = g.sound_play_game(101)
  check("sound_bad_id", ok == nil, tostring(why))
end

local function camera(name)
  local c, why = g.camera_get()
  if not c then check(name, false, why) return end
  local d = { c.focus[1] - c.eye[1], c.focus[2] - c.eye[2], c.focus[3] - c.eye[3] }
  local len = math.sqrt(d[1] * d[1] + d[2] * d[2] + d[3] * d[3]) / U
  local dot = len > 0 and (d[1] * c.forward[1] + d[2] * c.forward[2] + d[3] * c.forward[3]) / (len * U) or 0
  check(name, len > 1 and dot > 0.999,
    ("rotation %.1f %.1f %.1f, forward %.3f %.3f %.3f, %.2f blocks to the focus, dot %.5f"):format(
      c.rotation[1], c.rotation[2], c.rotation[3], c.forward[1], c.forward[2], c.forward[3], len, dot))
  if name == "camera_forward" then
    local p = g.creature_player():get()
    local dx, dy = (c.focus[1] - p.pos.x) / U, (c.focus[2] - p.pos.y) / U
    check("camera_focus", math.sqrt(dx * dx + dy * dy) < 2, ("%.2f blocks from the player on the ground plane"):format(math.sqrt(dx * dx + dy * dy)))
  end
end

-- The game turns the camera towards GameController+0x1B0 (its target angles, degrees: pitch, roll, yaw).
local function turn_camera(pitch, yaw)
  local gc = ffi.cast("uint32_t*", kyubu.symbol("cube::game_controller"))[0]
  local target = ffi.cast("float*", gc + 0x1B0)
  target[0], target[2] = pitch, yaw
end

local function options()
  local s, w1 = g.option_get("sound_volume")
  local m, w2 = g.option_get("music_volume")
  check("options", s and m and s >= 0 and s <= 100 and m >= 0 and m <= 100,
    ("sound %s %s, music %s %s"):format(tostring(s), tostring(w1), tostring(m), tostring(w2)))
end

-- ---- particles ----------------------------------------------------------------------------------------------------------
local u32, i32 = ffi.typeof("uint32_t*"), ffi.typeof("int32_t*")
local function read_particles()
  local out = {}
  local gc = ffi.cast(u32, kyubu.symbol("cube::game_controller"))[0]
  local head = ffi.cast(u32, gc + 0x800740)[0]
  local node, n = ffi.cast(u32, head)[0], 0
  while node ~= head and node ~= 0 and n < 6000 do
    local p = node + 8
    local pos = ffi.cast("int64_t*", p + 8)
    local vel = ffi.cast("float*", p + 0x54)
    local size = ffi.cast("float*", p + 0xAC)[0]
    out[#out + 1] = { size = size, age = ffi.cast(i32, p + 4)[0], life = ffi.cast(i32, p + 0xB4)[0],
      collides = ffi.cast("uint8_t*", p + 0xB0)[0], z = tonumber(pos[2]) / U, vx = vel[0], vy = vel[1], vz = vel[2] }
    node = ffi.cast(u32, node)[0]
    n = n + 1
  end
  return out
end

local last_found = {}
local function read_names() return last_found end
local SIZE = { collide = 0.31, seek = 0.32, life = 0.33, drag = 0.35, rise = 0.36, plain = 0.37 }
local seen, spawn_z = {}, 0

local function spawn_particles()
  local p = g.creature_player():get()
  spawn_z = p.pos.z / U
  local function at(dx, dz) return { p.pos.x + dx * U, p.pos.y + 4 * U, p.pos.z + dz * U } end
  local function one(t)
    t.count, t.spreading, t.accel = 1, 0, t.accel or { 0, 0, 0 }
    local ok, why = g.particle_spawn(t)
    if not ok then check("particle_spawn", false, why) end
  end
  one({ pos = at(-3, 6), scale = SIZE.collide, type = 0, collide = true, life_ms = 20000, color = { 1, 0, 0 } })
  one({ pos = at(-1, 2), scale = SIZE.seek, type = 4, life_ms = 20000, seek = { target = at(-1, 8), speed = 4, reach = 0.3 } })
  one({ pos = at(1, 3), scale = SIZE.life, type = 4, life_ms = 600 })
  one({ pos = at(2, 3), scale = 0.40, type = 4, life_ms = 3999, scale_end = 0.1, color = { 0, 1, 0 } })
  one({ pos = at(3, 3), scale = SIZE.drag, type = 4, accel = { 4, 0, 0 }, drag = 4, life_ms = 3000 })
  one({ pos = at(4, 1), scale = SIZE.rise, type = 4, rise = 2, life_ms = 3000, color = { 0, 0, 1 } })
  one({ pos = at(0, 2), scale = SIZE.plain, type = 4 })
  for i = 1, 60 do   -- a ring that gathers, for the screenshot
    local a = i / 60 * 2 * math.pi
    g.particle_spawn({ pos = { p.pos.x + math.floor(3 * math.cos(a) * U), p.pos.y + math.floor(3 * math.sin(a) * U), p.pos.z + U },
      type = 4, count = 1, spreading = 0, accel = { 0, 0, 0 }, scale = 0.2, color = { 1, 0.8, 0.2 }, life_ms = 20000,
      seek = { target = { p.pos.x, p.pos.y, p.pos.z + 4 * U }, speed = 1, reach = 0.2, shrink = 3 }, scale_end = 0.05 })
  end
end

local function near(a, b) return math.abs(a - b) < 0.0008 end

local function watch_particles()
  local list = read_particles()
  local found = {}
  for _, q in ipairs(list) do
    local name
    for k, s in pairs(SIZE) do if near(q.size, s) then name = k end end
    if q.life == 3999 then name = "shrink" end
    if name then
      found[name] = q
      local r = seen[name] or { count = 0, first = q }
      r.count, r.last = r.count + 1, q
      if name == "shrink" and q.age >= 1900 and q.age <= 2100 and not r.mid then r.mid = q end
      if name == "drag" and q.age >= 800 and not r.mid then r.mid = q end
      if name == "rise" and q.age >= 1000 and not r.mid then r.mid = q end
      if name == "collide" and q.age >= 4000 and not r.mid then r.mid = q end
      -- the first step the loader has steered it: the second time it is seen
      if r.count == 2 then r.second = q end
      seen[name] = r
    end
  end
  last_found = found
  return found
end

local function judge(found)
  local c, s, l, sh, d, r, pl = seen.collide, seen.seek, seen.life, seen.shrink, seen.drag, seen.rise, seen.plain
  local m = c and c.mid
  check("particle_collide", m ~= nil and m.collides == 1 and m.life == 20000 and m.vz == 0 and m.z < spawn_z + 4,
    m and ("collides %d, life %d, vz %.2f, height %.2f above the player after %d ms"):format(m.collides, m.life, m.vz, m.z - spawn_z, m.age) or "not seen")
  local q = s and s.second
  check("particle_seek", q ~= nil and math.abs(q.vz - 4) < 0.7 and math.abs(q.vx) < 0.1 and found.seek == nil,
    q and ("velocity %.2f %.2f %.2f, gone at the end %s, seen %d steps"):format(q.vx, q.vy, q.vz, tostring(found.seek == nil), s.count) or "not seen")
  check("particle_life", l ~= nil and l.last.life == 600 and found.life == nil,
    l and ("life %d, gone %s, oldest age %d"):format(l.last.life, tostring(found.life == nil), l.last.age) or "not seen")
  m = sh and sh.mid
  local want = m and (0.4 + (0.1 - 0.4) * m.age / 3999)
  check("particle_scale_end", m ~= nil and math.abs(m.size - want) < 0.02,
    m and ("size %.3f at age %d (a straight line gives %.3f)"):format(m.size, m.age, want) or "not seen")
  m = d and d.mid
  check("particle_drag", m ~= nil and m.vx < 0.5 and m.vx >= 0, m and ("vx %.3f from 4 after %d ms"):format(m.vx, m.age) or "not seen")
  m = r and r.mid
  check("particle_rise", m ~= nil and math.abs(m.vz - 2 * m.age / 1000) < 0.4,
    m and ("vz %.3f after %d ms at 2 a second squared"):format(m.vz, m.age) or "not seen")
  check("particle_plain", pl ~= nil and pl.first.life == 4000 and pl.first.collides == 0,
    pl and ("life %d, collides %d"):format(pl.first.life, pl.first.collides) or "not seen")
end

-- ---- the steps ------------------------------------------------------------------------------------------------------------
local night_read, particle_steps, judged = nil, nil, false

local function single_player_step()
  if steps == 60 then
    options()
    sounds()
  end
  if steps == 300 then
    local ms, why = g.world_time_get()
    say(("time of day %s %s"):format(tostring(ms), tostring(why)))
    local ok, w = g.world_time_set(0)
    night_read = g.world_time_get()
    check("time_set", ok == true and night_read == 0, ("%s %s, read back %s"):format(tostring(ok), tostring(w), tostring(night_read)))
    check("time_bad", g.world_time_set(-1) == nil, "-1 refused")
  end
  if steps == 390 then
    local ms = g.world_time_get()
    check("time_runs_on", ms > 0 and ms < 3600000, ("%d ms of the day, 90 steps after midnight"):format(ms))
    say("shot night")
  end
  -- for the first seconds in a world the game holds the camera 100 blocks overhead: it is read once that is over
  if steps == 450 then
    camera("camera_forward")
    turn_camera(120, 130)
  end
  if steps == 600 then
    camera("camera_turned")
    turn_camera(90, 180)
  end
  if steps == 660 then
    g.world_time_set(43200000)
    spawn_particles()
    particle_steps = 0
  end
  if particle_steps then
    particle_steps = particle_steps + 1
    local found = watch_particles()
    if particle_steps == 40 then say("shot particles") end
    local c = seen.collide
    -- every particle has done what it will: the collide one was read after 4 s
    if c and c.mid then
      judge(found)
      particle_steps, done = nil, true
      say(("client done: %d passed, %d failed"):format(passed, failed))
    elseif particle_steps > 3000 then
      judge(found)
      particle_steps, done = nil, true
      say(("client done: %d passed, %d failed"):format(passed, failed))
    end
  end
end

local function joined_step()
  if steps == 60 then
    local ok, why = g.world_time_set(0)
    check("joined_time_refused", ok == nil and tostring(why):find("server", 1, true) ~= nil, tostring(why))
    options()
    sounds()
  end
  if steps == 450 then
    camera("camera_forward")
    spawn_particles()
    particle_steps = 0
  end
  if particle_steps then
    particle_steps = particle_steps + 1
    watch_particles()
    local c = seen.collide
    if (c and c.mid) or particle_steps > 3000 then
      judge(read_names())
      particle_steps, judged = nil, true
    end
  end
  if judged then
    local ms = g.world_time_get()
    if ms >= 3600000 and ms < 3 * 3600000 then
      check("joined_sees_time", true, ("%d ms of the day"):format(ms))
      done = true
      say(("client done: %d passed, %d failed"):format(passed, failed))
    end
  end
end

kyubu.on("sim.world_step", function()
  if done or not g.creature_player() then return end
  steps = steps + 1
  if kyubu.host().mode == "remote_client" then joined_step() else single_player_step() end
end)
