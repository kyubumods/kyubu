-- world_options_proto: what a mod reads of its world option, and when. lifecycle.world_enter must already
-- see the loaded world's value; a joined game gets the server's later, with config.changed.
local function log(when) kyubu.info(("world_options_proto: %s: %s flag = %s"):format(kyubu.side, when, tostring(kyubu.config.get("flag")))) end

log("at start")
kyubu.on("lifecycle.world_enter", function(ev) log("at world_enter of " .. tostring(ev.world)) end)
kyubu.on("config.changed", function(ev)
  if ev.mod == kyubu.id and ev.key == "flag" then log("config.changed") end
end)
