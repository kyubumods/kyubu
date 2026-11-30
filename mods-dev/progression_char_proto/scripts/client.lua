-- progression_char_proto: the character events at the menus. The first character.select is cancelled.
local say = function(t) kyubu.info("pc: " .. t) end
local function line(name, ev)
  say(("%s slot %d, player %s, new %s, level %d, xp %d"):format(name, ev.slot, tostring(ev.player), tostring(ev["new"]),
    ev.level, ev.xp))
end

local selects = 0
kyubu.on("character.created", function(ev) line("created", ev) end)
kyubu.on("character.saving", function(ev) line("saving", ev) end)
kyubu.on("character.loaded", function(ev) line("loaded", ev) end)
kyubu.on("character.select", function(ev)
  selects = selects + 1
  line("select " .. selects, ev)
  if selects == 1 then
    ev:cancel()
    say("select cancelled")
  end
end)
