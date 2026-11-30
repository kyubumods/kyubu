// Changing the interface (docs/game-api.md, ui_node_clone and after; mapping/atlas/primitives.md, Interface changes). Copies,
// parents and texts go through the game's own functions; a node's visibility, scale, anchor and text look are the values the
// game's animations keep in the node's display, transformation and shape, written as the game writes them and followed by their
// attributesChanged. Every node is checked against the tree first (ui_locate), on the main thread, never during a widget's draw.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "guard.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"
#include "ui_scene.h"

namespace kyubu::game {

namespace {

constexpr uint32_t kTextMax = 1023, kNameMax = 63;
constexpr int32_t kShapeMesh = 2, kShapeText = 3;
constexpr int32_t kTextCentreFlag = 1;                 // plasma::TextShape.flags
constexpr int kVirtualChanged = 1, kVirtualStretch = 12;
constexpr int32_t kKeyMax = 4096;                      // an attribute's index past this is not an attribute

using ChangedFn = void(__fastcall*)(void* self, void* edx, int reason);
using StretchFn = void(__fastcall*)(void* shape, void* edx, const float* origin, const float* size, const float* target,
                                    const float* target_size, const float* from, const float* to);

std::map<std::string, std::vector<uintptr_t>> g_copies;   // by mod id: what ui_drop_mod hides

template <typename T>
bool rd(uintptr_t a, T& v) {
    return a && safe_read(a, &v, sizeof v);
}
template <typename T>
bool wr(uintptr_t a, const T& v) {
    return a && safe_write(a, &v, sizeof v);
}

void* fn_at(uintptr_t object, int slot) {
    uintptr_t vtable = 0, f = 0;
    return rd(object, vtable) && rd(vtable + slot * sizeof(void*), f) ? reinterpret_cast<void*>(f) : nullptr;
}

void changed(uintptr_t object) {
    if (const auto f = reinterpret_cast<ChangedFn>(fn_at(object, kVirtualChanged))) f(reinterpret_cast<void*>(object), nullptr, 1);
}

#define KY_UI_ENTER(name)                                                                     \
    Mod* mod = nullptr;                                                                       \
    KyubuSide side = KY_SIDE_NONE;                                                            \
    KyubuResult result = ui_enter(self, Prim::ui_write, name, &mod, &side);                   \
    if (result != KY_OK) return result;                                                       \
    auto refuse = [&](KyubuResult r, const std::string& why) { return note_refusal(mod, side, name, r, why); }

#define KY_UI_ENTER_WRITE(name)                                                               \
    Mod* mod = nullptr;                                                                       \
    KyubuSide side = KY_SIDE_NONE;                                                            \
    KyubuResult result = ui_enter_write(self, Prim::ui_write, name, &mod, &side);             \
    if (result != KY_OK) return result;                                                       \
    auto refuse = [&](KyubuResult r, const std::string& why) { return note_refusal(mod, side, name, r, why); }

// A node a mod names: not 0, and held by the interface.
#define KY_UI_NODE(var, address)                                                              \
    UiNodeAt var;                                                                             \
    if (!(address)) return refuse(KY_E_INVALID_ARG, "node is 0");                             \
    if ((result = ui_locate(address, &var)) != KY_OK) return refuse(result, "the interface does not hold that node")

// ---- parts of a node -----------------------------------------------------------------------------------------------------
uintptr_t field_of(uintptr_t node, size_t offset) {
    uintptr_t v = 0;
    return rd(node + offset, v) ? v : 0;
}
uintptr_t widget_of(uintptr_t node) { return field_of(node, offsetof(plasma_Node, widget)); }
uintptr_t shape_of(uintptr_t node, int32_t wanted) {
    const uintptr_t shape = field_of(node, offsetof(plasma_Node, shape));
    int32_t type = 0;
    return shape && rd(shape + offsetof(plasma_Shape, type), type) && type == wanted ? shape : 0;
}

// The address of the value in use of an animatable attribute: values + key * stride floats. 0 when it cannot be read.
uintptr_t attribute(uintptr_t object, size_t key_at, size_t values_at, size_t floats) {
    int32_t key = -1;
    uintptr_t values = 0;
    if (!rd(object + key_at, key) || key < 0 || key >= kKeyMax || !rd(object + values_at, values) || !values) return 0;
    return values + static_cast<size_t>(key) * floats * sizeof(float);
}
uintptr_t translation(uintptr_t t) {
    return attribute(t, offsetof(plasma_Transformation, translation_key), offsetof(plasma_Transformation, translation_values), 2);
}
uintptr_t pivot(uintptr_t t) {
    return attribute(t, offsetof(plasma_Transformation, pivot_key), offsetof(plasma_Transformation, pivot_values), 2);
}
uintptr_t deformation(uintptr_t t) {
    return attribute(t, offsetof(plasma_Transformation, deformation_key), offsetof(plasma_Transformation, deformation_values), 16);
}

// ---- the calls -------------------------------------------------------------------------------------------------------------
KyubuResult KYUBU_CALL k_clone(KyubuModHandle self, uintptr_t node, uintptr_t parent, uintptr_t* out) {
    KY_UI_ENTER_WRITE("ui_node_clone");
    if (!out) return refuse(KY_E_INVALID_ARG, "out is NULL");
    KY_UI_NODE(source, node);
    UiNodeAt under;
    if ((result = ui_locate(parent, &under)) != KY_OK) return refuse(result, "the interface does not hold the parent");
    if (source.node == ui_root()) return refuse(KY_E_INVALID_ARG, "the root cannot be copied");
    std::vector<uintptr_t> tree;
    ui_subtree(source.node, tree);
    if (std::find(tree.begin(), tree.end(), under.node) != tree.end())
        return refuse(KY_E_INVALID_ARG, "the parent is the node or under it");
    const auto clone = (cw_plasma_Node_clone_fn)verified_symbol(CW_SYM_plasma_Node_clone);
    if (!clone) return refuse(KY_E_INTERNAL, "plasma::Node::clone did not resolve");
    const uintptr_t copy = reinterpret_cast<uintptr_t>(clone(reinterpret_cast<void*>(source.node), nullptr, reinterpret_cast<void*>(under.node)));
    if (!copy) return refuse(KY_E_INTERNAL, "the game made no copy");
    ui_note_copy(mod->id, copy);
    *out = copy;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_set_parent(KyubuModHandle self, uintptr_t node, uintptr_t parent) {
    KY_UI_ENTER_WRITE("ui_node_set_parent");
    KY_UI_NODE(child, node);
    UiNodeAt under;
    if ((result = ui_locate(parent, &under)) != KY_OK) return refuse(result, "the interface does not hold the parent");
    if (child.node == ui_root()) return refuse(KY_E_INVALID_ARG, "the root has no parent");
    std::vector<uintptr_t> tree;
    ui_subtree(child.node, tree);
    if (std::find(tree.begin(), tree.end(), under.node) != tree.end())
        return refuse(KY_E_INVALID_ARG, "the parent is the node or under it");
    const auto set = (cw_plasma_Node_setParent_fn)verified_symbol(CW_SYM_plasma_Node_setParent);
    if (!set) return refuse(KY_E_INTERNAL, "plasma::Node::setParent did not resolve");
    set(reinterpret_cast<void*>(child.node), nullptr, reinterpret_cast<void*>(under.node));
    return KY_OK;
}

KyubuResult KYUBU_CALL k_set_visible(KyubuModHandle self, uintptr_t node, int visible) {
    KY_UI_ENTER_WRITE("ui_node_set_visible");
    KY_UI_NODE(at, node);
    if (!ui_set_shown(at.node, visible != 0)) return refuse(KY_E_ACCESS, "the node has no visible switch");
    return KY_OK;
}

KyubuResult KYUBU_CALL k_set_text(KyubuModHandle self, uintptr_t node, const char* child, const char* utf8) {
    KY_UI_ENTER_WRITE("ui_node_set_text");
    KY_UI_NODE(at, node);
    if (!utf8 || strnlen(utf8, kTextMax + 1) > kTextMax) return refuse(KY_E_INVALID_ARG, fmt("utf8 must be a text of up to %u bytes", kTextMax));
    if (child && (!*child || strnlen(child, kNameMax + 1) > kNameMax))
        return refuse(KY_E_INVALID_ARG, fmt("child must be NULL or a name of 1 to %u bytes", kNameMax));
    const std::wstring text = widen(utf8);
    const std_wstring value = ui_borrow(text);
    if (!child) {
        const auto set = (cw_plasma_Node_setText_fn)verified_symbol(CW_SYM_plasma_Node_setText);
        if (!set) return refuse(KY_E_INTERNAL, "plasma::Node::setText did not resolve");
        set(reinterpret_cast<void*>(at.node), nullptr, &value);
        return KY_OK;
    }
    const std::wstring name = widen(child);
    const std_wstring key = ui_borrow(name);
    const auto set = (cw_plasma_Node_setChildText_fn)verified_symbol(CW_SYM_plasma_Node_setChildText);
    if (!set) return refuse(KY_E_INTERNAL, "plasma::Node::setChildText did not resolve");
    set(reinterpret_cast<void*>(at.node), nullptr, &key, &value, 1);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_transform_get(KyubuModHandle self, uintptr_t node, KyubuUiTransform* out) {
    KY_UI_ENTER("ui_node_transform_get");
    if (!out || out->size < sizeof *out) return refuse(KY_E_INVALID_ARG, "out is NULL or out->size is below the struct's");
    KY_UI_NODE(at, node);
    KyubuUiTransform t = {};
    t.size = out->size;
    t.scale_x = t.scale_y = 1.0f;
    if (const uintptr_t tr = field_of(at.node, offsetof(plasma_Node, transformation))) {
        float pos[2], piv[2], m[6];
        const uintptr_t p = translation(tr), v = pivot(tr), d = deformation(tr);
        if (p && v && rd(p, pos) && rd(v, piv)) {
            t.x = pos[0] + piv[0];
            t.y = pos[1] + piv[1];
            t.fields |= KY_UI_ANCHOR;
        }
        if (d && rd(d, m)) {
            t.scale_x = m[0];
            t.scale_y = m[5];
            t.fields |= KY_UI_SCALE;
        }
    }
    if (const uintptr_t w = widget_of(at.node)) {
        const auto position = (cw_plasma_Widget_getPosition_fn)verified_symbol(CW_SYM_plasma_Widget_getPosition);
        const auto size = (cw_plasma_Widget_getSize_fn)verified_symbol(CW_SYM_plasma_Widget_getSize);
        if (!position || !size) return refuse(KY_E_INTERNAL, "the widget's place did not resolve");
        float xy[2] = {0, 0}, wh[2] = {0, 0};
        position(reinterpret_cast<void*>(w), nullptr, xy);
        size(reinterpret_cast<void*>(w), nullptr, wh);
        t.left = xy[0];
        t.top = xy[1];
        t.width = wh[0];
        t.height = wh[1];
        t.fields |= KY_UI_CORNER | KY_UI_SIZE;
    }
    memcpy(out, &t, sizeof t);
    out->size = t.size;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_transform_set(KyubuModHandle self, uintptr_t node, const KyubuUiTransform* in) {
    KY_UI_ENTER_WRITE("ui_node_transform_set");
    if (!in || in->size < sizeof *in) return refuse(KY_E_INVALID_ARG, "in is NULL or in->size is below the struct's");
    const uint32_t f = in->fields;
    constexpr uint32_t kAll = KY_UI_ANCHOR | KY_UI_SCALE | KY_UI_CORNER | KY_UI_SIZE;
    if (!f || (f & ~kAll)) return refuse(KY_E_INVALID_ARG, fmt("fields is 0x%x: none, or unknown bits", f));
    const struct { uint32_t bit; float a, b; } values[] = {
        {KY_UI_ANCHOR, in->x, in->y}, {KY_UI_SCALE, in->scale_x, in->scale_y},
        {KY_UI_CORNER, in->left, in->top}, {KY_UI_SIZE, in->width, in->height}};
    for (const auto& v : values)
        if ((f & v.bit) && !(std::isfinite(v.a) && std::isfinite(v.b) && std::fabs(v.a) < 1e7f && std::fabs(v.b) < 1e7f))
            return refuse(KY_E_INVALID_ARG, "a value is not a finite number below 10 million");
    if ((f & KY_UI_SIZE) && (in->width < 0 || in->height < 0)) return refuse(KY_E_INVALID_ARG, "a size is negative");
    KY_UI_NODE(at, node);

    const uintptr_t widget = widget_of(at.node);
    if ((f & (KY_UI_CORNER | KY_UI_SIZE)) && !widget) return refuse(KY_E_INVALID_ARG, "the node has no widget: no corner or size");
    const uintptr_t tr = field_of(at.node, offsetof(plasma_Node, transformation));
    const uintptr_t p = tr ? translation(tr) : 0, v = tr ? pivot(tr) : 0, d = tr ? deformation(tr) : 0;
    if ((f & KY_UI_ANCHOR) && (!p || !v)) return refuse(KY_E_INVALID_ARG, "the node has no anchor");
    if ((f & KY_UI_SCALE) && !d) return refuse(KY_E_INVALID_ARG, "the node has no scale");

    // the size first: a widget is placed by its corner
    if (f & KY_UI_SIZE) {
        const auto size = (cw_plasma_Widget_setSize_fn)verified_symbol(CW_SYM_plasma_Widget_setSize);
        if (!size) return refuse(KY_E_INTERNAL, "plasma::Widget::setSize did not resolve");
        size(reinterpret_cast<plasma_Widget*>(widget), nullptr, in->width, in->height, 1);
    }
    if (f & KY_UI_CORNER) {
        const auto position = (cw_plasma_Widget_setPosition_fn)verified_symbol(CW_SYM_plasma_Widget_setPosition);
        if (!position) return refuse(KY_E_INTERNAL, "plasma::Widget::setPosition did not resolve");
        position(reinterpret_cast<plasma_Widget*>(widget), nullptr, in->left, in->top, 1);
    }
    bool wrote = false;
    if (f & KY_UI_SCALE) {
        float m[16] = {};
        m[0] = in->scale_x;
        m[5] = in->scale_y;
        m[10] = m[15] = 1.0f;
        wrote = wr(d, m);
    }
    if (f & KY_UI_ANCHOR) {
        float piv[2];
        if (!rd(v, piv)) return refuse(KY_E_ACCESS, "the node's pivot cannot be read");
        const float pos[2] = {in->x - piv[0], in->y - piv[1]};
        wrote = wr(p, pos) || wrote;
    }
    if (wrote) changed(tr);
    return KY_OK;
}

// Lengthens a mesh in its middle along one axis (0 x, 1 y) with the engine's own stretch, from a band a hundredth wide there.
void lengthen(uintptr_t shape, int axis, float add) {
    float lo[2], hi[2];
    if (!rd(shape + offsetof(plasma_SmoothMeshShape, bounds_min), lo) || !rd(shape + offsetof(plasma_SmoothMeshShape, bounds_max), hi))
        return;
    const auto stretch = reinterpret_cast<StretchFn>(fn_at(shape, kVirtualStretch));
    if (!stretch) return;
    float origin[2] = {-100000.0f, -100000.0f}, size[2] = {200000.0f, 200000.0f}, target[2] = {200000.0f, 200000.0f};
    origin[axis] = (lo[axis] + hi[axis]) * 0.5f;
    size[axis] = 0.01f;
    target[axis] = 0.01f + add;
    float identity[16] = {};
    for (int i = 0; i < 16; i += 5) identity[i] = 1.0f;
    stretch(reinterpret_cast<void*>(shape), nullptr, origin, size, origin, target, identity, identity);
    changed(shape);
}

KyubuResult KYUBU_CALL k_stretch(KyubuModHandle self, uintptr_t node, float add_width, float add_height) {
    KY_UI_ENTER_WRITE("ui_node_stretch");
    if (!(std::isfinite(add_width) && std::isfinite(add_height) && std::fabs(add_width) < 1e5f && std::fabs(add_height) < 1e5f))
        return refuse(KY_E_INVALID_ARG, "an amount is not a finite number below 100000");
    KY_UI_NODE(at, node);
    const uintptr_t vtable = verified_symbol("plasma::SmoothMeshShape::vftable");
    if (!vtable) return refuse(KY_E_INTERNAL, "plasma::SmoothMeshShape::vftable did not resolve");
    std::vector<uintptr_t> tree;
    ui_subtree(at.node, tree);
    std::set<uintptr_t> meshes;
    for (const uintptr_t n : tree) {
        const uintptr_t shape = shape_of(n, kShapeMesh);
        uintptr_t own = 0;
        if (shape && rd(shape, own) && own == vtable) meshes.insert(shape);
    }
    if (meshes.empty()) return refuse(KY_E_NOT_FOUND, "no mesh at or under the node");
    for (const uintptr_t m : meshes) {
        if (add_width != 0.0f) lengthen(m, 0, add_width);
        if (add_height != 0.0f) lengthen(m, 1, add_height);
    }
    return KY_OK;
}

KyubuResult KYUBU_CALL k_style_get(KyubuModHandle self, uintptr_t node, KyubuUiTextStyle* out) {
    KY_UI_ENTER("ui_text_style_get");
    if (!out || out->size < sizeof *out) return refuse(KY_E_INVALID_ARG, "out is NULL or out->size is below the struct's");
    KY_UI_NODE(at, node);
    const uintptr_t shape = shape_of(at.node, kShapeText);
    if (!shape) return refuse(KY_E_NOT_FOUND, "the node's shape is not a text");
    float pixels = 0, stroke = 0;
    int32_t flags = 0;
    if (!rd(shape + offsetof(plasma_TextShape, pixel_size), pixels) || !rd(shape + offsetof(plasma_TextShape, stroke), stroke) ||
        !rd(shape + offsetof(plasma_TextShape, flags), flags))
        return refuse(KY_E_ACCESS, "the text cannot be read");
    out->fields = KY_UI_TEXT_PIXEL_SIZE | KY_UI_TEXT_OUTLINE | KY_UI_TEXT_CENTRE;
    out->pixel_size = pixels;
    out->outline = stroke;
    out->centre = (flags & kTextCentreFlag) ? 1 : 0;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_style_set(KyubuModHandle self, uintptr_t node, const KyubuUiTextStyle* in) {
    KY_UI_ENTER_WRITE("ui_text_style_set");
    if (!in || in->size < sizeof *in) return refuse(KY_E_INVALID_ARG, "in is NULL or in->size is below the struct's");
    const uint32_t f = in->fields;
    constexpr uint32_t kAll = KY_UI_TEXT_PIXEL_SIZE | KY_UI_TEXT_OUTLINE | KY_UI_TEXT_CENTRE;
    if (!f || (f & ~kAll)) return refuse(KY_E_INVALID_ARG, fmt("fields is 0x%x: none, or unknown bits", f));
    if ((f & KY_UI_TEXT_PIXEL_SIZE) && !(in->pixel_size > 0 && in->pixel_size <= 512)) return refuse(KY_E_INVALID_ARG, "pixel_size is outside above 0 to 512");
    if ((f & KY_UI_TEXT_OUTLINE) && !(in->outline >= 0 && in->outline <= 64)) return refuse(KY_E_INVALID_ARG, "outline is outside 0 to 64");
    KY_UI_NODE(at, node);
    const uintptr_t shape = shape_of(at.node, kShapeText);
    if (!shape) return refuse(KY_E_NOT_FOUND, "the node's shape is not a text");
    bool ok = true;
    if (f & KY_UI_TEXT_PIXEL_SIZE) ok = wr(shape + offsetof(plasma_TextShape, pixel_size), in->pixel_size) && ok;
    if (f & KY_UI_TEXT_OUTLINE) ok = wr(shape + offsetof(plasma_TextShape, stroke), in->outline) && ok;
    if (f & KY_UI_TEXT_CENTRE) {
        int32_t flags = 0;
        ok = rd(shape + offsetof(plasma_TextShape, flags), flags) && ok;
        flags = in->centre ? (flags | kTextCentreFlag) : (flags & ~kTextCentreFlag);
        ok = ok && wr(shape + offsetof(plasma_TextShape, flags), flags);
    }
    if (!ok) return refuse(KY_E_ACCESS, "the text cannot be written");
    changed(shape);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_cursor(KyubuModHandle self, uintptr_t node, float* x, float* y) {
    KY_UI_ENTER("ui_node_cursor");
    if (!x || !y) return refuse(KY_E_INVALID_ARG, "x or y is NULL");
    KY_UI_NODE(at, node);
    const uintptr_t w = widget_of(at.node);
    if (!w) return refuse(KY_E_INVALID_ARG, "the node has no widget");
    const auto cursor = (cw_plasma_Widget_getCursor_fn)verified_symbol(CW_SYM_plasma_Widget_getCursor);
    if (!cursor) return refuse(KY_E_INTERNAL, "plasma::Widget::getCursor did not resolve");
    float xy[2] = {0, 0};
    cursor(reinterpret_cast<void*>(w), nullptr, xy);
    *x = xy[0];
    *y = xy[1];
    return KY_OK;
}

}  // namespace

KyubuResult ui_enter_write(KyubuModHandle self, Prim prim, const char* fn, Mod** mod, KyubuSide* side) {
    const KyubuResult r = ui_enter(self, prim, fn, mod, side);
    if (r != KY_OK) return r;
    if (ui_drawing()) return note_refusal(*mod, *side, fn, KY_E_UNSAFE, std::string(fn) + " cannot change the interface while it draws");
    return KY_OK;
}

std_wstring ui_borrow(const std::wstring& s) {
    std_wstring w = {};
    w.size = static_cast<uint32_t>(s.size());
    if (s.size() <= 7) {
        memcpy(w.bx.buf, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        w.capacity = 7;
    } else {
        w.bx.ptr = const_cast<wchar_t*>(s.c_str());
        w.capacity = w.size;
    }
    return w;
}

bool ui_set_shown(uintptr_t node, bool shown) {
    const uintptr_t display = field_of(node, offsetof(plasma_Node, display));
    int32_t key = -1;
    uintptr_t values = 0;
    if (!display || !rd(display + offsetof(plasma_Display, key), key) || key < 0 || key >= kKeyMax ||
        !rd(display + offsetof(plasma_Display, visible_values), values) || !values)
        return false;
    return wr(values + static_cast<size_t>(key) * sizeof(int32_t), static_cast<int32_t>(shown ? 1 : 0));
}

void ui_note_copy(const std::string& mod_id, uintptr_t node) { g_copies[mod_id].push_back(node); }

void ui_drop_mod(const std::string& mod_id) {
    ui_widgets_drop_mod(mod_id);
    ui_title_drop_mod(mod_id);
    const auto it = g_copies.find(mod_id);
    if (it == g_copies.end()) return;
    for (const uintptr_t node : it->second) {
        UiNodeAt at;
        if (ui_locate(node, &at) == KY_OK) ui_set_shown(node, false);
    }
    g_copies.erase(it);
}

void fill_ui_write(KyubuApi& a) {
    a.ui_node_clone = k_clone;
    a.ui_node_set_parent = k_set_parent;
    a.ui_node_set_visible = k_set_visible;
    a.ui_node_set_text = k_set_text;
    a.ui_node_transform_get = k_transform_get;
    a.ui_node_transform_set = k_transform_set;
    a.ui_node_stretch = k_stretch;
    a.ui_text_style_get = k_style_get;
    a.ui_text_style_set = k_style_set;
    a.ui_node_cursor = k_cursor;
}

}  // namespace kyubu::game
