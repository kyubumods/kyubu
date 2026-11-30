-- ui_world_proto: ui.world_list_built while auto_enter goes through the menus, then in the world a copy of the player's life bar
-- moved to the top of the screen, lengthened, labelled and shown under a widget of its own. "uiw: <name> ok" or "FAIL", then
-- "uiw: ready"; F6 hides the copy.
local g = kyubu.game
local say = function(t) kyubu.info("uiw: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end
local function near(a, b) return math.abs(a - b) < 0.5 end

local ffi = require("ffi")
local lists, first_cards = 0, nil
local kept_node, kept_id, kept_button, kept_click
-- the game rebuilds the list (as after a world is made or deleted): the cards and what is on them are freed
local function rebuild()
  local before = lists
  local gc = ffi.cast("uint32_t*", kyubu.symbol("cube::game_controller"))[0]
  ffi.cast("void(__thiscall*)(uint32_t)", kyubu.symbol("cube::GameController::updateWorldList"))(gc)
  check("rebuild_event", lists == before + 1, ("%d lists"):format(lists))
  check("widget_freed", g.ui_node_get(kept_node) == nil, "the node of the first list's widget")
  local ok, why = g.ui_remove(kept_id)
  check("widget_handle_ended", ok == nil, tostring(why))
  check("button_freed", g.ui_node_get(kept_button) == nil and kept_click ~= nil, "the copied button went with its card")
end
kyubu.on("ui.world_list_built", function(ev)
  lists = lists + 1
  local parts = {}
  for i, c in ipairs(ev.cards) do
    local t = g.ui_node_get(c.node)
    parts[#parts + 1] = ("%s '%s' (%s)"):format(t and t.name or "gone", tostring(c.world), t and ("%d children"):format(t.children) or "-")
  end
  first_cards = first_cards or ev.cards
  -- a mod decorates its cards here: the card is there, and a node under it can be made
  if lists == 1 and ev.cards[1] then
    local card, why = g.ui_node_get(ev.cards[1].node)
    check("card_in_event", card and card.name == "blackwidget", card and card.children or why)
    local node, id = g.ui_widget_create(ev.cards[1].node, function() end)
    check("widget_on_card", node ~= nil, tostring(node and g.ui_node_get(node).parent == ev.cards[1].node or id))
    if id then g.ui_remove(id) end
    -- kept on the card for the rebuild below: a widget, and a button with a click, which the game then deletes
    kept_node, kept_id = g.ui_widget_create(ev.cards[1].node, function() end)
    local button = g.ui_node_clone(g.ui_node_game("creation_back_button").node, ev.cards[1].node)
    kept_button, kept_click = button, g.ui_node_on_click(button, function() end)
    local ws = g.ui_node_game("world_select")
    check("game_node_in_event", ws ~= nil, ws and ws.children)
  end
  say(("world list %d: %d cards: %s"):format(lists, #ev.cards, table.concat(parts, ", ")))
end)

local entered, steps, done = false, 0, false
kyubu.on("lifecycle.world_enter", function() entered, steps = true, 0 end)

local function find_in(node, pred, depth)
  local t = g.ui_node_get(node)
  if not t then return nil end
  if pred(t) then return t end
  if (depth or 0) > 6 then return nil end
  for i = 0, t.children - 1 do
    local c = g.ui_node_child(node, i)
    if c then
      local f = find_in(c.node, pred, (depth or 0) + 1)
      if f then return f end
    end
  end
end

local copy, label_id
local function run()
  local names = false
  for _, c in ipairs(first_cards or {}) do names = names or c.world == "testworld" end
  local new_card = false
  for _, c in ipairs(first_cards or {}) do new_card = new_card or c.world == nil end
  check("world_list", lists >= 1 and names and new_card, ("%d lists, testworld %s, new world card %s"):format(lists, tostring(names), tostring(new_card)))

  local bar = g.ui_node_game("life_bar")
  check("life_bar", bar and bar.name == "lifebar", bar and bar.name)
  local before = g.ui_node_transform_get(bar.node)
  local why
  copy, why = g.ui_node_clone(bar.node, bar.parent)
  check("clone", copy ~= nil, tostring(why))
  local r = g.render_get()
  local ct = g.ui_node_transform_get(copy)
  local ok = g.ui_node_transform_set(copy, { x = r.width / 2 - 150, y = 120 })
  local moved = g.ui_node_transform_get(copy)
  check("anchor", ok == true and near(moved.x, r.width / 2 - 150) and near(moved.y, 120),
    ("%.1f,%.1f -> %.1f,%.1f; fields: corner %s"):format(ct.x, ct.y, moved.x, moved.y, tostring(moved.left)))
  ok, why = g.ui_node_stretch(copy, 150, 0)
  check("stretch", ok == true, tostring(why))
  ok, why = g.ui_node_set_text(copy, "name", "Probe name")
  say(("set child 'name': %s %s"):format(tostring(ok), tostring(why)))
  ok, why = g.ui_node_set_text(copy, "class", "Probe class")
  check("set_child_text", ok == true, tostring(why))
  g.ui_node_set_text(copy, "info", "")
  local fill = find_in(copy, function(n) return n.name == "bar" end)
  if fill then
    local t = g.ui_node_transform_get(fill.node)
    ok = g.ui_node_transform_set(fill.node, { scale_x = 0.5, scale_y = 1 })
    local t2 = g.ui_node_transform_get(fill.node)
    check("scale", ok == true and near(t2.scale_x, 0.5), ("%.2f -> %.2f"):format(t.scale_x, t2.scale_x))
  else
    check("scale", false, "no fill node")
  end
  local text = find_in(copy, function(n) return n.text end)
  check("text_node", text ~= nil, text and text.name)
  local after = g.ui_node_transform_get(bar.node)
  check("source_unchanged", near(after.x, before.x) and near(after.y, before.y), ("%.1f,%.1f"):format(after.x, after.y))
  label_id = select(2, g.ui_widget_create(bar.parent, function()
    g.ui_text_draw({ text = "a widget's line under the copy", x = r.width / 2, y = 190, size = 20, outline = 3, centre_x = true })
  end))
  check("widget_in_world", label_id ~= nil, tostring(label_id))
  rebuild()
  rebuild()
  say(("ready: %d passed, %d failed"):format(passed, failed))
end

local drawn = 0
kyubu.on("frame.begin", function()
  if not entered then return end
  steps = steps + 1
  if not done and steps == 450 then
    done = true
    local ok, err = pcall(run)
    if not ok then check("run", false, err) end
  elseif done then
    drawn = drawn + 1
    if drawn == 30 then say("shot now") end
  end
end)

kyubu.on("input.key", function(ev)
  if ev.down and not ev.is_repeat and ev.vk == 0x75 and copy then
    check("hide_copy", g.ui_node_set_visible(copy, false) == true and g.ui_remove(label_id) == true, "")
    say("hidden")
  end
end)
