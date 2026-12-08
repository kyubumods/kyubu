// Riding: pet_ride_rule (riding.h; mapping/atlas/primitives.md, Riding; probe pet-ride-rule).
//
// The game's ride test is is_pet_race(race), called by the "[R] Ride" prompt, the riding step (false ends the ride) and the pet tooltip's
// "Ridable" line. The function is detoured: the game's answer stands when it is yes, and otherwise a mod's rule for the race may say yes. (A
// mid hook at the call sites was tried first: the hook framework refuses a displaced relative call, replay pet-ride-rule-0720 run 1.) The
// game's other conditions (the Pet Riding skill, the owner, hp) are untouched.
#include "riding.h"

#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>

#include "api.h"
#include "call.h"
#include "creature_kinds.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "handles.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "modmanager.h"
#include "symbols.h"
#include "world.h"

namespace kyubu::game {

namespace {

constexpr int32_t kRaceMin = 19, kRaceMax = 255;   // the entity types the game lists as pets start at 19

struct Rule {
    std::string mod;
    KyubuRideRuleFn fn = nullptr;
    void* user = nullptr;
};

std::mutex g_mu;
std::map<int32_t, Rule> g_rules;

KyubuId g_hook = 0;
bool g_installed = false;

bool find_rule(int32_t race, Rule* out) {
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_rules.find(race);
    if (it == g_rules.end() || !it->second.fn) return false;
    *out = it->second;
    return true;
}

// The local player's companion of `race`: the pet creature whose owner is the local player. Null when there is none.
cube_Creature* local_companion(cube_World* w, int32_t race) {
    const cube_Creature* me = w ? w->local_player : nullptr;
    if (!me) return nullptr;
    for (const auto& kv : world_creatures(w)) {
        cube_Creature* c = kv.second;
        if (c && c->data.hostile_type == cube_HostileType_PET && c->data.parent_owner == me->id && c->data.entity_type == (uint32_t)race) return c;
    }
    return nullptr;
}

cw_is_pet_race_fn g_is_pet_next = nullptr;

bool CW_CDECL is_pet_race_detour(int32_t race) { return ride_test(g_is_pet_next, race); }

KyubuResult KYUBU_CALL k_pet_ride_rule(KyubuModHandle self, int32_t entity_type, KyubuRideRuleFn fn, void* user) {
    clear_refusal();
    KyubuSide side = KY_SIDE_NONE;
    Mod* mod = ModManager::get().from_handle(self, &side);
    if (!mod || (side != KY_SIDE_CLIENT && side != KY_SIDE_SERVER)) return KY_E_INVALID_ARG;
    if (mod->state == ModState::Faulted) return KY_E_FAULTED;
    const char* name = "pet_ride_rule";
    if (!api_side_allowed(name, side))
        return note_refusal(mod, side, name, KY_E_SIDE, "pet_ride_rule is client-only: only the local player rides");
    std::string why;
    if (!available(Prim::pet_ride, &why))
        return note_refusal(mod, side, name, KY_E_UNAVAILABLE, "the ride rule is unavailable on this build: " + why);
    if (entity_type < kRaceMin || entity_type > kRaceMax)
        return note_refusal(mod, side, name, KY_E_INVALID_ARG, fmt("entity_type is %d, outside %d to %d", entity_type, kRaceMin, kRaceMax));
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_rules.find(entity_type);
    if (it != g_rules.end() && it->second.mod != mod->id)
        return note_refusal(mod, side, name, KY_E_CONFLICT, fmt("mod '%s' already holds the ride rule of type %d", it->second.mod.c_str(), entity_type));
    if (!fn) {
        if (it != g_rules.end()) g_rules.erase(it);
        return KY_OK;
    }
    g_rules[entity_type] = Rule{mod->id, fn, user};
    return KY_OK;
}

}  // namespace

bool ride_allows(int32_t race) {
    Rule rule;
    if (!find_rule(race, &rule)) return false;
    cube_World* w = side_world(KY_SIDE_CLIENT);
    cube_Creature* pet = local_companion(w, race);
    KyubuRideQuery q = {};
    q.size = sizeof q;
    q.race = race;
    q.pet_id = pet ? (int64_t)pet->id : 0;
    if (pet && available(Prim::handles, nullptr)) q.pet = handle_for(KY_SIDE_CLIENT, pet);
    return rule.fn(&q, rule.user) != 0;
}

bool ride_test(cw_is_pet_race_fn next, int32_t race) {
    if (next && next(race)) return true;
    const int32_t like = creature_kind_like(race);
    if (like >= 0 && next && next(like)) return true;
    return ride_allows(race);
}

bool ride_rule_exists(int32_t race) {
    Rule r;
    return find_rule(race, &r);
}

void riding_drop_mod(const std::string& mod_id) {
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto it = g_rules.begin(); it != g_rules.end();) it = it->second.mod == mod_id ? g_rules.erase(it) : std::next(it);
}

void riding_ensure_detour() {
    if (g_hook) return;
    std::string why;
    const uintptr_t at = verified_symbol(CW_SYM_is_pet_race, &why);
    if (!at || Hooks::get().hook_function("kyubu", at, (void*)&is_pet_race_detour, kLoaderPriority, (void**)&g_is_pet_next, &g_hook, &why) != KY_OK) {
        KERROR("riding: cannot detour %s: %s", CW_SYM_is_pet_race, why.c_str());
        g_hook = 0;
        return;
    }
    KINFO("riding: the ride rule is installed (%s)", CW_SYM_is_pet_race);
}

void install_riding_hooks() {
    if (g_installed) return;
    std::string why;
    if (available(Prim::pet_ride, &why)) {
        riding_ensure_detour();
    } else {
        KINFO("riding: pet_ride_rule is off: %s", why.c_str());
    }
    g_installed = true;
}

void remove_riding_hooks() {
    if (g_hook) Hooks::get().remove("kyubu", g_hook);
    g_hook = 0;
    g_installed = false;
    std::lock_guard<std::mutex> lock(g_mu);
    g_rules.clear();
}

void fill_riding(KyubuApi& a) {
    a.pet_ride_rule = k_pet_ride_rule;
}

}  // namespace kyubu::game
