// The pet primitives (docs/game-api.md, creature_combat_target; docs/events.md, creature.pet_built):
//  - creature_combat_target: who the game's combat AI would fight for a creature, worked out from the mapped fields, so it answers while the
//    creature is rooted (a rooted pet's AI step is held at zero and never picks);
//  - creature.pet_built: raised from a mid hook at cube::World::initCompanionEndSite, the tail every path of initCompanion passes once.
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "events.h"
#include "game.h"
#include "handles.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "pet.h"

#include "creature_kinds.h"
#include "symbols.h"
#include "world.h"

namespace kyubu::game {

namespace {

constexpr uintptr_t kFrameWorld = 0x14;            // [EBP - 0x14]: the World (initCompanionEndSite, mapping/cube-0x51EA955E/functions/world.toml)
constexpr uintptr_t kFrameOwnerLo = 8, kFrameOwnerHi = 0xC, kFrameReturn = 4;   // [EBP + 8], [EBP + 0xC]: the owner id; [EBP + 4]: the caller
constexpr uint32_t kHostilePet = 5;                // cube::HostileType PET
constexpr uint32_t kPetSlot = 12;                  // cube::CreatureData.equipment[12]
// initCompanionEndSite and the return addresses of the callers whose builds count (World::update's rebuild and new-companion calls; the
// taming feed's does not), file addresses of each 07-20 build. Compared as the distance from the site, since the exe is loaded at a random
// base. Server.exe's: initCompanion 0x522580, its three callers with the same bytes round them as Cube.exe's.
struct PetCallers { uintptr_t end_site, rebuild, made; };
constexpr PetCallers kCubeCallers = {0x5EEA1F, 0x60E6BD, 0x60E901};     // the taming feed returns to 0x617012
constexpr PetCallers kServerCallers = {0x5227FF, 0x53447D, 0x5346C1};   // the taming feed returns to 0x53CDD2
PetCallers g_callers = kCubeCallers;

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }

uintptr_t g_site_hook = 0;
uintptr_t g_range_hook = 0;
uintptr_t g_site = 0;

}  // namespace

bool pet_map_read(const std_map& m, std::vector<PetMapEntry>* out) {
    out->clear();
    const std_tree_node* head = m.head;
    if (!head || m.size == 0 || !head->parent || head->parent->isnil) return true;
    std::vector<const std_tree_node*> todo{head->parent};
    while (!todo.empty()) {
        const std_tree_node* node = todo.back();
        todo.pop_back();
        if (out->size() > m.size + 1024) return false;   // not a tree: stop
        const uint8_t* e = (const uint8_t*)node + sizeof(std_tree_node);
        PetMapEntry v;
        std::memcpy(&v.key, e, sizeof v.key);
        std::memcpy(&v.value, e + 8, sizeof v.value);
        out->push_back(v);
        if (node->left && !node->left->isnil) todo.push_back(node->left);
        if (node->right && !node->right->isnil) todo.push_back(node->right);
    }
    std::sort(out->begin(), out->end(), [](const PetMapEntry& a, const PetMapEntry& b) { return a.key < b.key; });
    return true;
}

// cube::CombatBehavior::update, the target part. A pet (hostile type 5) with its owner in the World fights what the owner has hit most
// (the first of the largest count, in key order; only a creature that is still in the World); anything else, or a pet whose owner is gone,
// fights the creature topThreat returns (the largest threat, a tie to the later key). 0 when none is in the World.
// A rider's pet (owner in the ride-pet ability) has no target in the game: not modelled until the riding task (7.x).
uint64_t pet_combat_target(cube_World* w, const cube_Creature* c) {
    std::vector<PetMapEntry> list;
    if (c->data.hostile_type == kHostilePet) {
        if (const cube_Creature* owner = creature_by_id(w, c->data.parent_owner)) {
            if (!pet_map_read(owner->hit_counts, &list)) return 0;
            uint64_t best = 0;
            float weight = 0;
            for (const PetMapEntry& e : list)
                if (e.value > weight && creature_by_id(w, e.key)) {
                    best = e.key;
                    weight = e.value;
                }
            return best;
        }
    }
    if (!pet_map_read(c->threat, &list) || list.empty()) return 0;
    const PetMapEntry* top = &list[0];
    for (const PetMapEntry& e : list)
        if (e.value >= top->value) top = &e;
    return creature_by_id(w, top->key) ? top->key : 0;
}

namespace {

KyubuResult KYUBU_CALL k_creature_combat_target(KyubuModHandle self, KyubuCreature c, int64_t* out) {
    if (out) *out = 0;
    GameCall g(self, Prim::pet_combat, "creature_combat_target");   // server side only (kSideRules): the side that runs the combat AI
    if (!g) return g.result();
    if (!out) return g.refuse(KY_E_INVALID_ARG, "out is NULL");
    if (!g.need(Prim::handles)) return g.result();
    const cube_Creature* cr = g.creature(c);
    if (!cr) return g.result();
    *out = (int64_t)pet_combat_target(g.world(), cr);
    return KY_OK;
}

}  // namespace

void pet_raise_built(cube_World* w, cube_Creature* pet, uint64_t owner_id) {
    if (!w || !pet) return;
    for (KyubuSide s : {KY_SIDE_SERVER}) {   // the server side only: it owns the pets
        if (!side_active(s) || side_world(s) != w) continue;
        KyubuPetBuiltData d = {};
        d.item.size = sizeof d.item;
        if (cube_Creature* owner = creature_by_id(w, owner_id)) {
            d.owner = handle_for(s, owner);
            const cube_ItemData& it = owner->data.equipment[kPetSlot];
            d.item.type = it.type;
            d.item.sub_type = it.sub_type;
            d.item.rarity = it.rarity;
            d.item.material = it.material;
            d.item.modifier = it.modifier;
            d.item.level = it.level;
        }
        d.creature = handle_for(s, pet);
        d.owner_id = (int64_t)owner_id;
        d.creature_id = (int64_t)pet->id;
        Events::get().emit("creature.pet_built", s, &d, sizeof d);
    }
}

void pet_on_end_site(KyubuCpuContext* ctx) {
    const uintptr_t ebp = ctx->ebp;
    const uintptr_t ret = rd<uintptr_t>(ebp + kFrameReturn);
    if (g_site && ret != g_site - g_callers.end_site + g_callers.rebuild && ret != g_site - g_callers.end_site + g_callers.made) return;   // the taming feed
    cube_World* w = rd<cube_World*>(ebp - kFrameWorld);
    const uint64_t owner = (uint64_t)rd<uint32_t>(ebp + kFrameOwnerLo) | ((uint64_t)rd<uint32_t>(ebp + kFrameOwnerHi) << 32);
    creature_kind_fit((cw_creature_appearance_for_type_fn)verified_symbol(CW_SYM_creature_appearance_for_type),
                      reinterpret_cast<cube_Creature*>(ctx->edi));   // before the event: a mod's writes stand
    pet_raise_built(w, reinterpret_cast<cube_Creature*>(ctx->edi), owner);
}

void install_pet_hooks() {
    if (g_site_hook) return;
    std::string why;
    if (!available(Prim::pet_combat, &why)) {
        KINFO("pet: creature.pet_built is off: %s", why.c_str());
        Events::get().set_unavailable("creature.pet_built", "pet_combat is unavailable: " + why);
        return;
    }
    const uintptr_t site = verified_symbol(CW_SYM_cube_World_initCompanionEndSite, &why);
    if (!site || Hooks::get().hook_mid("kyubu", site, KY_SIDE_SERVER, pet_on_end_site, &g_site_hook, &why) != KY_OK) {
        KERROR("pet: creature.pet_built is off: %s", why.c_str());
        Events::get().set_unavailable("creature.pet_built", "the pet hook failed: " + why);
        g_site_hook = 0;
        return;
    }
    g_site = site;
    g_callers = L().host.host == KY_HOST_SERVER ? kServerCallers : kCubeCallers;
    KINFO("pet: installed at %s", CW_SYM_cube_World_initCompanionEndSite);
}

// The game's server sends a player only the creatures within 200 blocks (players always), and the client drops every other: a
// companion left farther off, or fallen where its owner no longer is, leaves the owner's HUD, which single-player never does. At the
// site XMM1 is the creature's squared distance, ESI its node of the creature map and [EBP-0xB4] the creature of the player sent to.
void pet_on_range_site(KyubuCpuContext* ctx) {
    constexpr uintptr_t kNodeCreature = 0x18, kPlayerBelowEbp = 0xB4;
    constexpr uint8_t kHostilePet = 5;
    const cube_Creature* c = *reinterpret_cast<cube_Creature* const*>(uintptr_t(ctx->esi) + kNodeCreature);
    const cube_Creature* player = *reinterpret_cast<cube_Creature* const*>(uintptr_t(ctx->ebp) - kPlayerBelowEbp);
    if (!c || !player || c->data.hostile_type != kHostilePet || c->data.parent_owner != player->id) return;
    ctx->xmm[1].f32[0] = 0.0f;
}

void install_pet_range_hook() {
    if (g_range_hook || L().host.host != KY_HOST_SERVER) return;
    std::string why;
    const uintptr_t site = verified_symbol(CW_SYM_connection_visibility_range_site, &why);
    if (!site || Hooks::get().hook_mid("kyubu", site, KY_SIDE_SERVER, pet_on_range_site, &g_range_hook, &why) != KY_OK) {
        g_range_hook = 0;
        KERROR("companions: a player is not sent their own beyond 200 blocks, as in the game: %s", why.c_str());
        return;
    }
    KINFO("companions: a player is sent their own at any distance");
}

void remove_pet_hooks() {
    if (g_range_hook) Hooks::get().remove("kyubu", g_range_hook);
    g_range_hook = 0;
    if (g_site_hook) Hooks::get().remove("kyubu", g_site_hook);
    g_site_hook = 0;
    g_site = 0;
}

void fill_pet(KyubuApi& a) { a.creature_combat_target = k_creature_combat_target; }

}  // namespace kyubu::game
