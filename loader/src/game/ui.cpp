// The UI's scene tree and the render device, read (docs/game-api.md, ui_node_find, ui_node_get, ui_node_child, ui_node_game and
// render_get; mapping/atlas/primitives.md, Interface; mapping/atlas/ui.md, The title screen). The changes are in ui_write.cpp.
//
// The scene is plasma's tree of nodes under the engine's root. These functions take no GameCall: at the title screen no
// World has stepped, so there is no game thread to ask for. They check the mod, the side, the primitive and that the call
// is on the main thread, the thread that draws and that changes the tree, so a walk sees a tree that does not move. Every
// address is read through safe_read. A node the caller names is accepted only when the tree holds it: its parent links lead
// to the root and each node on the way is in its parent's child list. So the address of a node that was freed is
// KY_E_GONE (a freed block that still looks like a node fails the child-list check), whatever its memory holds. A chain
// that reaches a node the controller holds (ui_node_game's keys) is accepted too: the game keeps its templates outside the
// tree.
#include <windows.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include "api.h"
#include "call.h"
#include "game.h"
#include "game_hooks.h"
#include "guard.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"
#include "ui_scene.h"

namespace kyubu::game {

namespace {

// The nodes the controller keeps, by their field's name in mapping/ (ui_node_game's keys).
struct Held {
    const char* key;
    size_t offset;
};
#define KY_HELD(f) {#f, offsetof(cube_GameController, f)}
constexpr Held kHeld[] = {
    KY_HELD(life_bar), KY_HELD(minimap), KY_HELD(land_name), KY_HELD(riding_bar), KY_HELD(landscape), KY_HELD(info),
    KY_HELD(quest_tag), KY_HELD(small_quest_tag), KY_HELD(text_fx), KY_HELD(wait), KY_HELD(crosshair), KY_HELD(start_scene),
    KY_HELD(logo), KY_HELD(picroma), KY_HELD(start_menu_node), KY_HELD(templates), KY_HELD(character_select),
    KY_HELD(world_select), KY_HELD(world_create), KY_HELD(options_panel), KY_HELD(blackwidget_template),
    KY_HELD(creation_back_button), KY_HELD(character_name), KY_HELD(server_name), KY_HELD(world_seed), KY_HELD(world_name),
};
#undef KY_HELD

constexpr uint32_t kMaxDepth = 40, kMaxNodes = 20000, kMaxChildren = 4096;
// The smallest KyubuUiNode a caller can pass: `size` and the count of children.
constexpr uint32_t kNodeMinSize = offsetof(KyubuUiNode, children) + sizeof(uint32_t);

template <typename T>
bool read(uintptr_t addr, T& out) {
    return addr && safe_read(addr, &out, sizeof out);
}

// One node of a walk: its address, its parent's and its depth.
struct Found {
    uintptr_t node = 0, parent = 0;
    uint32_t depth = 0;
};

// The children of a node, in the order they are drawn in. False when the list cannot be read.
bool children_of(uintptr_t node, uint32_t* count, uintptr_t* out, uint32_t cap) {
    std_list list = {};
    if (!read(node + offsetof(plasma_Node, children), list) || !list.head) return false;
    uint32_t n = 0;
    uintptr_t item = 0;
    if (!read(reinterpret_cast<uintptr_t>(list.head) + offsetof(std_list_node, next), item)) return false;
    const uintptr_t head = reinterpret_cast<uintptr_t>(list.head);
    while (item && item != head && n < kMaxChildren) {
        uintptr_t child = 0, next = 0;
        if (!read(item + sizeof(std_list_node), child) || !read(item + offsetof(std_list_node, next), next)) return false;
        if (out && n < cap) out[n] = child;
        ++n;
        item = next;
    }
    *count = n;
    return true;
}

// A depth-first walk from the root, in drawing order. `visit` returns true to stop.
template <typename F>
bool walk(uintptr_t node, uintptr_t parent, uint32_t depth, uint32_t* budget, F& visit) {
    if (!node || depth > kMaxDepth || *budget == 0) return false;
    --*budget;
    if (visit(Found{node, parent, depth})) return true;
    uint32_t count = 0;
    uintptr_t kids[256];
    if (!children_of(node, &count, kids, 256)) return false;
    for (uint32_t i = 0; i < count && i < 256; ++i)
        if (walk(kids[i], node, depth + 1, budget, visit)) return true;
    return false;
}

bool read_name(uintptr_t node, std::string& out) {
    std_wstring w = {};
    if (!read(node + offsetof(plasma_Node, name), w)) return false;
    if (w.size > 4096 || w.capacity < w.size) return false;
    const uintptr_t text = w.capacity > 7 ? reinterpret_cast<uintptr_t>(w.bx.ptr) : node + offsetof(plasma_Node, name);
    wchar_t buf[64] = {};
    const uint32_t n = w.size < 63 ? w.size : 63;
    if (n && !safe_read(text, buf, n * sizeof(wchar_t))) return false;
    char utf8[3 * 64 + 1] = {};
    int len = n ? WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, utf8, (int)sizeof utf8 - 1, nullptr, nullptr) : 0;
    out.assign(utf8, len > 0 ? (size_t)len : 0);
    return true;
}

// Describes a node the walk reached into the caller's struct, as much of it as the caller's `size` takes.
KyubuResult describe(const Found& f, KyubuUiNode* out) {
    KyubuUiNode info = {};
    info.size = sizeof info;
    info.node = f.node;
    info.parent = f.parent;
    info.depth = f.depth;
    uint32_t count = 0;
    if (!children_of(f.node, &count, nullptr, 0)) return KY_E_ACCESS;
    info.children = count;
    info.colour[0] = info.colour[1] = info.colour[2] = info.colour[3] = 1.0f;
    uintptr_t display = 0;
    if (read(f.node + offsetof(plasma_Node, display), display) && display) {
        uint32_t index = 0;
        uintptr_t table = 0;
        if (read(display + offsetof(plasma_Display, colour_index), index) && index < 4096 &&
            read(display + offsetof(plasma_Display, colour_table), table) && table) {
            float row[4];
            if (safe_read(table + index * sizeof row, row, sizeof row)) memcpy(info.colour, row, sizeof row);
        }
    }
    std::string name;
    if (read_name(f.node, name)) {
        for (char& c : name)
            if ((unsigned char)c < 0x20) c = '?';
        strncpy(info.name, name.c_str(), sizeof info.name - 1);
    }
    uintptr_t widget = 0, shape = 0, values = 0;
    int32_t type = 0, key = 0, shown = 1;
    if (display && read(display + offsetof(plasma_Display, key), key) && key >= 0 && key < 4096 &&
        read(display + offsetof(plasma_Display, visible_values), values) && values)
        read(values + key * sizeof(int32_t), shown);
    if (shown) info.flags |= KY_UI_NODE_VISIBLE;
    if (read(f.node + offsetof(plasma_Node, widget), widget) && widget) info.flags |= KY_UI_NODE_WIDGET;
    if (read(f.node + offsetof(plasma_Node, shape), shape) && shape && read(shape + offsetof(plasma_Shape, type), type)) {
        if (type == 3) info.flags |= KY_UI_NODE_TEXT;
        if (type == 2) info.flags |= KY_UI_NODE_MESH;
    }
    const uint32_t n = out->size < sizeof info ? out->size : (uint32_t)sizeof info;
    memcpy(reinterpret_cast<char*>(out) + sizeof(uint32_t), reinterpret_cast<const char*>(&info) + sizeof(uint32_t),
           n - sizeof(uint32_t));
    return KY_OK;
}

// Whether `node` is in `parent`'s child list.
bool has_child(uintptr_t parent, uintptr_t node) {
    std_list list = {};
    if (!read(parent + offsetof(plasma_Node, children), list) || !list.head) return false;
    const uintptr_t head = reinterpret_cast<uintptr_t>(list.head);
    uintptr_t item = 0;
    if (!read(head + offsetof(std_list_node, next), item)) return false;
    for (uint32_t n = 0; item && item != head && n < kMaxChildren; ++n) {
        uintptr_t child = 0, next = 0;
        if (!read(item + sizeof(std_list_node), child) || !read(item + offsetof(std_list_node, next), next)) return false;
        if (child == node) return true;
        item = next;
    }
    return false;
}

// Whether the controller holds `node` itself.
bool held(uintptr_t node) {
    const uintptr_t controller = ui_controller();
    uintptr_t value = 0;
    if (!controller || !node) return false;
    for (const Held& h : kHeld)
        if (read(controller + h.offset, value) && value == node) return true;
    return false;
}

KyubuResult enter(KyubuModHandle self, const char* fn) {
    Mod* mod = nullptr;
    KyubuSide side = KY_SIDE_NONE;
    return ui_enter(self, Prim::ui, fn, &mod, &side);
}

KyubuResult check_out(KyubuUiNode* out, const char* fn, KyubuModHandle self) {
    if (out && out->size >= kNodeMinSize) return KY_OK;
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    return note_refusal(mod, side, fn, KY_E_INVALID_ARG,
                        out ? fmt("out->size is %u, below %u", out->size, kNodeMinSize) : std::string("out is NULL"));
}

KyubuResult KYUBU_CALL k_ui_node_find(KyubuModHandle self, const char* name, uint32_t nth, KyubuUiNode* out) {
    KyubuResult r = enter(self, "ui_node_find");
    if (r != KY_OK) return r;
    if (!name) return note_refusal(nullptr, KY_SIDE_CLIENT, "ui_node_find", KY_E_INVALID_ARG, "name is NULL");
    if ((r = check_out(out, "ui_node_find", self)) != KY_OK) return r;
    UiNodeAt root;
    if ((r = ui_locate(0, &root)) != KY_OK) return r;
    uint32_t budget = kMaxNodes, seen = 0;
    Found match;
    bool got = false;
    auto visit = [&](const Found& f) {
        std::string n;
        if (!read_name(f.node, n) || n != name) return false;
        if (seen++ < nth) return false;
        match = f;
        got = true;
        return true;
    };
    walk(root.node, 0, 0, &budget, visit);
    if (!got) return KY_E_NOT_FOUND;
    return describe(match, out);
}

KyubuResult KYUBU_CALL k_ui_node_get(KyubuModHandle self, uintptr_t node, KyubuUiNode* out) {
    KyubuResult r = enter(self, "ui_node_get");
    if (r != KY_OK) return r;
    if ((r = check_out(out, "ui_node_get", self)) != KY_OK) return r;
    UiNodeAt f;
    if ((r = ui_locate(node, &f)) != KY_OK) return r;
    return ui_describe(f, out);
}

KyubuResult KYUBU_CALL k_ui_node_child(KyubuModHandle self, uintptr_t node, uint32_t index, KyubuUiNode* out) {
    KyubuResult r = enter(self, "ui_node_child");
    if (r != KY_OK) return r;
    if ((r = check_out(out, "ui_node_child", self)) != KY_OK) return r;
    UiNodeAt parent;
    if ((r = ui_locate(node, &parent)) != KY_OK) return r;
    uint32_t count = 0;
    uintptr_t kids[256];
    if (!children_of(parent.node, &count, kids, 256)) return KY_E_ACCESS;
    if (index >= count || index >= 256) return KY_E_NOT_FOUND;
    return describe(Found{kids[index], parent.node, parent.depth + 1}, out);
}

KyubuResult KYUBU_CALL k_ui_node_game(KyubuModHandle self, const char* key, KyubuUiNode* out) {
    Mod* mod = nullptr;
    KyubuSide side = KY_SIDE_NONE;
    KyubuResult r = ui_enter(self, Prim::ui_write, "ui_node_game", &mod, &side);
    if (r != KY_OK) return r;
    if ((r = check_out(out, "ui_node_game", self)) != KY_OK) return r;
    const Held* found = nullptr;
    for (const Held& h : kHeld)
        if (key && strcmp(h.key, key) == 0) found = &h;
    if (!found)
        return note_refusal(mod, side, "ui_node_game", KY_E_NOT_FOUND,
                            fmt("the game keeps no node named \"%.40s\" (docs/game-api.md lists them)", key ? key : "(NULL)"));
    const uintptr_t controller = ui_controller();
    uintptr_t node = 0;
    if (!controller || !read(controller + found->offset, node) || !node) return KY_E_PHASE;
    UiNodeAt at;
    if ((r = ui_locate(node, &at)) != KY_OK) return r;
    return ui_describe(at, out);
}

KyubuResult KYUBU_CALL k_render_get(KyubuModHandle self, KyubuRenderData* out) {
    KyubuResult r = enter(self, "render_get");
    if (r != KY_OK) return r;
    if (!out) return note_refusal(nullptr, KY_SIDE_CLIENT, "render_get", KY_E_INVALID_ARG, "out is NULL");
    const uintptr_t base = ui_engine();
    if (!base) return KY_E_PHASE;
    uintptr_t device = 0;
    int32_t width = 0, height = 0;
    if (!read(base + offsetof(plasma_D3D9Engine, device), device) || !device ||
        !read(base + offsetof(plasma_D3D9Engine, width), width) || !read(base + offsetof(plasma_D3D9Engine, height), height))
        return KY_E_PHASE;
    out->device = reinterpret_cast<void*>(device);
    out->width = width > 0 ? (uint32_t)width : 0;
    out->height = height > 0 ? (uint32_t)height : 0;
    return KY_OK;
}

}  // namespace

KyubuResult ui_enter(KyubuModHandle self, Prim prim, const char* fn, Mod** mod_out, KyubuSide* side_out) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    *mod_out = mod;
    *side_out = side;
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    if (!api_side_allowed(fn, side))
        return note_refusal(mod, side, fn, KY_E_SIDE, std::string(fn) + " is client-only and was called from the server side");
    std::string why;
    // every function reads the tree, so the read primitive comes first
    if (!available(Prim::ui, &why))
        return note_refusal(mod, side, fn, KY_E_UNAVAILABLE, std::string("ui is unavailable: ") + why);
    if (!available(prim, &why))
        return note_refusal(mod, side, fn, KY_E_UNAVAILABLE, std::string(prim_name(prim)) + " is unavailable: " + why);
    if (!kyubu::on_main_thread())
        return note_refusal(mod, side, fn, KY_E_UNSAFE, std::string(fn) + " is not on the main thread (use run_on_main_thread)");
    return KY_OK;
}

namespace {
thread_local uintptr_t t_building = 0;
}

void ui_set_building(uintptr_t controller) { t_building = controller; }

uintptr_t ui_controller() {
    const uintptr_t global = verified_symbol("cube::game_controller");
    uintptr_t controller = 0;
    return read(global, controller) && controller ? controller : t_building;
}

uintptr_t ui_engine() {
    const uintptr_t controller = ui_controller();
    uintptr_t eng = 0;
    return controller && read(controller + offsetof(cube_GameController, engine), eng) ? eng : 0;
}

uintptr_t ui_root() {
    const uintptr_t eng = ui_engine();
    uintptr_t root = 0;
    return eng && read(eng + offsetof(plasma_D3D9Engine, root), root) ? root : 0;
}

KyubuResult ui_locate(uintptr_t address, UiNodeAt* found) {
    const uintptr_t root = ui_root();
    if (!root) return KY_E_PHASE;
    if (!address || address == root) {
        *found = UiNodeAt{root, 0, 0};
        return KY_OK;
    }
    const bool templates = available(Prim::ui_write);   // only verified fields of the controller can vouch for a node
    uintptr_t cur = address, first_parent = 0;
    uint32_t held_depth = 0;
    bool vouched = false;   // a node on the way, or the node itself, is one the controller holds
    for (uint32_t depth = 0; depth <= kMaxDepth; ++depth) {
        if (cur == root) {
            *found = UiNodeAt{address, first_parent, depth};
            return KY_OK;
        }
        if (templates && held(cur)) {
            vouched = true;
            held_depth = depth;
        }
        uintptr_t parent = 0;
        if (!read(cur + offsetof(plasma_Node, parent), parent) || !parent || !has_child(parent, cur)) break;
        if (depth == 0) first_parent = parent;
        cur = parent;
    }
    // outside the tree: its depth counts from the highest node the controller holds
    if (!vouched) return KY_E_GONE;
    *found = UiNodeAt{address, first_parent, held_depth};
    return KY_OK;
}

KyubuResult ui_describe(const UiNodeAt& at, KyubuUiNode* out) { return describe(Found{at.node, at.parent, at.depth}, out); }

bool ui_node_name(uintptr_t node, std::string& out) { return read_name(node, out); }

bool ui_children(uintptr_t node, std::vector<uintptr_t>& out) {
    uint32_t count = 0;
    if (!children_of(node, &count, nullptr, 0)) return false;
    out.assign(count, 0);
    if (count && !children_of(node, &count, out.data(), (uint32_t)out.size())) return false;
    if (count < out.size()) out.resize(count);
    return true;
}

void ui_subtree(uintptr_t node, std::vector<uintptr_t>& out) {
    uint32_t budget = kMaxNodes;
    auto visit = [&](const Found& f) {
        out.push_back(f.node);
        return false;
    };
    walk(node, 0, 0, &budget, visit);
}

void fill_ui(KyubuApi& a) {
    a.ui_node_find = k_ui_node_find;
    a.ui_node_get = k_ui_node_get;
    a.ui_node_child = k_ui_node_child;
    a.render_get = k_render_get;
    a.ui_node_game = k_ui_node_game;
    fill_ui_write(a);
    fill_ui_widgets(a);
    fill_ui_title(a);
}

}  // namespace kyubu::game
