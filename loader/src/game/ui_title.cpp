// The title menu's added rows and the ui events (docs/game-api.md, title_item_add; docs/events.md, Interface;
// mapping/atlas/primitives.md, Title menu).
//
// cube::StartMenuWidget draws its three rows itself and says in its hover word which one the cursor is over; a click acts on 0,
// 1 and 2. With rows added, the third literal is blanked, so the game draws no Exit; after its rows (drawEndSite, the font still
// in EDI) the loader draws the added rows from the third row's place down, then Exit, and sets the hover word, which the game
// ignores for any row of the loader's. The loader answers those clicks, Exit by setting the controller's quit_requested as the
// game's own row does. A window too short for the rows moves Exit to its bottom-left corner.
#include <windows.h>

#include <cstddef>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "events.h"
#include "game.h"
#include "gametypes.h"
#include "guard.h"
#include "hooks.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"
#include "ui_scene.h"
#include "ui_math.h"

namespace kyubu::game {

namespace {

constexpr float kRowSize = 18.0f, kRowOutline = 4.0f;       // as cube::StartMenuWidget::draw writes its rows
constexpr float kHoverColour[4] = {0.2f, 1.0f, 1.0f, 1.0f};
constexpr DWORD kShownMs = 500;                             // a draw this long ago still counts as the menu showing
constexpr uint32_t kLabelMax = 63;
constexpr int kLabels = 3;
constexpr const char* kLabelSymbols[kLabels] = {"cube::title_label_start_game", "cube::title_label_options", "cube::title_label_exit"};

struct Row {
    KyubuId id;
    Mod* mod;
    std::wstring label;
    void (KYUBU_CALL* on_click)(void*);
    void* user;
};

// all of it on the main thread: the game draws the menu and reads its window messages there
std::vector<Row> g_rows;
std::set<std::string> g_hiders;          // mod ids that hide the rows
wchar_t g_label_first[kLabels] = {};     // the literals' own first characters, while blanked
KyubuId g_hook = 0;
DWORD g_drawn_at = 0;
uintptr_t g_widget = 0;

bool alive(const Mod* m) { return m && m->state != ModState::Faulted; }

template <typename T>
bool rd(uintptr_t a, T& v) {
    return a && safe_read(a, &v, sizeof v);
}

std::vector<Row> live_rows() {
    std::vector<Row> out;
    for (const Row& r : g_rows)
        if (alive(r.mod)) out.push_back(r);
    return out;
}

bool hidden() {
    for (const std::string& id : g_hiders) {
        const Mod* m = ModManager::get().find(id);
        if (alive(m)) return true;
    }
    return false;
}

// A literal whose first character is 0 draws as nothing.
void blank_label(int i, bool blank) {
    const uintptr_t at = verified_symbol(kLabelSymbols[i]);
    wchar_t now = 0;
    if (!rd(at, now)) return;
    if (blank && now) {
        const wchar_t zero = 0;
        if (safe_write(at, &zero, sizeof zero)) g_label_first[i] = now;
    } else if (!blank && !now && g_label_first[i]) {
        safe_write(at, &g_label_first[i], sizeof g_label_first[i]);
    }
}

void draw_row(void* font, const std::wstring& label, float x, float y, int flags, bool hovered) {
    const auto draw = (cw_plasma_ScalableFont_drawText_fn)verified_symbol(CW_SYM_plasma_ScalableFont_drawText);
    if (!draw) return;
    const std_wstring text = ui_borrow(label);
    const float black[4] = {0, 0, 0, 1}, white[4] = {1, 1, 1, 1}, none[4] = {0, 0, 0, 0};
    const float* fill = hovered ? kHoverColour : white;
    draw(font, nullptr, &text, x, y, kRowSize, kRowOutline, 0.0f, 0.0f, 0.0f, black, black, none, flags, true);
    draw(font, nullptr, &text, x, y, kRowSize, 0.0f, 0.0f, 0.0f, 0.0f, fill, none, none, flags, true);
}

// drawEndSite: after the game's rows, with the widget in ESI and the font in EDI.
void on_title_draw(KyubuCpuContext* ctx) {
    const uintptr_t widget = ctx->esi;
    void* font = reinterpret_cast<void*>(ctx->edi);
    const std::vector<Row> rows = live_rows();
    const bool hide = hidden();
    blank_label(0, hide);
    blank_label(1, hide);
    blank_label(2, hide || !rows.empty());
    if (!widget || !font) return;
    const int32_t none = uimath::kHoverNone;
    if (hide) {
        safe_write(widget + offsetof(cube_StartMenuWidget, hover), &none, sizeof none);
        g_drawn_at = 0;
        return;
    }
    if (rows.empty()) return;

    const auto size = (cw_plasma_Widget_getSize_fn)verified_symbol(CW_SYM_plasma_Widget_getSize);
    const auto cursor = (cw_plasma_Widget_getCursor_fn)verified_symbol(CW_SYM_plasma_Widget_getCursor);
    const uintptr_t engine = ui_engine();
    int32_t window_w = 0, window_h = 0, game_hover = uimath::kHoverNone;
    if (!size || !cursor || !engine || !rd(engine + offsetof(plasma_D3D9Engine, width), window_w) ||
        !rd(engine + offsetof(plasma_D3D9Engine, height), window_h) ||
        !rd(widget + offsetof(cube_StartMenuWidget, hover), game_hover))
        return;
    float wh[2] = {0, 0}, xy[2] = {-1.0f, -1.0f};
    size(reinterpret_cast<void*>(widget), nullptr, wh);
    cursor(reinterpret_cast<void*>(widget), nullptr, xy);
    const int n = static_cast<int>(rows.size());
    const uimath::ExitRow exit = uimath::exit_row(window_w, window_h, wh[0], n);
    const int32_t hover = uimath::title_hover(game_hover, xy[0], xy[1], wh[0], n, exit);
    safe_write(widget + offsetof(cube_StartMenuWidget, hover), &hover, sizeof hover);

    for (int i = 0; i < n; ++i)
        draw_row(font, rows[i].label, wh[0] * 0.5f, uimath::item_y(i), 1, hover == uimath::kHoverItem + i);
    draw_row(font, L"Exit", exit.x, exit.y, exit.flags, hover == uimath::kHoverExit);
    g_widget = widget;
    g_drawn_at = GetTickCount();
}

bool install(std::string* why) {
    if (g_hook) return true;
    const uintptr_t site = verified_symbol("cube::StartMenuWidget::drawEndSite", why);
    return site && Hooks::get().hook_mid("kyubu", site, KY_SIDE_CLIENT, on_title_draw, &g_hook, why) == KY_OK;
}

#define KY_UI_ENTER(name)                                                                     \
    Mod* mod = nullptr;                                                                       \
    KyubuSide side = KY_SIDE_NONE;                                                            \
    const KyubuResult result = ui_enter_write(self, Prim::ui_title, name, &mod, &side);       \
    if (result != KY_OK) return result;                                                       \
    auto refuse = [&](KyubuResult r, const std::string& why) { return note_refusal(mod, side, name, r, why); }

KyubuResult KYUBU_CALL k_item_add(KyubuModHandle self, const KyubuTitleItem* item, KyubuId* out) {
    KY_UI_ENTER("title_item_add");
    if (!item || item->size < sizeof *item || !out) return refuse(KY_E_INVALID_ARG, "item or out is NULL, or item->size is below the struct's");
    if (!item->on_click) return refuse(KY_E_INVALID_ARG, "on_click is NULL");
    if (!item->label || !*item->label || strnlen(item->label, kLabelMax + 1) > kLabelMax)
        return refuse(KY_E_INVALID_ARG, fmt("label must be 1 to %u bytes", kLabelMax));
    if (live_rows().size() >= KY_TITLE_ITEMS_MAX) return refuse(KY_E_TOO_LARGE, fmt("the menu holds %u added rows already", KY_TITLE_ITEMS_MAX));
    std::string why;
    if (!install(&why)) return refuse(KY_E_UNAVAILABLE, "the title menu's draw is not hooked: " + why);
    Row row{ui_next_id(), mod, widen(item->label), item->on_click, item->user};
    g_rows.push_back(row);
    *out = row.id;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_items_hide(KyubuModHandle self, int hide) {
    KY_UI_ENTER("title_items_hide");
    std::string why;
    if (hide && !install(&why)) return refuse(KY_E_UNAVAILABLE, "the title menu's draw is not hooked: " + why);
    if (hide)
        g_hiders.insert(mod->id);
    else
        g_hiders.erase(mod->id);
    return KY_OK;
}

// ---- the events --------------------------------------------------------------------------------------------------------
// startMenuShownSite: GameController::update has just set what the title screen shows.
void on_title_shown(KyubuCpuContext*) {
    if (!Events::get().has_subscribers("ui.title_update", KY_SIDE_CLIENT)) return;
    const uintptr_t controller = ui_controller();
    uintptr_t scene = 0, display = 0, values = 0;
    int32_t key = -1, shown = 0;
    if (!rd(controller + offsetof(cube_GameController, start_scene), scene) || !rd(scene + offsetof(plasma_Node, display), display) ||
        !rd(display + offsetof(plasma_Display, key), key) || key < 0 || key >= 4096 ||
        !rd(display + offsetof(plasma_Display, visible_values), values) || !rd(values + key * sizeof(int32_t), shown))
        return;
    KyubuTitleUpdateData d{shown != 0};
    Events::get().emit("ui.title_update", KY_SIDE_CLIENT, &d, sizeof d);
}

// updateWorldListEndSite: the cards are built; EDI is the controller.
void on_world_list(KyubuCpuContext* ctx) {
    if (!Events::get().has_subscribers("ui.world_list_built", KY_SIDE_CLIENT)) return;
    const uintptr_t draw = verified_symbol(CW_SYM_cube_WorldPreviewWidget_draw);
    VcPtrVector rows{};
    if (!draw || !safe_read(ctx->edi + offsetof(cube_GameController, world_rows), &rows, sizeof rows) || !rows.begin ||
        rows.end < rows.begin || rows.size() > 4096)
        return;
    std::vector<std::string> names;
    std::vector<KyubuWorldCard> cards;
    std::vector<bool> named;
    for (uint32_t i = 0; i < rows.size(); ++i) {
        uintptr_t card = 0;
        if (!rd(reinterpret_cast<uintptr_t>(rows.begin + i), card) || !card) continue;
        // the card's preview is the child whose widget draws as cube::WorldPreviewWidget
        std::vector<uintptr_t> children;
        if (!ui_children(card, children)) continue;
        uintptr_t info = 0;
        bool preview = false;
        for (const uintptr_t c : children) {
            uintptr_t widget = 0, vtable = 0, slot = 0;
            if (rd(c + offsetof(plasma_Node, widget), widget) && rd(widget, vtable) && rd(vtable + sizeof(void*), slot) && slot == draw) {
                preview = rd(widget + offsetof(cube_WorldPreviewWidget, world_info), info);
                break;
            }
        }
        if (!preview) continue;
        std::string name;
        VcString s{};
        if (info && rd(info + offsetof(cube_WorldInfo, name), s) && s.size <= 260) {
            name.assign(s.size, '\0');
            if (s.size && !safe_read(s.cap >= 16 ? reinterpret_cast<uintptr_t>(s.ptr) : info + offsetof(cube_WorldInfo, name), name.data(), s.size))
                name.clear();
        }
        names.push_back(name);
        named.push_back(info != 0);
        cards.push_back(KyubuWorldCard{card, nullptr});
    }
    for (size_t i = 0; i < cards.size(); ++i)
        if (named[i]) cards[i].world = names[i].c_str();
    KyubuWorldListData d{static_cast<uint32_t>(cards.size()), cards.empty() ? nullptr : cards.data()};
    ui_set_building(ctx->edi);   // the first list is built by the controller's constructor
    Events::get().emit("ui.world_list_built", KY_SIDE_CLIENT, &d, sizeof d);
    ui_set_building(0);
}

void install_event(const char* event, const char* symbol, MidCallback fn) {
    std::string why, err;
    const uintptr_t site = verified_symbol(symbol, &why);
    KyubuId id = 0;
    if (site && Hooks::get().hook_mid("kyubu", site, KY_SIDE_CLIENT, fn, &id, &err) == KY_OK) return;
    Events::get().set_unavailable(event, site ? "its site is not hooked: " + err : why);
}

}  // namespace

bool ui_title_remove(Mod* mod, KyubuId id) {
    for (auto it = g_rows.begin(); it != g_rows.end(); ++it)
        if (it->id == id && it->mod == mod) {
            g_rows.erase(it);   // the next draw gives Exit back when no row is left
            return true;
        }
    return false;
}

void ui_title_drop_mod(const std::string& mod_id) {
    for (auto it = g_rows.begin(); it != g_rows.end();)
        it = it->mod->id == mod_id ? g_rows.erase(it) : std::next(it);
    g_hiders.erase(mod_id);
}

void ui_title_click() {
    if (!g_drawn_at || GetTickCount() - g_drawn_at > kShownMs || !g_widget) return;
    int32_t hover = uimath::kHoverNone;
    if (!rd(g_widget + offsetof(cube_StartMenuWidget, hover), hover)) return;
    if (hover == uimath::kHoverExit) {
        const uintptr_t controller = ui_controller();
        const uint8_t one = 1;
        if (controller) safe_write(controller + offsetof(cube_GameController, quit_requested), &one, sizeof one);
        return;
    }
    const std::vector<Row> rows = live_rows();
    const int index = hover - uimath::kHoverItem;
    if (index < 0 || index >= static_cast<int>(rows.size())) return;
    const Row row = rows[index];
    const std::string owner = row.mod->id;
    const DWORD code = guarded(owner.c_str(), [&] { row.on_click(row.user); });
    if (code) ModManager::get().mark_faulted(row.mod, std::string("fault in a title row's callback: ") + exception_name(code), KY_SIDE_CLIENT);
}

void install_ui_events() {
    install_event("ui.title_update", "cube::GameController::startMenuShownSite", on_title_shown);
    install_event("ui.world_list_built", "cube::GameController::updateWorldListEndSite", on_world_list);
}

void fill_ui_title(KyubuApi& a) {
    a.title_item_add = k_item_add;
    a.title_items_hide = k_items_hide;
}

}  // namespace kyubu::game
