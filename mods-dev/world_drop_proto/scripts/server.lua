-- world_drop_proto, server side (probe world-drop-item): calls kyubu.game.world_drop_item from sim.world_step.
-- The refused calls are logged with their reasons: outside a step (from the channel handler), into a zone that is not loaded. Right after the
-- world is entered the player's own zone may still be streaming in, which world_drop_item answers with KY_E_NOT_FOUND, so the drop is
-- retried at each step until it is accepted (the attempts are logged).
local U = 65536
local job, far_done, tries = nil, false, 0

kyubu.channel.register("world_drop_proto:drop", function(_, m)
  local ok, why = kyubu.game.world_drop_item({ type = m.ty, sub_type = m.sub }, m.x, m.y, m.z)
  kyubu.info(("wdp: outside a step -> %s %s"):format(tostring(ok), tostring(why or "")))
  job, far_done, tries = m, false, 0
end)

kyubu.on("sim.world_step", function()
  if not job then return end
  local m = job
  if not far_done then
    far_done = true
    local far, fwhy = kyubu.game.world_drop_item({ type = m.ty, sub_type = m.sub }, m.x + 4000 * U, m.y, m.z)
    kyubu.info(("wdp: unloaded zone -> %s %s"):format(tostring(far), tostring(fwhy or "")))
  end
  tries = tries + 1
  local ok, why = kyubu.game.world_drop_item({ type = m.ty, sub_type = m.sub }, m.x, m.y, m.z)
  if ok then
    job = nil
    kyubu.info(("wdp: dropped %d/%d after %d step(s) -> true"):format(m.ty, m.sub, tries))
  elseif tries % 50 == 1 then
    kyubu.info(("wdp: attempt %d not accepted: %s"):format(tries, tostring(why)))
  end
end)
