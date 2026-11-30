// Clicks, a mod's own widgets and the game's font (docs/game-api.md, ui_node_on_click, ui_widget_create, ui_text_draw;
// mapping/atlas/primitives.md, Interface widgets).
//
// A click is a plasma::Widget::Connection of the loader's in the widget's event map, as the game connects its own buttons: the
// widget calls it, and operator deletes it with itself. A mod's widget is a plain plasma::Widget made by the game's
// constructor on a new node, with a copy of its vtable whose deleting destructor and draw are the loader's. Both only ever call
// into the loader, which looks the mod's function up: after ui_remove, a reload or a fault there is nothing to call.
#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "gametypes.h"
#include "guard.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"
#include "ui_scene.h"
#include "ui_math.h"

namespace kyubu::game {

namespace {

constexpr int kEventReleased = 3;            // plasma::Widget.connections: the pointer's release on the widget
constexpr size_t kConnectionBytes = 0x18;    // what the game allocates for its own
constexpr int kWidgetSlots = 43;             // plasma::Widget's primary vtable
constexpr int kSlotDelete = 0, kSlotDraw = 1;
constexpr uint32_t kTextMax = 255;
constexpr const wchar_t* kFont = L"resource1.dat";   // the font of the game's menus

struct Click {
    Mod* mod;
    KyubuUiClickFn fn;
    void* user;
    uintptr_t node;
};
struct Widget {
    KyubuId id;
    Mod* mod;
    KyubuUiDrawFn fn;
    void* user;
    uintptr_t node;
};

std::mutex g_mu;
std::map<KyubuId, Click> g_clicks;
std::map<uintptr_t, Widget> g_widgets;   // by the widget's address
KyubuId g_last_id = 0;
thread_local int t_drawing = 0;

bool alive(const Mod* m) { return m && m->state != ModState::Faulted; }

template <typename T>
bool rd(uintptr_t a, T& v) {
    return a && safe_read(a, &v, sizeof v);
}

// Runs a mod's function; a fault disables the mod.
template <typename F>
void call_mod(Mod* mod, F&& f) {
    const std::string id = mod->id;
    const DWORD code = guarded(id.c_str(), [&] { f(); });
    if (code) ModManager::get().mark_faulted(mod, std::string("fault in an interface callback: ") + exception_name(code), KY_SIDE_CLIENT);
}

// ---- clicks ------------------------------------------------------------------------------------------------------------
struct Connection {
    void* const* vtable;
    uint8_t enabled_only;
    uint8_t pad[3];
    uint32_t id;   // the loader's: the game reads only the two words before it
};

void __fastcall click_invoke(Connection* self, void*) {
    Click c;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        const auto it = g_clicks.find(self->id);
        if (it == g_clicks.end()) return;
        c = it->second;
    }
    if (!alive(c.mod)) return;
    call_mod(c.mod, [&] { c.fn(c.node, c.user); });
}

void* const g_click_vtable[1] = {reinterpret_cast<void*>(&click_invoke)};

// ---- widgets -----------------------------------------------------------------------------------------------------------
using DeleteFn = void*(__fastcall*)(void* self, void* edx, uint32_t flags);

void* g_vtable[1 + kWidgetSlots] = {};   // [0] the word before the vtable (its type information), then the slots
DeleteFn g_game_delete = nullptr;

void* __fastcall widget_delete(void* self, void* edx, uint32_t flags) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_widgets.erase(reinterpret_cast<uintptr_t>(self));
    }
    return g_game_delete(self, edx, flags);   // the game's own: ~Widget and operator delete
}

void __fastcall widget_draw(void* self, void*) {
    Widget w;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        const auto it = g_widgets.find(reinterpret_cast<uintptr_t>(self));
        if (it == g_widgets.end()) return;
        w = it->second;
    }
    if (!alive(w.mod)) return;
    const uintptr_t engine = ui_engine();
    float m[16] = {};
    uintptr_t device = 0;
    int32_t width = 0, height = 0;
    if (!engine || !safe_read(engine + offsetof(plasma_D3D9Engine, world_view), m, sizeof m) ||
        !rd(engine + offsetof(plasma_D3D9Engine, device), device) || !rd(engine + offsetof(plasma_D3D9Engine, width), width) ||
        !rd(engine + offsetof(plasma_D3D9Engine, height), height))
        return;
    KyubuUiDraw d = {};
    d.size = sizeof d;
    d.node = w.node;
    d.device = reinterpret_cast<void*>(device);
    d.screen_width = width > 0 ? static_cast<uint32_t>(width) : 0;
    d.screen_height = height > 0 ? static_cast<uint32_t>(height) : 0;
    const float t[6] = {m[0], m[1], m[4], m[5], m[12], m[13]};
    memcpy(d.transform, t, sizeof t);
    ++t_drawing;
    call_mod(w.mod, [&] { w.fn(&d, w.user); });
    --t_drawing;
}

#define KY_UI_ENTER(name, enter)                                                              \
    Mod* mod = nullptr;                                                                       \
    KyubuSide side = KY_SIDE_NONE;                                                            \
    KyubuResult result = enter(self, Prim::ui_widgets, name, &mod, &side);                    \
    if (result != KY_OK) return result;                                                       \
    auto refuse = [&](KyubuResult r, const std::string& why) { return note_refusal(mod, side, name, r, why); }

KyubuResult KYUBU_CALL k_on_click(KyubuModHandle self, uintptr_t node, KyubuUiClickFn fn, void* user, KyubuId* out) {
    KY_UI_ENTER("ui_node_on_click", ui_enter_write);
    if (!fn || !out) return refuse(KY_E_INVALID_ARG, "fn or out is NULL");
    if (!node) return refuse(KY_E_INVALID_ARG, "node is 0");
    UiNodeAt at;
    if ((result = ui_locate(node, &at)) != KY_OK) return refuse(result, "the interface does not hold that node");
    uintptr_t widget = 0;
    if (!rd(at.node + offsetof(plasma_Node, widget), widget) || !widget)
        return refuse(KY_E_INVALID_ARG, "the node has no widget, so it takes no click");
    const auto index = (cw_IntMap_operator_fn)verified_symbol("IntMap::operator[]");
    if (!index) return refuse(KY_E_INTERNAL, "IntMap::operator[] did not resolve");
    Connection* made = static_cast<Connection*>(game_new(kConnectionBytes));
    if (!made) return refuse(KY_E_INTERNAL, "the game's allocator gave no memory");
    memset(made, 0, kConnectionBytes);
    made->vtable = g_click_vtable;
    made->enabled_only = 1;

    const int key = kEventReleased;
    Connection** slot = static_cast<Connection**>(
        index(reinterpret_cast<void*>(widget + offsetof(plasma_Widget, connections)), nullptr, &key));
    if (!slot) {
        game_delete(made);
        return refuse(KY_E_INTERNAL, "the widget's event map gave no slot");
    }
    std::lock_guard<std::mutex> lock(g_mu);
    if (*slot) {
        const bool ours = (*slot)->vtable == g_click_vtable;
        if (!ours || g_clicks.count((*slot)->id)) {
            game_delete(made);
            return refuse(KY_E_CONFLICT, "the widget already answers clicks");
        }
        game_delete(made);
        made = *slot;   // a connection of an ended handler: used again
    } else {
        *slot = made;
    }
    made->id = ui_next_id();
    g_clicks[made->id] = Click{mod, fn, user, at.node};
    *out = made->id;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_widget_create(KyubuModHandle self, uintptr_t parent, KyubuUiDrawFn fn, void* user, uintptr_t* node_out,
                                       KyubuId* out) {
    KY_UI_ENTER("ui_widget_create", ui_enter_write);
    if (!fn || !node_out || !out) return refuse(KY_E_INVALID_ARG, "fn, node or out is NULL");
    UiNodeAt under;
    if ((result = ui_locate(parent, &under)) != KY_OK) return refuse(result, "the interface does not hold the parent");
    const auto create = (cw_plasma_create_node_fn)verified_symbol("plasma::create_node");
    const auto ctor = (cw_plasma_Widget_ctor_fn)verified_symbol("plasma::Widget::Widget");
    const auto set_parent = (cw_plasma_Node_setParent_fn)verified_symbol(CW_SYM_plasma_Node_setParent);
    const uintptr_t engine = ui_engine();
    if (!create || !ctor || !set_parent || !engine) return refuse(KY_E_INTERNAL, "a function the widget needs did not resolve");

    const std::wstring name = widen(mod->id + ":widget");
    const std_wstring bname = ui_borrow(name);
    const std::wstring nothing;
    const std_wstring empty = ui_borrow(nothing);
    void* node = create(reinterpret_cast<void*>(engine), nullptr, nullptr, nullptr, nullptr, nullptr, &bname);
    if (!node) return refuse(KY_E_INTERNAL, "the game made no node");
    void* memory = game_new(sizeof(plasma_Widget));
    if (!memory) return refuse(KY_E_INTERNAL, "the game's allocator gave no memory");
    memset(memory, 0, sizeof(plasma_Widget));
    ctor(memory, nullptr, reinterpret_cast<void*>(engine), node, &empty);   // sets the node's widget too

    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_game_delete) {
        void** vtable = *static_cast<void***>(memory);
        if (!safe_read(reinterpret_cast<uintptr_t>(vtable - 1), g_vtable, sizeof g_vtable))
            return refuse(KY_E_INTERNAL, "the widget's vtable cannot be read");
        g_game_delete = reinterpret_cast<DeleteFn>(g_vtable[1 + kSlotDelete]);
        g_vtable[1 + kSlotDelete] = reinterpret_cast<void*>(&widget_delete);
        g_vtable[1 + kSlotDraw] = reinterpret_cast<void*>(&widget_draw);
    }
    *static_cast<void***>(memory) = &g_vtable[1];
    const KyubuId id = ui_next_id();
    g_widgets[reinterpret_cast<uintptr_t>(memory)] = Widget{id, mod, fn, user, reinterpret_cast<uintptr_t>(node)};
    set_parent(node, nullptr, reinterpret_cast<void*>(under.node));
    *node_out = reinterpret_cast<uintptr_t>(node);
    *out = id;
    return KY_OK;
}

// The engine's font object for the menus' font, loaded on the first call; 0 before there is an engine.
void* font_engine() {
    const uintptr_t engine = ui_engine();
    uintptr_t fonts = 0;
    return engine && rd(engine + offsetof(plasma_D3D9Engine, fonts), fonts) ? reinterpret_cast<void*>(fonts) : nullptr;
}

KyubuResult KYUBU_CALL k_text_draw(KyubuModHandle self, const KyubuUiText* t) {
    KY_UI_ENTER("ui_text_draw", ui_enter);
    if (!t_drawing) return refuse(KY_E_PHASE, "not inside a widget's draw");
    if (!t || t->size < sizeof *t) return refuse(KY_E_INVALID_ARG, "text is NULL or text->size is below the struct's");
    if (!t->text || strnlen(t->text, kTextMax + 1) > kTextMax) return refuse(KY_E_INVALID_ARG, fmt("text->text must be up to %u bytes", kTextMax));
    if (t->flags & ~(KY_UI_CENTRE_X | KY_UI_CENTRE_Y)) return refuse(KY_E_INVALID_ARG, fmt("flags is 0x%x: unknown bits", t->flags));
    if (!(std::isfinite(t->x) && std::isfinite(t->y) && std::fabs(t->x) < 1e7f && std::fabs(t->y) < 1e7f))
        return refuse(KY_E_INVALID_ARG, "x or y is not a finite number");
    if (!(t->text_size > 0 && t->text_size <= 512)) return refuse(KY_E_INVALID_ARG, "text_size is outside above 0 to 512");
    if (!(t->outline >= 0 && t->outline <= 64)) return refuse(KY_E_INVALID_ARG, "outline is outside 0 to 64");
    if (!*t->text) return KY_OK;

    const uintptr_t engine = ui_engine();
    void* fonts = font_engine();
    const auto render = (cw_plasma_FontEngine_renderText_fn)verified_symbol(CW_SYM_plasma_FontEngine_renderText);
    float m[16] = {};
    if (!fonts || !render || !safe_read(engine + offsetof(plasma_D3D9Engine, world_view), m, sizeof m)) return KY_E_PHASE;
    const uimath::Affine to_window{m[0], m[1], m[4], m[5], m[12], m[13]};
    float x = 0, y = 0;
    if (!uimath::to_local(to_window, t->x, t->y, x, y)) return KY_OK;   // the node is flattened: nothing to see
    const float scale = uimath::scale_of(to_window);

    const std::wstring font_name = kFont, line = widen(t->text);
    const std_wstring font = ui_borrow(font_name), text = ui_borrow(line);
    const float fill[4] = {((t->rgba >> 24) & 255) / 255.0f, ((t->rgba >> 16) & 255) / 255.0f, ((t->rgba >> 8) & 255) / 255.0f,
                           (t->rgba & 255) / 255.0f};
    const float black[4] = {0, 0, 0, fill[3]}, none[4] = {0, 0, 0, 0};
    const int32_t flags = ((t->flags & KY_UI_CENTRE_X) ? 1 : 0) | ((t->flags & KY_UI_CENTRE_Y) ? 4 : 0);
    // as the game's widgets: an outline pass, then the fill
    if (t->outline > 0)
        render(fonts, nullptr, &font, &text, 0.0f, 0.0f, x, y, t->text_size / scale, t->outline / scale, fill, black, none, flags, 0.0f, true);
    render(fonts, nullptr, &font, &text, 0.0f, 0.0f, x, y, t->text_size / scale, 0.0f, fill, none, none, flags, 0.0f, true);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_text_width(KyubuModHandle self, const char* utf8, float text_size, float* width) {
    KY_UI_ENTER("ui_text_width", ui_enter);
    if (!utf8 || strnlen(utf8, kTextMax + 1) > kTextMax) return refuse(KY_E_INVALID_ARG, fmt("utf8 must be up to %u bytes", kTextMax));
    if (!width) return refuse(KY_E_INVALID_ARG, "width is NULL");
    if (!(text_size > 0 && text_size <= 512)) return refuse(KY_E_INVALID_ARG, "text_size is outside above 0 to 512");
    if (!*utf8) {
        *width = 0;
        return KY_OK;
    }
    void* fonts = font_engine();
    const auto get_font = (cw_plasma_FontEngine_getFont_fn)verified_symbol(CW_SYM_plasma_FontEngine_getFont);
    const auto measure = (cw_plasma_ScalableFont_measureText_fn)verified_symbol(CW_SYM_plasma_ScalableFont_measureText);
    if (!fonts || !get_font || !measure) return KY_E_PHASE;
    const std::wstring font_name = kFont, line = widen(utf8);
    const std_wstring font_key = ui_borrow(font_name), text = ui_borrow(line);
    void* font = get_font(fonts, nullptr, &font_key);
    float base = 0, lo[2] = {0, 0}, hi[2] = {0, 0};
    if (!font || !rd(reinterpret_cast<uintptr_t>(font) + offsetof(plasma_ScalableFont, base_size), base) || !(base > 0)) return KY_E_PHASE;
    measure(font, nullptr, &text, lo, hi, 0, -1, true);
    *width = hi[0] * text_size / base;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_remove(KyubuModHandle self, KyubuId id) {
    Mod* mod = nullptr;
    KyubuSide side = KY_SIDE_NONE;
    // ends registrations of the title primitive too, so only the read primitive is asked for
    const KyubuResult result = ui_enter_write(self, Prim::ui, "ui_remove", &mod, &side);
    if (result != KY_OK) return result;
    if (ui_widgets_remove(mod, id) || ui_title_remove(mod, id)) return KY_OK;
    return note_refusal(mod, side, "ui_remove", KY_E_NOT_FOUND, fmt("no click, widget or title row %u of this mod", id));
}

void hide(uintptr_t node) {
    UiNodeAt at;
    if (node && ui_locate(node, &at) == KY_OK) ui_set_shown(node, false);
}

}  // namespace

bool ui_drawing() { return t_drawing > 0; }

KyubuId ui_next_id() {
    if (++g_last_id == 0) ++g_last_id;
    return g_last_id;
}

bool ui_widgets_remove(Mod* mod, KyubuId id) {
    uintptr_t node = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        const auto click = g_clicks.find(id);
        if (click != g_clicks.end() && click->second.mod == mod) {
            g_clicks.erase(click);
            return true;
        }
        for (auto it = g_widgets.begin(); it != g_widgets.end(); ++it)
            if (it->second.id == id && it->second.mod == mod) {
                node = it->second.node;
                g_widgets.erase(it);   // its draw finds nothing from here on
                break;
            }
    }
    if (!node) return false;
    hide(node);
    return true;
}

void ui_widgets_drop_mod(const std::string& mod_id) {
    std::vector<uintptr_t> nodes;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        for (auto it = g_clicks.begin(); it != g_clicks.end();)
            it = it->second.mod->id == mod_id ? g_clicks.erase(it) : std::next(it);
        for (auto it = g_widgets.begin(); it != g_widgets.end();) {
            if (it->second.mod->id != mod_id) {
                ++it;
                continue;
            }
            nodes.push_back(it->second.node);
            it = g_widgets.erase(it);
        }
    }
    for (const uintptr_t n : nodes) hide(n);
}

void fill_ui_widgets(KyubuApi& a) {
    a.ui_node_on_click = k_on_click;
    a.ui_widget_create = k_widget_create;
    a.ui_text_draw = k_text_draw;
    a.ui_text_width = k_text_width;
    a.ui_remove = k_remove;
}

}  // namespace kyubu::game
