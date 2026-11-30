// Mod items (docs/game-api.md, item_define): an item kind a mod gives its own name and model.
//
// The game names an item in `item_name` and picks its model in `ModelLoader::itemModel`; every place that shows an item (bags, tooltip,
// received line, ground, cursor, hand) goes through those two. The loader detours both and, for an item whose key a mod defined, puts
// the mod's name and model in. A key is (type, sub_type) and an optional material: a definition without a material fits every material,
// and one with a material beats it for that material.
//
// This header is the pure part (the key rules, the table, the text of a pet item); the hooks and the API call are in mod_items.cpp.
#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "kyubu_api.h"

namespace kyubu::game {

constexpr unsigned kItemTypeConsumable = 1;
constexpr unsigned kItemTypePet = 19;
constexpr unsigned kConsumableGameSubTypes = 10;   // consumable sub_types 0 to 9 are the game's (probe unknown-consumable-0720)
constexpr size_t kItemNameMax = 40;
constexpr size_t kItemModelMax = 63;
constexpr int kItemMaterialAny = -1;

// Why a key may not be defined; "" when it may. Only consumables above the game's own sub_types and pet items (type 19, any
// sub_type: the game's pets too) are defined: another type's name and model come from the modifier, rarity and material as well, and
// the loader has not mapped them.
std::string item_key_problem(int type, int sub_type, int material);

// Why a name or a model id is not acceptable; "" when it is. Names are printable ASCII (the game's font), 1 to kItemNameMax long.
std::string item_name_problem(const char* name);
std::string item_model_problem(const char* model);

// The text of a pet item: the game's own prefix (its text up to and including the first ": ", which is "Pet: " in English) and the
// mod's name. Without such a prefix, "Pet: ".
std::wstring pet_item_text(const std::wstring& game_text, const std::string& name);

struct ModItem {
    int type = 0, sub_type = 0, material = kItemMaterialAny;
    std::string mod;     // the id of the defining mod
    std::string name;    // "" keeps the game's name
    std::string model;   // a "kyubu:models" id; "" keeps the game's model
    KyubuItemUseFn on_use = nullptr;   // item_on_use: runs instead of the game's eat or drink action
    void* user = nullptr;
};

class ModItemTable {
public:
    // Adds or replaces the definition of a key. KY_E_CONFLICT when another mod holds the key. The arguments are checked by the caller.
    KyubuResult define(const ModItem& item, std::string* why = nullptr) {
        std::lock_guard<std::mutex> lock(mu_);
        for (ModItem& m : items_)
            if (m.type == item.type && m.sub_type == item.sub_type && m.material == item.material) {
                if (m.mod != item.mod) {
                    if (why) *why = "the key is already defined by mod '" + m.mod + "'";
                    return KY_E_CONFLICT;
                }
                const KyubuItemUseFn fn = m.on_use;   // a definition again keeps the mod's use callback
                void* const user = m.user;
                m = item;
                if (!m.on_use) { m.on_use = fn; m.user = user; }
                return KY_OK;
            }
        items_.push_back(item);
        return KY_OK;
    }

    // The definition that fits an item (an exact material first, then one for any material).
    std::optional<ModItem> find(int type, int sub_type, int material) const {
        std::lock_guard<std::mutex> lock(mu_);
        const ModItem* any = nullptr;
        for (const ModItem& m : items_) {
            if (m.type != type || m.sub_type != sub_type) continue;
            if (m.material == material) return m;
            if (m.material == kItemMaterialAny) any = &m;
        }
        return any ? std::optional<ModItem>(*any) : std::nullopt;
    }

    // Sets (or with a null fn removes) the use callback of the key `mod` defined with exactly this material. KY_E_NOT_FOUND when nobody
    // defined it, KY_E_CONFLICT when another mod did.
    KyubuResult set_use(const std::string& mod, int type, int sub_type, int material, KyubuItemUseFn fn, void* user, std::string* why = nullptr) {
        std::lock_guard<std::mutex> lock(mu_);
        for (ModItem& m : items_)
            if (m.type == type && m.sub_type == sub_type && m.material == material) {
                if (m.mod != mod) {
                    if (why) *why = "the key is defined by mod '" + m.mod + "'";
                    return KY_E_CONFLICT;
                }
                m.on_use = fn;
                m.user = fn ? user : nullptr;
                return KY_OK;
            }
        if (why) *why = "this mod has not defined that key with item_define";
        return KY_E_NOT_FOUND;
    }

    bool empty() const {
        std::lock_guard<std::mutex> lock(mu_);
        return items_.empty();
    }
    size_t size() const {
        std::lock_guard<std::mutex> lock(mu_);
        return items_.size();
    }
    void drop_mod(const std::string& mod) {
        std::lock_guard<std::mutex> lock(mu_);
        for (size_t i = items_.size(); i-- > 0;)
            if (items_[i].mod == mod) items_.erase(items_.begin() + (ptrdiff_t)i);
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mu_);
        items_.clear();
    }

private:
    mutable std::mutex mu_;
    std::vector<ModItem> items_;
};

// The loader's table (item_define fills it, the two hooks read it).
ModItemTable& mod_items();

// The use hook's decision for one stack (the game's cube::GameController::useItem argument: an int32 count, then the cube::ItemData).
// False when the item is not a mod's with a use callback: the game's own useItem then runs. True when it was handled: nothing ran when
// `stun_time` > 0 (the game's own test), else the callback ran and, when it asked for it, the stack lost one item (an emptied stack is
// cleared the game's way: type, sub_type and count to 0).
bool mod_item_use(void* stack, int32_t stun_time);

// Tests only: item_define installs no detours (the tests have no game to detour).
void mod_items_no_hooks_for_test(bool on);

// Gives up the definitions of one mod (its Lua side was reloaded).
void mod_items_drop_mod(const std::string& mod_id);

}  // namespace kyubu::game
