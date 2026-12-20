// Progression, items and the server (progression.h; mapping/atlas/primitives.md, from Character events to Player update).
//
//  - The saved characters: detours of create_character, save_character, character_select_click and load_character. The game
//    creates a character by saving it once from inside create_character, so character.created is raised from that save.
//  - sim.xp_reward: the kill XP is a float applyHit holds before it puts it in the kill record; a mission's reward is an item
//    whose quantity applyHit computes, and the client pays 10 experience a unit when it takes it.
//  - item.generate: the random item generators. The caller's return address says what the item is for.
//  - worldgen.creature_level / area_level: the level range table and the store of a region's area levels. The +N roll compares
//    the area level with four immediates, which area_plus_levels_set patches.
//  - The item rules: the game compares a consumable's level word with the player's level where it lists the usable ones and
//    before it uses one; the load of that word is hooked. can_equip_item is the equip test.
//  - The known formulas: a std::list of cube::ItemData in the character's style object.
#include "progression.h"

#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <mutex>

#include "api.h"
#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "events.h"
#include "game.h"
#include "game_hooks.h"
#include "guard.h"
#include "handles.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "server_guard.h"
#include "join_gate.h"
#include "symbols.h"
#include "world.h"

namespace kyubu::game {

namespace {

constexpr int32_t kAbovePriority = kLoaderPriority + 1;   // above the loader's other detours of the same function
constexpr int32_t kOuterPriority = 1000000;               // the outermost hook: the return address is the real caller's
constexpr uint32_t kStackSize = 0x11C, kStackItem = 4;    // a bag stack: a count word, then the cube::ItemData
constexpr uint32_t kRecipeList = 0x14, kRecipeNodeItem = 8, kRecipeLimit = 4096;
constexpr uint32_t kItemMinSize = offsetof(KyubuItem, level) + sizeof(int32_t);
constexpr uint8_t kItemConsumable = 1;
constexpr int32_t kPlusDefaults[4] = {5, 10, 15, 19};

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }
template <class T> void wr(uintptr_t a, const T& v) { std::memcpy(reinterpret_cast<void*>(a), &v, sizeof v); }

// The side a simulation event is raised on (once): the server side where it is active, else the client side.
KyubuSide sim_side(const char* event) {
    const KyubuSide s = side_active(KY_SIDE_SERVER) ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    return side_active(s) && Events::get().has_subscribers(event, s) ? s : KY_SIDE_NONE;
}
bool client_listens(const char* event) { return Events::get().has_subscribers(event, KY_SIDE_CLIENT); }

void item_from(const cube_ItemData& it, KyubuItem* out) {
    out->size = sizeof *out;
    out->type = it.type;
    out->sub_type = it.sub_type;
    out->rarity = it.rarity;
    out->material = it.material;
    out->modifier = it.modifier;
    out->level = it.level;
}

// ------------------------------------------------------------------ the saved characters
using CreateFn = void(CW_FASTCALL*)(void* controller);
using SaveFn = void(CW_FASTCALL*)(void* controller, void* edx, int32_t slot, cube_Creature* creature);
using SelectFn = void(CW_FASTCALL*)(void* controller, void* edx);
CreateFn g_create_next = nullptr;
SaveFn g_save_next = nullptr, g_load_next = nullptr;
SelectFn g_select_next = nullptr;
thread_local bool t_creating = false;

KyubuCharacterData character_data(void* controller, int32_t slot, cube_Creature* creature, uint32_t flags) {
    KyubuCharacterData d = {};
    d.size = sizeof d;
    d.slot = slot;
    d.creature = reinterpret_cast<uintptr_t>(creature);
    d.flags = flags;
    if (creature && static_cast<cube_GameController*>(controller)->player == creature) d.flags |= KY_CHARACTER_PLAYER;
    if (creature) {
        d.level = creature->data.level;
        d.xp = creature->data.current_xp;
    }
    return d;
}

void CW_FASTCALL create_detour(void* controller) {
    t_creating = true;
    g_create_next(controller);
    t_creating = false;
}

void CW_FASTCALL save_detour(void* controller, void* edx, int32_t slot, cube_Creature* creature) {
    const bool creating = t_creating && creature;
    if (creating) {
        t_creating = false;
        if (client_listens("character.created")) {
            KyubuCharacterData d = character_data(controller, slot, creature, KY_CHARACTER_NEW);
            Events::get().emit("character.created", KY_SIDE_CLIENT, &d, sizeof d);
        }
    }
    if (creature && client_listens("character.saving")) {
        KyubuCharacterData d = character_data(controller, slot, creature, creating ? KY_CHARACTER_NEW : 0);
        if (Events::get().emit("character.saving", KY_SIDE_CLIENT, &d, sizeof d, true)) return;
    }
    g_save_next(controller, edx, slot, creature);
}

void CW_FASTCALL select_detour(void* controller, void* edx) {
    if (client_listens("character.select")) {
        const cube_GameController* gc = static_cast<const cube_GameController*>(controller);
        auto* const* first = static_cast<cube_Creature* const*>(gc->characters.first);
        auto* const* last = static_cast<cube_Creature* const*>(gc->characters.last);
        const int32_t sel = gc->selected_character;
        // a selection outside the list is the Create Character slot: no event
        if (first && sel >= 0 && sel < static_cast<int32_t>(last - first) && first[sel]) {
            KyubuCharacterData d = character_data(controller, sel, first[sel], 0);
            if (Events::get().emit("character.select", KY_SIDE_CLIENT, &d, sizeof d, true)) return;
        }
    }
    g_select_next(controller, edx);
}

void CW_FASTCALL load_detour(void* controller, void* edx, int32_t slot, cube_Creature* creature) {
    g_load_next(controller, edx, slot, creature);
    if (!creature || !client_listens("character.loaded")) return;
    KyubuCharacterData d = character_data(controller, slot, creature, 0);
    const int32_t level = d.level, xp = d.xp;
    Events::get().emit("character.loaded", KY_SIDE_CLIENT, &d, sizeof d);
    if (d.level != level && d.level >= 1) creature->data.level = d.level;
    if (d.xp != xp && d.xp >= 0) creature->data.current_xp = d.xp;
}

// ------------------------------------------------------------------ experience
using GiantFn = bool(CW_FASTCALL*)(cube_Creature*);
GiantFn g_is_giant = nullptr;

// ------------------------------------------------------------------ generated items
using GenerateFn = cube_ItemData*(CW_FASTCALL*)(void* self, void* edx, cube_ItemData* out, int16_t level, uint8_t rarity, int32_t category);
using GenerateAnyFn = cube_ItemData*(CW_FASTCALL*)(void* self, void* edx, cube_ItemData* out, int16_t level, uint8_t rarity);
GenerateFn g_generate_next = nullptr, g_generate_alt_next = nullptr;
GenerateAnyFn g_generate_any_next = nullptr;
thread_local int t_in_generate_any = 0;   // the pair it calls raises no second event

struct ReturnSite {
    const char* name;
    uint32_t source;
    uintptr_t at;
};
ReturnSite g_returns[] = {
    {"cube::World::itemKillReturn", KY_ITEM_FROM_KILL, 0},     {"cube::World::itemKillAltReturn", KY_ITEM_FROM_KILL, 0},
    {"cube::World::itemKillAnyReturn", KY_ITEM_FROM_KILL, 0},  {"cube::World::itemSpawnReturn", KY_ITEM_FROM_SPAWN, 0},
    {"cube::World::itemSpawnAltReturn", KY_ITEM_FROM_SPAWN, 0}, {"cube::World::itemRewardReturn", KY_ITEM_FROM_REWARD, 0},
    {"cube::World::itemRewardAltReturn", KY_ITEM_FROM_REWARD, 0}, {"cube::World::itemAreaReturn", KY_ITEM_FROM_AREA, 0},
    {"cube::World::itemAreaSecondReturn", KY_ITEM_FROM_AREA, 0},
};

uint32_t source_of(uintptr_t caller) {
    for (const ReturnSite& r : g_returns)
        if (r.at == caller) return r.source;
    return KY_ITEM_FROM_OTHER;
}

cube_ItemData* CW_FASTCALL generate_detour(void* self, void* edx, cube_ItemData* out, int16_t level, uint8_t rarity, int32_t category) {
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (!t_in_generate_any) progression_item_generate(source_of(caller), &level, &rarity, category);
    return g_generate_next(self, edx, out, level, rarity, category);
}

cube_ItemData* CW_FASTCALL generate_alt_detour(void* self, void* edx, cube_ItemData* out, int16_t level, uint8_t rarity, int32_t category) {
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (!t_in_generate_any) progression_item_generate(source_of(caller), &level, &rarity, category);
    return g_generate_alt_next(self, edx, out, level, rarity, category);
}

cube_ItemData* CW_FASTCALL generate_any_detour(void* self, void* edx, cube_ItemData* out, int16_t level, uint8_t rarity) {
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    progression_item_generate(source_of(caller), &level, &rarity, -1);
    ++t_in_generate_any;
    cube_ItemData* r = g_generate_any_next(self, edx, out, level, rarity);
    --t_in_generate_any;
    return r;
}

// ------------------------------------------------------------------ levels
using RangeFn = void(CW_CDECL*)(uint32_t entity_type, int32_t* min_level, int32_t* max_level);
RangeFn g_range_next = nullptr;

void CW_CDECL range_detour(uint32_t entity_type, int32_t* min_level, int32_t* max_level) {
    g_range_next(entity_type, min_level, max_level);
    progression_creature_levels(entity_type, min_level, max_level);
}

std::mutex g_mu;
uintptr_t g_plus_sites[8] = {};   // dungeon 1-4, then mission 1-4; 0 when unavailable
std::string g_plus_owner;
KyubuId g_plus_patches[8] = {};

void plus_restore_locked() {
    for (KyubuId& id : g_plus_patches) {
        if (id) Hooks::get().remove("kyubu", id);
        id = 0;
    }
    g_plus_owner.clear();
}

// ------------------------------------------------------------------ item use and equip rules
struct ItemRule {
    std::string mod;
    KyubuItemRuleFn fn = nullptr;
    void* user = nullptr;
};
ItemRule g_use_rule, g_equip_rule;
bool g_use_rule_on = false, g_equip_rule_on = false;

int32_t ask(const ItemRule& slot, const cube_Creature* creature, const cube_ItemData* item) {
    ItemRule rule;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        rule = slot;
    }
    if (!rule.fn || !creature || !item) return KY_RULE_DEFAULT;
    KyubuItemRuleQuery q = {};
    q.size = sizeof q;
    q.creature = reinterpret_cast<uintptr_t>(creature);
    q.creature_level = creature->data.level;
    item_from(*item, &q.item);
    return rule.fn(&q, rule.user);
}

using UseFn = void(CW_FASTCALL*)(void* controller, void* edx, void* stack);
UseFn g_use_next = nullptr;

void CW_FASTCALL use_detour(void* controller, void* edx, void* stack) {
    const cube_Creature* player = controller ? static_cast<cube_GameController*>(controller)->player : nullptr;
    if (player && stack) {
        const auto* item = reinterpret_cast<const cube_ItemData*>(static_cast<const uint8_t*>(stack) + kStackItem);
        if (client_listens("item.use")) {
            KyubuItemUseEventData d = {};
            d.size = sizeof d;
            d.player = reinterpret_cast<uintptr_t>(player);
            d.player_level = player->data.level;
            item_from(*item, &d.item);
            if (Events::get().emit("item.use", KY_SIDE_CLIENT, &d, sizeof d, true)) return;
        }
        if (item->type == kItemConsumable && ask(g_use_rule, player, item) == KY_RULE_NO) return;
    }
    g_use_next(controller, edx, stack);
}

// The compare is `cmp eax, [player+level]`, above refusing, and EAX is about to be loaded from the stack's level word. A rule's
// answer points EAX at a stand-in stack whose word is the highest or lowest number; the game's own load then reads it.
struct StandIn {
    uint8_t unused[kStackItem + offsetof(cube_ItemData, level)] = {};
    int16_t level;
};
StandIn g_refused_stack = {{}, SHRT_MAX}, g_allowed_stack = {{}, SHRT_MIN};

// 0 when the stack stays as it is.
uintptr_t answer_level(uintptr_t stack, uintptr_t player) {
    if (!stack) return 0;
    const int32_t r = ask(g_use_rule, reinterpret_cast<const cube_Creature*>(player),
                          reinterpret_cast<const cube_ItemData*>(stack + kStackItem));
    if (r == KY_RULE_NO) return reinterpret_cast<uintptr_t>(&g_refused_stack);
    if (r == KY_RULE_YES || r == KY_RULE_YES_IF_CLASS) return reinterpret_cast<uintptr_t>(&g_allowed_stack);
    return 0;
}

using EquipFn = bool(CW_FASTCALL*)(cube_Creature* creature, void* edx, cube_ItemData* item);
using ClassFn = bool(CW_FASTCALL*)(cube_ItemData* item, void* edx, int32_t class_type);
EquipFn g_equip_next = nullptr;
ClassFn g_usable_by_class = nullptr;

bool CW_FASTCALL equip_detour(cube_Creature* creature, void* edx, cube_ItemData* item) {
    const int32_t r = progression_equip_answer(creature, item);
    return r == KY_RULE_DEFAULT ? g_equip_next(creature, edx, item) : r != KY_RULE_NO;
}

// ------------------------------------------------------------------ the functions
KyubuResult rule_set(KyubuModHandle self, const char* name, ItemRule& slot, bool installed, KyubuItemRuleFn fn, void* user) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    if (!api_side_allowed(name, side)) return note_refusal(mod, side, name, KY_E_SIDE, std::string(name) + " is client-only");
    std::string why;
    if (!available(Prim::item_rules, &why)) return note_refusal(mod, side, name, KY_E_UNAVAILABLE, "item rules are unavailable: " + why);
    if (fn && !installed) return note_refusal(mod, side, name, KY_E_UNAVAILABLE, "the rule's hooks are not installed (see the log)");
    std::lock_guard<std::mutex> lock(g_mu);
    if (!slot.mod.empty() && slot.mod != mod->id)
        return note_refusal(mod, side, name, KY_E_CONFLICT, fmt("mod '%s' already holds %s", slot.mod.c_str(), name));
    slot = fn ? ItemRule{mod->id, fn, user} : ItemRule{};
    return KY_OK;
}

KyubuResult KYUBU_CALL k_item_use_rule(KyubuModHandle self, KyubuItemRuleFn fn, void* user) {
    return rule_set(self, "item_use_rule", g_use_rule, g_use_rule_on, fn, user);
}
KyubuResult KYUBU_CALL k_item_equip_rule(KyubuModHandle self, KyubuItemRuleFn fn, void* user) {
    return rule_set(self, "item_equip_rule", g_equip_rule, g_equip_rule_on, fn, user);
}

KyubuResult KYUBU_CALL k_area_plus_levels_set(KyubuModHandle self, const int32_t* levels) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    const char* name = "area_plus_levels_set";
    std::string why;
    if (!available(Prim::worldgen_levels, &why)) return note_refusal(mod, side, name, KY_E_UNAVAILABLE, why);
    if (levels)
        for (int i = 0; i < 4; ++i)
            if (levels[i] < 0 || levels[i] > 127 || (i && levels[i] <= levels[i - 1]))
                return note_refusal(mod, side, name, KY_E_INVALID_ARG, "the four levels must be 0 to 127 and rising");
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_plus_owner.empty() && g_plus_owner != mod->id)
        return note_refusal(mod, side, name, KY_E_CONFLICT, fmt("mod '%s' already set the levels", g_plus_owner.c_str()));
    plus_restore_locked();
    if (!levels) return KY_OK;
    // every site is `83 F8 imm8 7D rel8` with the game's value, checked before the first one is written
    for (int i = 0; i < 8; ++i) {
        uint8_t b[4] = {};
        if (!g_plus_sites[i] || !safe_read(g_plus_sites[i], b, sizeof b) || b[0] != 0x83 || b[1] != 0xF8 ||
            b[2] != kPlusDefaults[i % 4] || b[3] != 0x7D)
            return note_refusal(mod, side, name, KY_E_UNAVAILABLE, "a compare of the roll is not the game's (another hook or patch?)");
    }
    for (int i = 0; i < 8; ++i) {
        const uint8_t v = static_cast<uint8_t>(levels[i % 4]);
        std::string err;
        if (Hooks::get().patch("kyubu", g_plus_sites[i] + 2, &v, 1, &g_plus_patches[i], &err) != KY_OK) {
            g_plus_patches[i] = 0;
            plus_restore_locked();
            return note_refusal(mod, side, name, KY_E_INTERNAL, err);
        }
    }
    g_plus_owner = mod->id;
    return KY_OK;
}

// The formula node `index` of the creature's list (or, with `count`, how many there are). 0 with the result set when there is none.
uintptr_t recipe_item(GameCall& g, KyubuCreature c, uint32_t index, uint32_t* count) {
    const cube_Creature* cr = g.creature(c);
    if (!cr) return 0;
    const uintptr_t style = reinterpret_cast<uintptr_t>(cr->character_style);
    uint32_t head = 0, node = 0;
    if (!style || !safe_read(style + kRecipeList, &head, sizeof head) || !head || !safe_read(head, &node, sizeof node)) {
        g.refuse(KY_E_NOT_FOUND, "the creature has no character data");
        return 0;
    }
    uint32_t n = 0;
    while (node && node != head && n < kRecipeLimit) {
        if (!count && n == index) return node + kRecipeNodeItem;
        ++n;
        if (!safe_read(node, &node, sizeof node)) break;
    }
    if (count) {
        *count = n;
        return 0;
    }
    g.refuse(KY_E_NOT_FOUND, fmt("index %u, of %u formulas", index, n));
    return 0;
}

KyubuResult KYUBU_CALL k_creature_recipe_count(KyubuModHandle self, KyubuCreature c, uint32_t* out) {
    if (out) *out = 0;
    GameCall g(self, Prim::recipes, "creature_recipe_count");
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    recipe_item(g, c, 0, out);
    return g.result();
}

KyubuResult KYUBU_CALL k_creature_recipe_get(KyubuModHandle self, KyubuCreature c, uint32_t index, KyubuItem* out) {
    GameCall g(self, Prim::recipes, "creature_recipe_get");
    if (!g) return g.result();
    if (!out || out->size < kItemMinSize) return g.refuse(KY_E_INVALID_ARG, "out is NULL or out->size is too small");
    const uintptr_t at = recipe_item(g, c, index, nullptr);
    if (!at) return g.result();
    cube_ItemData it;
    if (!safe_read(at, &it, sizeof it)) return g.refuse(KY_E_INTERNAL, "the formula cannot be read");
    item_from(it, out);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_creature_recipe_set(KyubuModHandle self, KyubuCreature c, uint32_t index, const KyubuItem* item) {
    GameCall g(self, Prim::recipes, "creature_recipe_set");
    if (!g) return g.result();
    if (!item || item->size < kItemMinSize) return g.refuse(KY_E_INVALID_ARG, "item is NULL or item->size is too small");
    if (item->type < 1 || item->type > KY_ITEM_TYPE_MAX || item->rarity > 4 || item->level < 1 || item->level > 32767)
        return g.refuse(KY_E_INVALID_ARG, "type, rarity or level is out of range");
    const uintptr_t at = recipe_item(g, c, index, nullptr);
    if (!at) return g.result();
    cube_ItemData* it = reinterpret_cast<cube_ItemData*>(at);
    it->type = item->type;
    it->sub_type = item->sub_type;
    it->rarity = item->rarity;
    it->material = item->material;
    it->modifier = item->modifier;
    it->level = static_cast<int16_t>(item->level);
    return KY_OK;
}

KyubuResult KYUBU_CALL k_net_disconnect(KyubuModHandle self, uintptr_t connection) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    const char* name = "net_disconnect";
    if (!api_side_allowed(name, side)) return note_refusal(mod, side, name, KY_E_SIDE, "net_disconnect is server-only");
    std::string why;
    if (!available(Prim::player_update, &why)) return note_refusal(mod, side, name, KY_E_UNAVAILABLE, why);
    if (!net_disconnect_client(connection)) return note_refusal(mod, side, name, KY_E_NOT_FOUND, "no such client connection");
    return KY_OK;
}

KyubuResult KYUBU_CALL k_server_guard_active(KyubuModHandle self, uint32_t* out) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    if (!out) return note_refusal(mod, side, "server_guard_active", KY_E_INVALID_ARG, "out is NULL");
    *out = L().host.host == KY_HOST_SERVER && server_guard_active() ? 1u : 0u;
    return KY_OK;
}

KyubuResult KYUBU_CALL k_join_password_set(KyubuModHandle self, const char* password) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    const char* name = "join_password_set";
    if (L().host.host != KY_HOST_CLIENT || !api_side_allowed(name, side))
        return note_refusal(mod, side, name, KY_E_SIDE, "join_password_set is for the game, Cube.exe");
    if (!join_gate_password_set(password ? password : ""))
        return note_refusal(mod, side, name, KY_E_UNAVAILABLE, "the version the game sends could not be patched");
    return KY_OK;
}

// ------------------------------------------------------------------ installing
std::vector<KyubuId> g_hooks;

}  // namespace

// ------------------------------------------------------------------ the mid hooks and the raising halves
void progression_on_kill_xp(KyubuCpuContext* ctx) {
    const KyubuSide s = sim_side("sim.xp_reward");
    cube_Creature* victim = reinterpret_cast<cube_Creature*>(ctx->ebx);
    if (s == KY_SIDE_NONE || !victim) return;
    const float game_xp = rd<float>(ctx->ebp - 0x2F8);
    KyubuXpRewardData d = {};
    d.size = sizeof d;
    d.source = KY_XP_KILL;
    d.amount = std::isfinite(game_xp) && game_xp > 0.0f && game_xp < 2.0e9f ? static_cast<int32_t>(game_xp) : 0;
    d.level = victim->data.level;
    d.power = victim->data.power_base;
    d.appearance_flags = victim->data.appearance.flags;
    d.giant = g_is_giant && g_is_giant(victim) ? 1 : 0;
    d.victim = handle_for(s, victim);
    d.victim_id = static_cast<int64_t>(victim->id);
    const int32_t was = d.amount;
    Events::get().emit("sim.xp_reward", s, &d, sizeof d);
    if (d.amount != was && d.amount >= 0) wr(ctx->ebp - 0x2F8, static_cast<float>(d.amount));
}

void progression_on_reward_item(KyubuCpuContext* ctx) {
    const KyubuSide s = sim_side("sim.xp_reward");
    if (s == KY_SIDE_NONE) return;
    KyubuXpRewardData d = {};
    d.size = sizeof d;
    d.source = KY_XP_REWARD_ITEM;
    d.amount = static_cast<int32_t>(ctx->esi);
    d.level = rd<int32_t>(ctx->ebp - 0x2D0);
    d.power = rd<uint8_t>(ctx->ebp - 0x2CC);
    const int32_t was = d.amount;
    Events::get().emit("sim.xp_reward", s, &d, sizeof d);
    if (d.amount != was && d.amount >= 1 && d.amount <= 32767) ctx->esi = static_cast<uint32_t>(d.amount);
}

void progression_on_reward_paid(KyubuCpuContext* ctx) {
    if (!client_listens("sim.xp_reward")) return;
    KyubuXpRewardData d = {};
    d.size = sizeof d;
    d.source = KY_XP_REWARD_PAID;
    d.amount = static_cast<int32_t>(ctx->eax);
    d.quantity = d.amount / 10;
    const int32_t was = d.amount;
    Events::get().emit("sim.xp_reward", KY_SIDE_CLIENT, &d, sizeof d);
    if (d.amount != was && d.amount >= 0) ctx->eax = static_cast<uint32_t>(d.amount);
}

void progression_item_generate(uint32_t source, int16_t* level, uint8_t* rarity, int32_t category) {
    const KyubuSide s = sim_side("item.generate");
    if (s == KY_SIDE_NONE) return;
    KyubuItemGenerateData d = {};
    d.size = sizeof d;
    d.source = source;
    d.level = *level;
    d.rarity = *rarity;
    d.category = category;
    Events::get().emit("item.generate", s, &d, sizeof d);
    if (d.level != *level && d.level >= 1 && d.level <= 32767) *level = static_cast<int16_t>(d.level);
    if (d.rarity != *rarity && d.rarity >= 0 && d.rarity <= 4) *rarity = static_cast<uint8_t>(d.rarity);
}

void progression_creature_levels(uint32_t entity_type, int32_t* min_level, int32_t* max_level) {
    const KyubuSide s = sim_side("worldgen.creature_level");
    if (s == KY_SIDE_NONE || !min_level || !max_level) return;
    KyubuCreatureLevelData d = {};
    d.size = sizeof d;
    d.entity_type = entity_type;
    d.min_level = *min_level;
    d.max_level = *max_level;
    Events::get().emit("worldgen.creature_level", s, &d, sizeof d);
    if ((d.min_level != *min_level || d.max_level != *max_level) && d.min_level >= 1 && d.max_level >= d.min_level) {
        *min_level = d.min_level;
        *max_level = d.max_level;
    }
}

void progression_on_area_level(KyubuCpuContext* ctx) {
    const KyubuSide s = sim_side("worldgen.area_level");
    if (s == KY_SIDE_NONE) return;
    KyubuAreaLevelData d = {};
    d.size = sizeof d;
    d.index = static_cast<int32_t>(ctx->esi);
    d.dungeon = (d.index >> 1) & 1;
    d.level = static_cast<int32_t>(ctx->eax);
    const int32_t was = d.level;
    Events::get().emit("worldgen.area_level", s, &d, sizeof d);
    if (d.level != was && d.level >= 1) ctx->eax = static_cast<uint32_t>(d.level);
}

void progression_on_player_update(KyubuCpuContext* ctx) {
    cube_CreatureData* data = reinterpret_cast<cube_CreatureData*>(ctx->esi);
    if (!data || !Events::get().has_subscribers("net.player_update", KY_SIDE_SERVER)) return;
    KyubuPlayerUpdateData d = {};
    d.size = sizeof d;
    d.connection = net_recv_socket();
    d.level = data->level;
    d.data = reinterpret_cast<uintptr_t>(data);
    const int32_t was = d.level;
    Events::get().emit("net.player_update", KY_SIDE_SERVER, &d, sizeof d, false, true);
    if (d.level != was) data->level = d.level;
}

void progression_on_use_level(KyubuCpuContext* ctx) {
    if (const uintptr_t s = answer_level(ctx->eax, ctx->esi)) ctx->eax = s;
}
void progression_on_list_level(KyubuCpuContext* ctx) {
    if (const uintptr_t s = answer_level(ctx->eax + ctx->edx, ctx->ebx)) ctx->eax = s - ctx->edx;
}

int32_t progression_equip_answer(cube_Creature* creature, cube_ItemData* item) {
    const int32_t r = ask(g_equip_rule, creature, item);
    if (r == KY_RULE_YES_IF_CLASS)
        return g_usable_by_class && g_usable_by_class(item, nullptr, creature->data.class_type) ? KY_RULE_YES : KY_RULE_NO;
    return r == KY_RULE_YES || r == KY_RULE_NO ? r : KY_RULE_DEFAULT;
}

void install_progression_hooks() {
    if (!g_hooks.empty()) return;
    const bool server = L().host.host == KY_HOST_SERVER;
    const KyubuSide side = server ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    std::string why;

    auto off = [&](const char* what, std::initializer_list<const char*> events, const std::string& reason) {
        KINFO("progression: %s is off: %s", what, reason.c_str());
        for (const char* e : events) Events::get().set_unavailable(e, std::string(what) + " is unavailable: " + reason);
    };
    auto detour = [&](const char* name, void* fn, int32_t priority, void** next) {
        const uintptr_t at = verified_symbol(name, &why);
        KyubuId id = 0;
        if (!at || Hooks::get().hook_function("kyubu", at, fn, priority, next, &id, &why) != KY_OK) return false;
        g_hooks.push_back(id);
        return true;
    };
    auto mid = [&](const char* name, void (*fn)(KyubuCpuContext*)) {
        const uintptr_t at = verified_symbol(name, &why);
        KyubuId id = 0;
        if (!at || Hooks::get().hook_mid("kyubu", at, side, fn, &id, &why) != KY_OK) return false;
        g_hooks.push_back(id);
        return true;
    };

    // the saved characters (Cube.exe)
    const std::initializer_list<const char*> chars = {"character.created", "character.saving", "character.select", "character.loaded"};
    if (!available(Prim::character_events, &why)) off("character_events", chars, why);
    else if (!detour("create_character", (void*)&create_detour, kAbovePriority, (void**)&g_create_next) ||
             !detour("save_character", (void*)&save_detour, kAbovePriority, (void**)&g_save_next) ||
             !detour("character_select_click", (void*)&select_detour, kAbovePriority, (void**)&g_select_next) ||
             !detour("load_character", (void*)&load_detour, kAbovePriority, (void**)&g_load_next))
        off("character_events", chars, why);

    // experience
    if (!available(Prim::xp_rewards, &why)) off("xp_rewards", {"sim.xp_reward"}, why);
    else {
        g_is_giant = reinterpret_cast<GiantFn>(verified_symbol("is_giant_creature", &why));
        if (!g_is_giant || !mid("cube::World::killXpSite", progression_on_kill_xp) ||
            !mid("cube::World::questQuantitySite", progression_on_reward_item))
            off("xp_rewards", {"sim.xp_reward"}, why);
        else if (!server && available(Prim::xp_payout, &why) && !mid("cube::GameController::itemXpSite", progression_on_reward_paid))
            KERROR("progression: a taken reward item raises no sim.xp_reward: %s", why.c_str());
    }

    // generated items
    if (!available(Prim::item_generate_events, &why)) off("item_generate_events", {"item.generate"}, why);
    else {
        bool ok = true;
        for (ReturnSite& r : g_returns) ok = ok && (r.at = verified_symbol(r.name, &why)) != 0;
        if (!ok || !detour("item_generate", (void*)&generate_detour, kOuterPriority, (void**)&g_generate_next) ||
            !detour("item_generate_alt", (void*)&generate_alt_detour, kOuterPriority, (void**)&g_generate_alt_next) ||
            !detour("item_generate_any", (void*)&generate_any_detour, kOuterPriority, (void**)&g_generate_any_next))
            off("item_generate_events", {"item.generate"}, why);
    }

    // creature and area levels
    const std::initializer_list<const char*> levels = {"worldgen.creature_level", "worldgen.area_level"};
    if (!available(Prim::worldgen_levels, &why)) off("worldgen_levels", levels, why);
    else {
        if (!detour("creature_level_range", (void*)&range_detour, kAbovePriority, (void**)&g_range_next) ||
            !mid("cube::World::regionAreaLevelSite", progression_on_area_level))
            off("worldgen_levels", levels, why);
        char name[64];
        for (int i = 0; i < 8; ++i) {
            std::snprintf(name, sizeof name, "cube::World::plusCompare%s%d", i < 4 ? "Dungeon" : "Mission", i % 4 + 1);
            g_plus_sites[i] = verified_symbol(name, &why);
        }
    }

    // item.use, the use rule and the equip rule (Cube.exe)
    if (!available(Prim::item_rules, &why)) off("item_rules", {"item.use"}, why);
    else {
        if (!detour("cube::GameController::useItem", (void*)&use_detour, kAbovePriority, (void**)&g_use_next))
            off("item_rules", {"item.use"}, why);
        g_use_rule_on = g_use_next && mid("cube::GameController::quickUseLevelSite", progression_on_use_level) &&
                        mid("cube::GameController::ringUseLevelSite", progression_on_use_level) &&
                        mid("cube::GameController::usableListLevelSite", progression_on_list_level);
        if (!g_use_rule_on) KERROR("progression: item_use_rule is off: %s", why.c_str());
        g_usable_by_class = reinterpret_cast<ClassFn>(verified_symbol("item_usable_by_class", &why));
        g_equip_rule_on = g_usable_by_class && detour("can_equip_item", (void*)&equip_detour, kAbovePriority, (void**)&g_equip_next);
        if (!g_equip_rule_on) KERROR("progression: item_equip_rule is off: %s", why.c_str());
    }

    // the server's copy of a player's update
    if (!available(Prim::player_update, &why)) off("player_update", {"net.player_update"}, why);
    else if (!mid("creature_update_level_site", progression_on_player_update)) off("player_update", {"net.player_update"}, why);

    KINFO("progression: %u hooks installed", static_cast<unsigned>(g_hooks.size()));
}

void remove_progression_hooks() {
    for (KyubuId id : g_hooks) Hooks::get().remove("kyubu", id);
    g_hooks.clear();
    g_use_rule_on = g_equip_rule_on = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        plus_restore_locked();
        g_use_rule = {};
        g_equip_rule = {};
    }
    for (const char* event : {"character.created", "character.saving", "character.select", "character.loaded", "sim.xp_reward",
                              "item.generate", "worldgen.creature_level", "worldgen.area_level", "item.use", "net.player_update"})
        Events::get().set_unavailable(event, "");
}

void progression_drop_mod(const std::string& mod_id) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_use_rule.mod == mod_id) g_use_rule = {};
    if (g_equip_rule.mod == mod_id) g_equip_rule = {};
    if (g_plus_owner == mod_id) plus_restore_locked();
}

void fill_progression(KyubuApi& a) {
    a.area_plus_levels_set = k_area_plus_levels_set;
    a.item_use_rule = k_item_use_rule;
    a.item_equip_rule = k_item_equip_rule;
    a.creature_recipe_count = k_creature_recipe_count;
    a.creature_recipe_get = k_creature_recipe_get;
    a.creature_recipe_set = k_creature_recipe_set;
    a.net_disconnect = k_net_disconnect;
    a.server_guard_active = k_server_guard_active;
    a.join_password_set = k_join_password_set;
}

}  // namespace kyubu::game
