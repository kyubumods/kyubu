-- join_password: hands the option to the loader, which holds it until a connection made with it ends. So it is set at load, on
-- every change of the option, and again when the player leaves a server.
local function apply()
  local ok, why = kyubu.game.join_password_set(tostring(kyubu.config.get("password") or ""))
  if not ok then kyubu.log("join_password: " .. tostring(why)) end
end

apply()
kyubu.on("config.changed", apply)
kyubu.on("net.disconnect", apply)
