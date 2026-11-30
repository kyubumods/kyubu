-- ambient_proto, server side. Only on Server.exe: it keeps setting the time of day to 1:00 so that a joined client can see the
-- server's write arrive. "amb: server ..." lines.
if kyubu.host().host ~= "server" then return end
local say = function(t) kyubu.info("amb: " .. t) end
local g = kyubu.game
local ONE_AM = 3600000
local steps, said = 0, false

kyubu.on("sim.world_step", function()
  steps = steps + 1
  if steps % 250 ~= 100 then return end
  local before, w = g.world_time_get()
  local ok, why = g.world_time_set(ONE_AM)
  local after = g.world_time_get()
  if not said then
    said = true
    say(("server time %s %s: %s before, set %s %s, %s after"):format(ok == true and after == ONE_AM and "ok" or "FAIL", tostring(w),
      tostring(before), tostring(ok), tostring(why), tostring(after)))
  end
end)
