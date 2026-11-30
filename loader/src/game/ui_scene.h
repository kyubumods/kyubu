// What the interface's files share: ui.cpp (the scene tree, read), ui_write.cpp (its changes), ui_widgets.cpp (clicks, a mod's own
// widgets and the game's font) and ui_title.cpp (the title menu's rows and the ui events).
#pragma once
#include "common.h"

#include <string>
#include <vector>

#include "cubeworld/types.h"
#include "game.h"

namespace kyubu {
struct Mod;
}

namespace kyubu::game {

// The checks every interface function starts with: a mod handle, a mod that is not faulted, the client side, the primitive
// and the main thread. KY_OK with the mod, or the refusal (logged once) with the reason kept for last_refusal().
KyubuResult ui_enter(KyubuModHandle self, Prim prim, const char* fn, Mod** mod, KyubuSide* side);
// ui_enter for a function that changes the tree or a node: also KY_E_UNSAFE inside a widget's draw (the game is walking the
// tree then).
KyubuResult ui_enter_write(KyubuModHandle self, Prim prim, const char* fn, Mod** mod, KyubuSide* side);

uintptr_t ui_controller();
// While the game builds its controller, before it stores the global the calls read: the controller of an event raised then
// (0 to end it).
void ui_set_building(uintptr_t controller);
// The engine that draws the UI, and the root of its tree; 0 before the controller has one.
uintptr_t ui_engine();
uintptr_t ui_root();

struct UiNodeAt {
    uintptr_t node = 0, parent = 0;
    uint32_t depth = 0;
};

// The node `address` names (0: the root), by its parent links, each checked against the parent's child list, up to the root or
// to a node the controller holds (the templates are outside the tree). KY_E_PHASE before there is a tree, KY_E_GONE otherwise.
KyubuResult ui_locate(uintptr_t address, UiNodeAt* out);
KyubuResult ui_describe(const UiNodeAt& at, KyubuUiNode* out);
// The node's children in drawing order. False when the list cannot be read.
bool ui_children(uintptr_t node, std::vector<uintptr_t>& out);
// `node` and everything under it, depth first.
void ui_subtree(uintptr_t node, std::vector<uintptr_t>& out);
bool ui_node_name(uintptr_t node, std::string& out);

// Whether the caller is inside a mod widget's draw.
bool ui_drawing();

// A text for the game to read: a std::wstring in the game's layout that borrows the characters of `s`, which must outlive it.
// The game copies what it keeps.
std_wstring ui_borrow(const std::wstring& s);

// Shows or hides a node by its display's switch. False when it has none.
bool ui_set_shown(uintptr_t node, bool shown);

void fill_ui_write(KyubuApi& a);     // ui_write.cpp
void fill_ui_widgets(KyubuApi& a);   // ui_widgets.cpp
void fill_ui_title(KyubuApi& a);     // ui_title.cpp

// ui_remove's parts: each ends a registration of its own kind with that id and the caller's mod.
bool ui_widgets_remove(Mod* mod, KyubuId id);
bool ui_title_remove(Mod* mod, KyubuId id);
KyubuId ui_next_id();

// A copy a mod made, hidden when the mod is unloaded.
void ui_note_copy(const std::string& mod_id, uintptr_t node);
// A mod's clicks, widgets, title rows and copies end with it (a Lua mod's reload).
void ui_drop_mod(const std::string& mod_id);
void ui_widgets_drop_mod(const std::string& mod_id);
void ui_title_drop_mod(const std::string& mod_id);

// The ui events' mid hooks (ui.title_update, ui.world_list_built), on the client.
void install_ui_events();
// A left button press the mods did not cancel: the title menu's added rows answer it here.
void ui_title_click();

}  // namespace kyubu::game
