-- freecam_proto: proves the sites and fields a freecam needs (probe freecam-sites-0720). "fc: <name> ok" or
-- "fc: <name> FAIL", then "fc: client done". The phases are counted in frames; "fc: <phase>" lines tell the replay's input.
local ffi = require("ffi")
local U = 65536
local say = function(t) kyubu.info("fc: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end

local u32p, u8p, i64p, f32p = ffi.typeof("uint32_t*"), ffi.typeof("uint8_t*"), ffi.typeof("int64_t*"), ffi.typeof("float*")
local function controller() return ffi.cast(u32p, kyubu.symbol("cube::game_controller"))[0] end

-- what the hooks do, set by the phases
local view = nil              -- { pos = {x, y, z} int64, rot = {x, y, z}, distance } while the camera is overridden
local saved_rot = nil         -- the player's rotation while the frame is drawn with another
local hide_hud, force_cursor = false, false
local calls = { view = 0, restore = 0, hud = 0, cursor = 0 }
local restored_rot = nil      -- camera_rotation right after the last restore

kyubu.hook_mid("cube::GameController::cameraViewMatrixSite", function(ctx)
  calls.view = calls.view + 1
  if not view then return end
  local gc = ctx.edi
  local pos, rot = ffi.cast(i64p, gc + 0x140), ffi.cast(f32p, gc + 0x1A4)
  saved_rot = { rot[0], rot[1], rot[2] }
  for i = 0, 2 do pos[i], rot[i] = view.pos[i + 1], view.rot[i + 1] end
  ffi.cast(f32p, gc + 0x1CC)[0] = view.distance
end)

kyubu.hook_mid("cube::GameController::cameraRotationBlendSite", function(ctx)
  calls.restore = calls.restore + 1
  if not saved_rot then return end
  local rot = ffi.cast(f32p, ctx.edi + 0x1A4)
  for i = 0, 2 do rot[i] = saved_rot[i + 1] end
  restored_rot, saved_rot = { rot[0], rot[1], rot[2] }, nil
end)

kyubu.hook_mid("cube::GameController::hudVisibleSite", function(ctx)
  calls.hud = calls.hud + 1
  if hide_hud then ctx.edx = 0 end
end)

kyubu.hook("cube::GameController::isCursorVisible", "bool(__thiscall*)(void*)", function(next, self)
  calls.cursor = calls.cursor + 1
  if force_cursor then return true end
  return next(self)
end)

local function camera()
  local c = kyubu.game.camera_get()
  if not c then return nil end
  local d = { c.focus[1] - c.eye[1], c.focus[2] - c.eye[2], c.focus[3] - c.eye[3] }
  c.length = math.sqrt(tonumber(d[1]) ^ 2 + tonumber(d[2]) ^ 2 + tonumber(d[3]) ^ 2) / U
  return c
end
local function player_pos()
  local p = kyubu.game.creature_player():get()
  return { tonumber(p.pos.x) / U, tonumber(p.pos.y) / U, tonumber(p.pos.z) / U }
end
local function distance(a, b) return math.sqrt((a[1] - b[1]) ^ 2 + (a[2] - b[2]) ^ 2 + (a[3] - b[3]) ^ 2) end
local function near_angles(a, b)
  for i = 1, 3 do if math.abs(a[i] - b[i]) > 0.5 then return false end end
  return true
end

local phase, n = "settle", 0
local base, start_pos, start_calls
local w_frames, quiet = 0, 0
local function go(name, line)
  phase, n = name, 0
  if line then say(line) end
end

-- counts the frames the W byte is held; true once it was held and then released for 30 frames
local function w_pressed_and_released(gc)
  if ffi.cast(u8p, gc + 4 + 7)[0] ~= 0 then w_frames, quiet = w_frames + 1, 0
  elseif w_frames > 0 then quiet = quiet + 1 end
  return quiet > 30
end

kyubu.on("frame.begin", function()
  if phase == "done" then return end
  if not kyubu.game.creature_player() then return end
  local gc = controller()
  n = n + 1
  if phase == "settle" then
    local c = camera()
    if not c or c.length > 20 or c.length < 1 then n = 0 return end
    if n > 300 then
      base = c
      go("base", "ready")
    end
  elseif phase == "base" then
    if n > 300 then
      local f = base.focus
      view = { pos = { f[1], f[2], f[3] + 40 * U }, rot = { 180, 0, base.rotation[3] }, distance = 40 }
      go("free", "free")
    end
  elseif phase == "free" then
    if n == 30 then
      local c = camera()
      local off = 0
      for i = 1, 3 do off = off + math.abs(tonumber(c.eye[i] - view.pos[i])) / U end
      check("view_position", off < 0.01, ("eye %.3f blocks from the written place"):format(off))
      check("view_rotation", near_angles(c.rotation, view.rot), ("%.1f %.1f %.1f"):format(unpack(c.rotation)))
      check("rotation_put_back", restored_rot ~= nil and near_angles(restored_rot, base.rotation),
        restored_rot and ("%.1f %.1f %.1f"):format(unpack(restored_rot)) or "never restored")
    elseif n > 600 then
      view = nil
      go("restored")
    end
  elseif phase == "restored" then
    if n == 120 then
      local c = camera()
      check("camera_back", c.length < 20 and near_angles(c.rotation, base.rotation), ("%.1f blocks"):format(c.length))
      start_pos, w_frames, quiet = player_pos(), 0, 0
      go("freeze", "freeze")
    end
  elseif phase == "freeze" then
    local done = w_pressed_and_released(gc)
    ffi.fill(ffi.cast(u8p, gc + 4), 21, 0)
    if done then
      local moved = distance(player_pos(), start_pos)
      check("inputs_cleared", w_frames > 10 and moved < 0.2, ("W held %d frames, moved %.2f blocks"):format(w_frames, moved))
      start_pos, w_frames, quiet = player_pos(), 0, 0
      go("move", "move")
    end
  elseif phase == "move" then
    if w_pressed_and_released(gc) then
      local moved = distance(player_pos(), start_pos)
      check("inputs_kept", w_frames > 10 and moved > 1, ("W held %d frames, moved %.2f blocks"):format(w_frames, moved))
      go("settle_hud")
    end
  elseif phase == "settle_hud" then
    if n > 120 then
      hide_hud, start_calls = true, calls.hud
      go("hud", "hud")
    end
  elseif phase == "hud" then
    if n > 600 then
      check("hud_site", calls.hud - start_calls > 500, ("%d calls in 600 frames"):format(calls.hud - start_calls))
      hide_hud, force_cursor, start_calls = false, true, calls.cursor
      go("cursor", "cursor")
    end
  elseif phase == "cursor" then
    if n > 300 then
      check("cursor_asked", calls.cursor - start_calls > 200, ("%d calls in 300 frames"):format(calls.cursor - start_calls))
      force_cursor = false
      check("once_a_frame", calls.view > 1000 and math.abs(calls.view - calls.restore) <= 2,
        ("view %d, restore %d"):format(calls.view, calls.restore))
      go("done", ("client done: %d passed, %d failed"):format(passed, failed))
    end
  end
end)
