-- ui_calls_proto: the 1.6 interface members at the title screen. "uic: <name> ok" or "uic: <name> FAIL", then "uic: ready"; the
-- replay clicks the rows and the copied button and drives the later stages with F6, F7 and F9. The mesh bounds and the title
-- menu's hover word are read with FFI (full trust) to check what the calls did. A 1024 x 768 window is assumed.
local ffi = require("ffi")
local g = kyubu.game
local say = function(t) kyubu.info("uic: " .. t) end
local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then passed = passed + 1 else failed = failed + 1 end
  say(("%s %s: %s"):format(name, ok and "ok" or "FAIL", tostring(detail)))
end
local u32 = ffi.typeof("uint32_t*")
local function word(a) return ffi.cast(u32, a)[0] end

local KEYS = { "life_bar", "minimap", "land_name", "riding_bar", "landscape", "info", "quest_tag", "small_quest_tag", "text_fx",
  "wait", "crosshair", "start_scene", "logo", "picroma", "start_menu_node", "templates", "character_select", "world_select",
  "world_create", "options_panel", "blackwidget_template", "creation_back_button", "character_name", "server_name",
  "world_seed", "world_name" }

local titles, ready, shown_frames = 0, false, 0
local draws, unsafe_in_draw, text_in_draw = 0, nil, nil
local rows, button_click, widget_id, widget_node = {}, nil, nil, nil
local button, panel, last_hover = nil, nil, nil

kyubu.on("ui.title_update", function(ev)
  titles = titles + 1
  if ev.visible then shown_frames = shown_frames + 1 end
end)
kyubu.on("lifecycle.shutdown", function() say("shutdown") end)

local function show(n)
  local t = g.ui_node_get(n)
  if not t then return "gone" end
  return ("name '%s' children %d%s%s%s%s"):format(t.name, t.children, t.visible and " shown" or " hidden",
    t.widget and " widget" or "", t.text and " text" or "", t.mesh and " mesh" or "")
end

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

-- the least and greatest x of a mesh node's points (plasma::SmoothMeshShape)
local function mesh_width(node)
  local shape = word(node + 0x34)
  local lo = ffi.cast("float*", shape + 0x878)[0]
  local hi = ffi.cast("float*", shape + 0x880)[0]
  return hi - lo
end

local function near(a, b) return math.abs(a - b) < 0.5 end

local function keys()
  local found, missing = 0, {}
  for _, k in ipairs(KEYS) do
    local t, why = g.ui_node_game(k)
    if t then
      found = found + 1
      say(("key %s: %s depth %d parent %s"):format(k, show(t.node), t.depth,
        t.parent ~= 0 and show(t.parent) or "none"))
    else
      missing[#missing + 1] = k .. " (" .. tostring(why) .. ")"
    end
  end
  check("keys", found == #KEYS, found .. " of " .. #KEYS .. ", missing: " .. table.concat(missing, ", "))
  local logo = g.ui_node_game("logo")
  check("key_logo", logo and logo.name == "cubeworld", logo and logo.name)
  local t, why = g.ui_node_game("nope")
  check("key_unknown", t == nil and tostring(why):find("keeps no node", 1, true) ~= nil, tostring(why))
end

local function copies()
  local scene = g.ui_node_game("start_scene")
  local black = g.ui_node_game("blackwidget_template")
  local back = g.ui_node_game("creation_back_button")
  if not (scene and black and back) then return check("templates", false, "a template is missing") end

  local copy, why = g.ui_node_clone(black.node, scene.node)
  local t = copy and g.ui_node_get(copy)
  check("clone", t and t.parent == scene.node and t.widget, copy and show(copy) or why)
  if not copy then return end
  panel = copy
  local ok = g.ui_node_set_visible(copy, false)
  check("hide", ok == true and g.ui_node_get(copy).visible == false, show(copy))
  ok = g.ui_node_set_visible(copy, true)
  check("show", ok == true and g.ui_node_get(copy).visible == true, show(copy))

  ok, why = g.ui_node_transform_set(copy, { left = 40, top = 300, width = 320, height = 90 })
  local tr = g.ui_node_transform_get(copy)
  check("widget_rect", ok == true and tr and near(tr.left, 40) and near(tr.top, 300) and near(tr.width, 320) and near(tr.height, 90),
    tr and ("%s: %.1f,%.1f %.1fx%.1f anchor %.1f,%.1f scale %.2f,%.2f"):format(tostring(why), tr.left or -1, tr.top or -1,
      tr.width or -1, tr.height or -1, tr.x or -1, tr.y or -1, tr.scale_x or -1, tr.scale_y or -1))

  local before_self = g.ui_node_transform_get(copy)
  ok = g.ui_node_transform_set(copy, { x = before_self.x + 10, y = before_self.y + 6 })
  local moved = g.ui_node_transform_get(copy)
  check("anchor", ok == true and near(moved.x, before_self.x + 10) and near(moved.y, before_self.y + 6) and near(moved.left, before_self.left + 10),
    ("anchor %.1f,%.1f -> %.1f,%.1f, corner %.1f -> %.1f"):format(before_self.x, before_self.y, moved.x, moved.y, before_self.left, moved.left))

  local mesh = find_in(copy, function(n) return n.mesh end)
  if mesh then
    local w = mesh_width(mesh.node)
    ok, why = g.ui_node_stretch(copy, 60, 0)
    local w2 = mesh_width(mesh.node)
    local template_mesh = find_in(black.node, function(n) return n.mesh end)
    check("stretch", ok == true and near(w2 - w, 60), ("%s %s: mesh '%s' %.1f -> %.1f, template's %.1f"):format(tostring(ok), tostring(why),
      mesh.name, w, w2, mesh_width(template_mesh.node)))
  else
    check("stretch", false, "the panel has no mesh")
  end

  button = g.ui_node_clone(back.node, scene.node)
  ok = g.ui_node_set_visible(button, true)   -- the template is hidden, and so is its copy
  check("button_shown", ok == true and g.ui_node_get(button).visible, show(button))
  local bk = g.ui_node_game("creation_back_button")
  check("held_depth", bk.depth == 1 and g.ui_node_game("blackwidget_template").depth == 0,
    ("back button %d, black template %d"):format(bk.depth, g.ui_node_game("blackwidget_template").depth))
  ok, why = g.ui_node_set_text(button, nil, "Probe button")
  check("set_text", ok == true, tostring(why))
  g.ui_node_transform_set(button, { left = 40, top = 200, width = 220, height = 50 })
  say("button: " .. show(button))
  local text = find_in(button, function(n) return n.text end)
  if text then
    local s = g.ui_text_style_get(text.node)
    ok, why = g.ui_text_style_set(text.node, { pixel_size = s.pixel_size + 6, outline = s.outline, centre = s.centre })
    local s2 = g.ui_text_style_get(text.node)
    check("text_style", ok == true and near(s2.pixel_size, s.pixel_size + 6),
      ("'%s' size %.1f -> %.1f outline %.1f centre %s"):format(text.name, s.pixel_size, s2.pixel_size, s2.outline, tostring(s2.centre)))
  else
    check("text_style", false, "the button has no text node")
  end
  local plain, pw = g.ui_text_style_get(scene.node)
  check("text_style_none", plain == nil, tostring(pw))

  local id
  id, why = g.ui_node_on_click(button, function(node)
    say(("clone clicked: %s"):format(node == button and "the button" or "another node"))
  end)
  check("on_click", id ~= nil, tostring(why))
  button_click = id
  local again, w2 = g.ui_node_on_click(button, function() end)
  check("on_click_twice", again == nil and tostring(w2):find("already", 1, true) ~= nil, tostring(w2))
  local own, w3 = g.ui_node_on_click(back.node, function() end)
  check("on_click_games_own", own == nil and tostring(w3):find("already", 1, true) ~= nil, tostring(w3))
  local none, w4 = g.ui_node_on_click(scene.node, function() end)
  check("on_click_no_widget", none == nil or g.ui_node_get(scene.node).widget, tostring(w4))

  local child = g.ui_node_child(copy, 0)
  if child then
    local bad, w5 = g.ui_node_set_parent(copy, child.node)
    check("parent_cycle", bad == nil, tostring(w5))
    bad, w5 = g.ui_node_clone(copy, child.node)
    check("clone_into_itself", bad == nil, tostring(w5))
  end
  local root = g.ui_node_get(nil)
  local bad, w6 = g.ui_node_set_parent(root.node, scene.node)
  check("parent_root", bad == nil, tostring(w6))
  ok = g.ui_node_set_parent(button, scene.node)
  local s = g.ui_node_get(scene.node)
  check("to_front", ok == true and g.ui_node_child(scene.node, s.children - 1).node == button, "last child of the start scene")
  local gone, w7 = g.ui_node_set_visible(0x1000, true)
  check("not_a_node", gone == nil, tostring(w7))
  local cx, cy = g.ui_node_cursor(button)
  check("cursor", type(cx) == "number" and type(cy) == "number", ("%s, %s"):format(tostring(cx), tostring(cy)))
end

local function widgets()
  local scene = g.ui_node_game("start_scene")
  local node, id = g.ui_widget_create(scene.node, function(d)
    draws = draws + 1
    if draws == 1 then
      unsafe_in_draw = { g.ui_node_set_visible(d.node, true) }
      say(("draw: node %s, screen %dx%d, transform %.2f %.2f %.2f %.2f %.1f %.1f"):format(d.node == widget_node and "mine" or "other",
        d.screen_width, d.screen_height, d.transform[1], d.transform[2], d.transform[3], d.transform[4], d.transform[5], d.transform[6]))
    end
    local ok, why = g.ui_text_draw({ text = "widget text at 512, 40", x = 512, y = 40, size = 28, outline = 4, rgba = 0xFFE040FF,
      centre_x = true, centre_y = true })
    g.ui_text_draw({ text = "left end at 40, 420", x = 40, y = 420, size = 20, outline = 3 })
    text_in_draw = text_in_draw or { ok, why }
  end)
  widget_node, widget_id = node, node and id or nil
  check("widget_create", node ~= nil, node and show(node) or id)
  local ok, why = g.ui_text_draw({ text = "outside", x = 1, y = 1 })
  check("text_outside_draw", ok == nil and tostring(why):find("draw", 1, true) ~= nil, tostring(why))
  local w, w2 = g.ui_text_width("Hello", 18), g.ui_text_width("Hello Hello", 18)
  local half = g.ui_text_width("Hello", 9)
  check("text_width", w and w2 and half and w > 10 and w2 > 2 * w and near(half * 2, w), ("%s, %s, half size %s"):format(tostring(w), tostring(w2), tostring(half)))
end

local function title_rows()
  local function row(n)
    return g.title_item_add("Probe row " .. n, function()
      say("row " .. n .. " clicked")
      if n == 2 then
        local ok = g.title_items_hide(true)
        say("hidden " .. tostring(ok))
      end
    end)
  end
  for i = 1, 2 do
    local id, why = row(i)
    check("row_add_" .. i, id ~= nil, tostring(why))
    rows[i] = id
  end
  local a, b = row(3), row(4)
  local c, why = row(5)
  check("row_limit", a and b and c == nil and tostring(why):find("already", 1, true) ~= nil, tostring(why))
  g.ui_remove(a)
  g.ui_remove(b)
  local ok, w2 = g.ui_remove(99999)
  check("remove_unknown", ok == nil, tostring(w2))
end

local function run()
  local r = g.render_get()
  say(("window %dx%d, title updates %d"):format(r.width, r.height, titles))
  keys()
  copies()
  widgets()
  title_rows()
end

local frames = 0
kyubu.on("frame.begin", function()
  if not ready and shown_frames >= 60 then
    ready = true
    local ok, err = pcall(run)
    if not ok then check("run", false, err) end
    frames = 0
    return
  end
  if not ready then return end
  frames = frames + 1
  if frames == 30 then
    check("draws", draws > 5, draws .. " draws")
    check("write_in_draw", unsafe_in_draw and unsafe_in_draw[1] == nil, unsafe_in_draw and tostring(unsafe_in_draw[2]))
    check("text_draw", text_in_draw and text_in_draw[1] == true, text_in_draw and tostring(text_in_draw[2]))
    say(("ready: %d passed, %d failed"):format(passed, failed))
  end
  local menu = g.ui_node_game("start_menu_node")
  if menu then
    local widget = word(menu.node + 0x40)
    local hover = ffi.cast("int32_t*", widget + 0x160)[0]
    if hover ~= last_hover then
      last_hover = hover
      if frames > 30 then say("hover " .. hover) end
    end
  end
end)

kyubu.on("input.key", function(ev)
  if not ev.down or ev.is_repeat then return end
  if ev.vk == 0x75 then       -- F6: the rows back
    say("shown again " .. tostring(g.title_items_hide(false)))
  elseif ev.vk == 0x76 then   -- F7: everything ended
    local a, b = g.ui_remove(rows[1]), g.ui_remove(rows[2])
    local c, d = g.ui_remove(button_click), g.ui_remove(widget_id)
    check("removed", a and b and c and d, ("%s %s %s %s"):format(tostring(a), tostring(b), tostring(c), tostring(d)))
    local t = g.ui_node_get(widget_node)
    check("widget_hidden", t and not t.visible, t and show(widget_node))
    say(("removed: %d draws so far"):format(draws))
  elseif ev.vk == 0x78 then   -- F9: one row, so that Exit is the loader's
    say(("draws after removal: %d"):format(draws))
    local again, why = g.ui_node_on_click(button, function() say("clone clicked after a new handler") end)
    check("on_click_again", again ~= nil, tostring(why))
    rows[1] = g.title_item_add("Probe row 1", function() say("row 1 clicked") end)
    say(("exit armed: %d passed, %d failed"):format(passed, failed))
  end
end)
