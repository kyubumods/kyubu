-- creature_kind_proto, both sides: the kinds' body, defined by model ids as the mod loads. It is a wall of the game's own furniture,
-- many different models, so that the first draw of the body has something to cost.
local models = { "boat2", "anvil", "furnace", "barrel", "bench", "bed", "bedtable", "table", "tent", "crate",
                 "vase", "vase2", "candle01", "candle02", "shelf1", "shelf2", "stool", "spinningwheel", "loom", "airship" }

local rig, pieces = { 'name = "stub"', "", "[[node]]", 'name  = "ground"', 'steps = [["translate", 0, 0, 0]]' }, {}
for i, model in ipairs(models) do
  local node = "p" .. i
  local x, z = ((i - 1) % 5 - 2) * 14, math.floor((i - 1) / 5) * 14 + 8
  rig[#rig + 1] = ('\n[[node]]\nname   = "%s"\nparent = "ground"\nmodel  = "piece.cub"\nsteps  = [["translate", %d, 0, %d]]'):format(node, x, z)
  pieces[node] = "cubeworld:" .. model
end

kyubu.on("lifecycle.register", function()
  local body, why = kyubu.game.body_define({ name = "stub", rig = table.concat(rig, "\n"), pieces = pieces })
  kyubu.info(("ckp: body_define -> %s"):format(tostring(body or ("FAILED " .. tostring(why)))))
end)
