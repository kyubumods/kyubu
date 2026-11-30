// Mod items: item_define and the two detours that put a mod's name and model on an item (mod_items.h; mapping/atlas/primitives.md,
// Items; probe item-text-model-0720 proved both detours, probe mod-item proves this code).
//
//   * item_name (World, out wstring, item) -> out: the game builds the name, then a defined item's text overwrites it with the game's
//     wstring_assign_cstr. Every place that shows a name goes through it (the tooltip, the received line, the bag and the ground).
//   * ModelLoader::itemModel (loader, item) -> Model*: a defined item with a model gets ModelLoader::get(slot), the slot read from the
//     "kyubu:models" registry on each call, since a world's id map can renumber a mod's slots (registry.remapped).
//   * cube::GameController::useItem (this, stack) (item_on_use): a defined item with a callback runs the callback in place of the game's
//     eat or drink action, after the game's stun test; the stack loses one item when the callback says so (probe use-item-0720 for the
//     game's own behaviour, probe mod-item-use for this).
#include "mod_items.h"

#include <cstring>

#include <windows.h>

#include "api.h"
#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "hooks.h"
#include "log.h"
#include "modmanager.h"
#include "registry.h"
#include "symbols.h"

namespace kyubu::game {

std::string item_key_problem(int type, int sub_type, int material) {
    if (type < 1 || type > (int)KY_ITEM_TYPE_MAX) return fmt("type is %d, outside 1 to %u", type, KY_ITEM_TYPE_MAX);
    if (sub_type < 0 || sub_type > 255) return fmt("sub_type is %d, outside 0 to 255", sub_type);
    if (material < kItemMaterialAny || material > 255) return fmt("material is %d, outside -1 (any) to 255", material);
    if (type == (int)kItemTypeConsumable) {
        if (sub_type < (int)kConsumableGameSubTypes)
            return fmt("the game names consumable sub_type %d itself (0 to %u)", sub_type, kConsumableGameSubTypes - 1);
        return "";
    }
    if (type == (int)kItemTypePet) return "";
    return fmt("only consumables (type 1) and pet items (type 19) can be defined, not type %d", type);
}

std::string item_name_problem(const char* name) {
    if (!name) return "name is NULL";
    const size_t n = std::strlen(name);
    if (n < 1 || n > kItemNameMax) return fmt("name is %u characters, outside 1 to %u", (unsigned)n, (unsigned)kItemNameMax);
    for (size_t i = 0; i < n; ++i)
        if ((unsigned char)name[i] < 0x20 || (unsigned char)name[i] > 0x7E) return "name has a character that is not printable ASCII";
    return "";
}

std::string item_model_problem(const char* model) {
    if (!model) return "model is NULL";
    const size_t n = std::strlen(model);
    if (n < 1 || n > kItemModelMax) return fmt("model is %u characters, outside 1 to %u", (unsigned)n, (unsigned)kItemModelMax);
    for (size_t i = 0; i < n; ++i)
        if ((unsigned char)model[i] <= 0x20 || (unsigned char)model[i] > 0x7E) return "model has a character that is not a printable, non-space ASCII character";
    return "";
}

std::wstring pet_item_text(const std::wstring& game_text, const std::string& name) {
    const size_t colon = game_text.find(L": ");
    std::wstring out = colon == std::wstring::npos ? std::wstring(L"Pet: ") : game_text.substr(0, colon + 2);
    for (char c : name) out.push_back((wchar_t)(unsigned char)c);
    return out;
}

ModItemTable& mod_items() {
    static ModItemTable table;
    return table;
}

void mod_items_drop_mod(const std::string& mod_id) { mod_items().drop_mod(mod_id); }

bool mod_item_use(void* stack, int32_t stun_time) {
    if (!stack || mod_items().empty()) return false;
    int32_t* count = static_cast<int32_t*>(stack);
    cube_ItemData* item = reinterpret_cast<cube_ItemData*>(static_cast<uint8_t*>(stack) + sizeof(int32_t));
    if (item->type != kItemTypeConsumable) return false;
    const std::optional<ModItem> def = mod_items().find(item->type, item->sub_type, item->material);
    if (!def || !def->on_use) return false;
    if (stun_time > 0) return true;
    KyubuItemUse use = {};
    use.size = sizeof use;
    use.type = item->type;
    use.sub_type = item->sub_type;
    use.material = item->material;
    use.level = item->level;
    use.count = *count;
    if (def->on_use(&use, def->user) == 0) return true;
    if (--*count <= 0) {
        *count = 0;
        item->type = 0;
        item->sub_type = 0;
    }
    return true;
}

namespace {

cw_item_name_fn g_name_next = nullptr;
cw_ModelLoader_itemModel_fn g_model_next = nullptr;
cw_cube_GameController_useItem_fn g_use_next = nullptr;
KyubuId g_use_hook = 0;
bool g_use_tried = false;
std::string g_use_why;
cw_ModelLoader_get_fn g_model_get = nullptr;
cw_wstring_assign_cstr_fn g_assign = nullptr;
KyubuId g_name_hook = 0, g_model_hook = 0;
bool g_hooks_tried = false;
bool g_test_no_hooks = false;
std::string g_hooks_why;

// The text of a game std::wstring (MSVC 2012 layout: in place while the capacity is under 8).
std::wstring game_text(const std_wstring& s) {
    if (s.size > 4096 || s.capacity < s.size) return {};
    const wchar_t* p = s.capacity > 7 ? s.bx.ptr : s.bx.buf;
    return p ? std::wstring(p, s.size) : std::wstring();
}

bool keyed(const cube_ItemData* item) { return item && (item->type == kItemTypeConsumable || item->type == kItemTypePet); }

std_wstring* __fastcall name_detour(cube_World* self, void* edx, std_wstring* out, const cube_ItemData* item) {
    std_wstring* r = g_name_next(self, edx, out, item);
    if (!out || !keyed(item) || mod_items().empty()) return r;
    const std::optional<ModItem> def = mod_items().find(item->type, item->sub_type, item->material);
    if (!def || def->name.empty()) return r;
    const std::wstring text = item->type == kItemTypePet ? pet_item_text(game_text(*out), def->name) : [&] {
        std::wstring w;
        for (char c : def->name) w.push_back((wchar_t)(unsigned char)c);
        return w;
    }();
    g_assign(out, edx, text.c_str());
    return r;
}

void* __fastcall model_detour(void* self, void* edx, const cube_ItemData* item) {
    if (keyed(item) && !mod_items().empty()) {
        const std::optional<ModItem> def = mod_items().find(item->type, item->sub_type, item->material);
        if (def && !def->model.empty()) {
            uint32_t slot = 0;
            if (Registries::get().lookup("kyubu:models", def->model, &slot) == KY_OK)
                if (void* model = g_model_get(self, edx, (int32_t)slot)) return model;
        }
    }
    return g_model_next(self, edx, item);
}

void __fastcall use_detour(cube_GameController* self, void* edx, void* stack) {
    const cube_Creature* player = self ? self->player : nullptr;
    if (player && mod_item_use(stack, player->data.stun_time)) return;
    g_use_next(self, edx, stack);
}

// Installs the useItem detour at the first item_on_use; the reason, "" when it is in.
std::string install_use_hook() {
    if (g_test_no_hooks || g_use_hook) return "";
    if (g_use_tried) return g_use_why;
    g_use_tried = true;
    std::string why;
    const uintptr_t at = verified_symbol(CW_SYM_cube_GameController_useItem, &why);
    if (!at) {
        g_use_why = "a mapping entry is missing: " + why;
        return g_use_why;
    }
    if (Hooks::get().hook_function("kyubu", at, (void*)&use_detour, kLoaderPriority, (void**)&g_use_next, &g_use_hook, &why) != KY_OK) {
        g_use_hook = 0;
        g_use_why = std::string("cannot detour ") + CW_SYM_cube_GameController_useItem + ": " + why;
        return g_use_why;
    }
    KINFO("mod items: the use detour is installed (%s)", CW_SYM_cube_GameController_useItem);
    return "";
}

// Installs the two detours at the first definition; the reason, "" when they are in.
std::string install_hooks() {
    if (g_test_no_hooks) return "";
    if (g_name_hook && g_model_hook) return "";
    if (g_hooks_tried) return g_hooks_why;
    g_hooks_tried = true;
    std::string why;
    g_assign = (cw_wstring_assign_cstr_fn)verified_symbol(CW_SYM_wstring_assign_cstr, &why);
    g_model_get = (cw_ModelLoader_get_fn)verified_symbol(CW_SYM_ModelLoader_get, &why);
    const uintptr_t name_at = verified_symbol(CW_SYM_item_name, &why);
    const uintptr_t model_at = verified_symbol(CW_SYM_ModelLoader_itemModel, &why);
    if (!g_assign || !g_model_get || !name_at || !model_at) {
        g_hooks_why = "a mapping entry is missing: " + why;
        return g_hooks_why;
    }
    Hooks& h = Hooks::get();
    if (h.hook_function("kyubu", name_at, (void*)&name_detour, kLoaderPriority, (void**)&g_name_next, &g_name_hook, &why) != KY_OK ||
        h.hook_function("kyubu", model_at, (void*)&model_detour, kLoaderPriority, (void**)&g_model_next, &g_model_hook, &why) != KY_OK) {
        if (g_name_hook) h.remove("kyubu", g_name_hook);
        g_name_hook = g_model_hook = 0;
        g_hooks_why = "cannot detour " + std::string(CW_SYM_item_name) + " and " + CW_SYM_ModelLoader_itemModel + ": " + why;
        return g_hooks_why;
    }
    KINFO("mod items: the name and model detours are installed (%s, %s)", CW_SYM_item_name, CW_SYM_ModelLoader_itemModel);
    return "";
}

KyubuResult KYUBU_CALL k_item_define(KyubuModHandle self, const KyubuItemDef* def) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    const char* fn = "item_define";
    if (!api_side_allowed(fn, side))
        return note_refusal(mod, side, fn, KY_E_SIDE, "item_define is client-only: the server never names or draws an item");
    std::string unavailable;
    if (!available(Prim::mod_items, &unavailable))
        return note_refusal(mod, side, fn, KY_E_UNAVAILABLE, "mod items are unavailable on this build: " + unavailable);
    if (!def || def->size < offsetof(KyubuItemDef, model) + sizeof(void*))
        return note_refusal(mod, side, fn, KY_E_INVALID_ARG, "def is NULL or def->size is too small");
    if (!def->name && !def->model) return note_refusal(mod, side, fn, KY_E_INVALID_ARG, "name and model are both NULL: nothing to define");
    std::string why = item_key_problem(def->type, def->sub_type, def->material);
    if (why.empty() && def->name) why = item_name_problem(def->name);
    if (why.empty() && def->model) why = item_model_problem(def->model);
    if (!why.empty()) return note_refusal(mod, side, fn, KY_E_INVALID_ARG, why);
    if (def->model && std::strncmp(def->model, (mod->id + ":").c_str(), mod->id.size() + 1) != 0)
        return note_refusal(mod, side, fn, KY_E_NAMESPACE, fmt("model '%s' is not in the namespace of mod '%s'", def->model, mod->id.c_str()));
    why = install_hooks();
    if (!why.empty()) return note_refusal(mod, side, fn, KY_E_UNAVAILABLE, why);
    ModItem item;
    item.type = def->type;
    item.sub_type = def->sub_type;
    item.material = def->material;
    item.mod = mod->id;
    if (def->name) item.name = def->name;
    if (def->model) item.model = def->model;
    const KyubuResult r = mod_items().define(item, &why);
    if (r != KY_OK) return note_refusal(mod, side, fn, r, why);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_item_on_use(KyubuModHandle self, int32_t type, int32_t sub_type, int32_t material, KyubuItemUseFn fn, void* user) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    const char* name = "item_on_use";
    if (!api_side_allowed(name, side))
        return note_refusal(mod, side, name, KY_E_SIDE, "item_on_use is client-only: the server never uses an item from a bag");
    std::string why;
    if (!available(Prim::item_use, &why))
        return note_refusal(mod, side, name, KY_E_UNAVAILABLE, "item use is unavailable on this build: " + why);
    if (type != (int)kItemTypeConsumable)
        return note_refusal(mod, side, name, KY_E_INVALID_ARG, fmt("type is %d: only a consumable (type 1) is used from the bags", type));
    if (material < kItemMaterialAny || material > 255 || sub_type < 0 || sub_type > 255)
        return note_refusal(mod, side, name, KY_E_INVALID_ARG, "sub_type or material is out of range");
    if (fn) {
        why = install_use_hook();
        if (!why.empty()) return note_refusal(mod, side, name, KY_E_UNAVAILABLE, why);
    }
    const KyubuResult r = mod_items().set_use(mod->id, type, sub_type, material, fn, user, &why);
    if (r != KY_OK) return note_refusal(mod, side, name, r, why);
    return KY_OK;
}

}  // namespace

void mod_items_no_hooks_for_test(bool on) { g_test_no_hooks = on; }

void fill_mod_items(KyubuApi& a) {
    a.item_define = k_item_define;
    a.item_on_use = k_item_on_use;
}

}  // namespace kyubu::game
