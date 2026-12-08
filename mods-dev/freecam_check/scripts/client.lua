-- freecam_check: the replay of the freecam mod (probe freecam-mod-0720). "fcm: ready" once the camera stands behind the
-- player; each F9 logs "fcm: state <n>": the player, the camera (eye, and eye minus focus) and the camera's angles.
-- F10 turns the view 40 degrees through camera_rotation_target, as the mouse does (a headless game gets no mouse motion).
local ffi = require("ffi")
local U = 65536
local say = function(t) kyubu.info("fcm: " .. t) end
local n, frames, ready = 0, 0, false

kyubu.on("frame.begin", function()
  if ready or not kyubu.game.creature_player() then return end
  local c = kyubu.game.camera_get()
  if not c then return end
  frames = frames + 1
  if frames > 300 then ready = true; say("ready") end
end)

kyubu.on("input.key", function(ev)
  if ev.vk == 0x79 and ev.down and not ev.is_repeat then
    ev:cancel()
    local gc = ffi.cast("uint32_t*", kyubu.symbol("cube::game_controller"))[0]
    local target = ffi.cast("float*", gc + 0x1B0)
    target[2] = target[2] + 40
    say("turned")
    return
  end
  if ev.vk ~= 0x78 or not ev.down or ev.is_repeat then return end
  ev:cancel()
  local p = kyubu.game.creature_player():get()
  local c = kyubu.game.camera_get()
  n = n + 1
  local off = {}
  for i = 1, 3 do off[i] = tonumber(c.eye[i] - c.focus[i]) / U end
  say(("state %d: player %.2f %.2f %.2f eye %.2f %.2f %.2f offset %.2f %.2f %.2f angles %.1f %.1f %.1f yaw %.1f"):format(n,
    tonumber(p.pos.x) / U, tonumber(p.pos.y) / U, tonumber(p.pos.z) / U,
    tonumber(c.eye[1]) / U, tonumber(c.eye[2]) / U, tonumber(c.eye[3]) / U,
    off[1], off[2], off[3], c.rotation[1], c.rotation[2], c.rotation[3], p.yaw))
end)
