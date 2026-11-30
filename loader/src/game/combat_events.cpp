// The combat events (docs/events.md, Combat; docs/game-api.md, creature_hit's KY_HIT_IGNORE_DEFENSE).
//
// cube::World::hitCreature computes a hit on the side that runs the attacker: dodge, block and mana shield first, then, with an
// attacker, the target's armor (resistance for a magic hit) times a factor from the attacker's piercing is taken off at one
// subtraction (cube::World::hitDefenseSite). The finished cube::Hit is copied into the step output's hit list, which the damage
// numbers are read from, at cube::World::hitListSite, and passed to cube::World::applyHit, which takes it from the hp. So:
//  - combat.hit_defense: the mid hook on the subtraction hands XMM1 to the handlers;
//  - combat.hit: the mid hook on the list site hands the Hit's damage and stun to the handlers, before the copy, so the number
//    shown follows;
//  - combat.hit_applied: the applyHit detour (every World that applies hits), and for a joined client, whose player's hits are
//    applied by cube::GameController::update instead, the mid hook on cube::GameController::receivedHitSite.
// The special paths of hitCreature (a blocked hit, an immune target, a mana shield's part) take no hp and raise no combat.hit.
#include "combat_events.h"

#include <cmath>
#include <cstddef>
#include <cstring>

#include "creature_flags.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "events.h"
#include "game.h"
#include "handles.h"
#include "hooks.h"
#include "loader.h"
#include "log.h"
#include "symbols.h"
#include "world.h"
#include "world_step.h"

namespace kyubu::game {

namespace {

constexpr uintptr_t kHitAtListSite = 0xC4;     // from ESP at hitListSite
constexpr uintptr_t kWorldAtHit = 0x34;        // from ESP at hitDefenseSite and hitListSite: hitCreature's World
constexpr uintptr_t kFrameTarget = 8, kFrameAttacker = 0xC, kFrameMagic = 0x30;   // from EBP in hitCreature

template <class T> T rd(uintptr_t a) { T v{}; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof v); return v; }

thread_local int t_in_event = 0;
KyubuId g_defense_hook = 0, g_list_hook = 0, g_apply_hook = 0, g_received_hook = 0;
ApplyHitFn g_next = nullptr;
bool g_forced_hooked = false;   // tests

// The side an event is raised on (once per hit): the server side where it is active, else the client side; KY_SIDE_NONE when `w`
// is not that side's World or nobody there listens.
KyubuSide listening_side(cube_World* w, const char* event) {
    const KyubuSide s = side_active(KY_SIDE_SERVER) ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    if (!w || !side_active(s) || side_world(s) != w) return KY_SIDE_NONE;
    return Events::get().has_subscribers(event, s) ? s : KY_SIDE_NONE;
}

void emit(const char* event, KyubuSide s, void* data, uint32_t size) {
    ++t_in_event;
    Events::get().emit(event, s, data, size);
    --t_in_event;
}

KyubuCombatHitData hit_data(cube_World* w, KyubuSide s, const cube_Hit* hit) {
    KyubuCombatHitData d = {};
    d.size = sizeof d;
    d.attacker_id = (int64_t)hit->entity_id;
    d.target_id = (int64_t)hit->target_id;
    d.damage = hit->damage;
    d.stun_ms = hit->stun_duration;
    cube_Creature* a = d.attacker_id ? creature_by_id(w, hit->entity_id) : nullptr;
    cube_Creature* t = creature_by_id(w, hit->target_id);
    d.attacker = a ? handle_for(s, a) : 0;
    d.target = t ? handle_for(s, t) : 0;
    return d;
}

void raise_applied(cube_World* w, const cube_Hit* hit) {
    const KyubuSide s = listening_side(w, "combat.hit_applied");
    if (s == KY_SIDE_NONE) return;
    KyubuCombatHitData d = hit_data(w, s, hit);   // a copy: a handler's writes are dropped
    emit("combat.hit_applied", s, &d, sizeof d);
}

}  // namespace

bool in_combat_event() { return t_in_event > 0; }
bool combat_defense_hooked() { return g_defense_hook != 0 || g_forced_hooked; }

void combat_on_defense_site(KyubuCpuContext* ctx) {
    cube_Creature* target = rd<cube_Creature*>(ctx->ebp + kFrameTarget);
    cube_Creature* attacker = rd<cube_Creature*>(ctx->ebp + kFrameAttacker);
    if (!target) return;
    if (step_hit_ignores_defense(target)) {   // creature_hit with KY_HIT_IGNORE_DEFENSE
        ctx->xmm[1].f32[0] = 0.0f;
        return;
    }
    const KyubuSide s = listening_side(rd<cube_World*>(ctx->esp + kWorldAtHit), "combat.hit_defense");
    if (s == KY_SIDE_NONE) return;
    KyubuHitDefenseData d = {};
    d.size = sizeof d;
    d.flags = rd<uint8_t>(ctx->ebp + kFrameMagic) ? KY_HIT_MAGIC : 0;
    d.target = handle_for(s, target);
    d.attacker = attacker ? handle_for(s, attacker) : 0;
    d.target_id = (int64_t)target->id;
    d.attacker_id = attacker ? (int64_t)attacker->id : 0;
    d.damage = ctx->xmm[0].f32[0];
    d.defense = ctx->xmm[1].f32[0];
    const float was = d.defense;
    emit("combat.hit_defense", s, &d, sizeof d);
    if (d.defense != was && std::isfinite(d.defense) && d.defense >= 0.0f) ctx->xmm[1].f32[0] = d.defense;
}

void combat_on_list_site(KyubuCpuContext* ctx) {
    cube_World* w = rd<cube_World*>(ctx->esp + kWorldAtHit);
    const KyubuSide s = listening_side(w, "combat.hit");
    if (s == KY_SIDE_NONE) return;
    cube_Hit* hit = reinterpret_cast<cube_Hit*>(ctx->esp + kHitAtListSite);
    KyubuCombatHitData d = hit_data(w, s, hit);
    d.flags = rd<uint8_t>(ctx->ebp + kFrameMagic) ? KY_HIT_MAGIC : 0;
    const float damage = d.damage;
    const int32_t stun = d.stun_ms;
    emit("combat.hit", s, &d, sizeof d);
    if (d.damage != damage && std::isfinite(d.damage)) hit->damage = d.damage;
    if (d.stun_ms != stun && d.stun_ms >= 0 && d.stun_ms <= KY_HIT_STUN_MAX) hit->stun_duration = d.stun_ms;
    // creature_set_flags' invulnerable cut has run before this: a handler's write does not undo it.
    if (hit->damage > 0.0f && (creature_flags_of(hit->target_id) & KY_CREATURE_INVULNERABLE)) hit->damage = 0.0f;
}

void __fastcall combat_apply_detour(cube_World* self, void* edx, const cube_Hit* hit, void* out, void* zones) {
    if (self && hit) raise_applied(self, hit);
    if (g_next) g_next(self, edx, hit, out, zones);
}

void combat_on_received_site(KyubuCpuContext* ctx) {
    const cube_Hit* hit = reinterpret_cast<const cube_Hit*>(ctx->esi);
    if (!hit || !side_active(KY_SIDE_CLIENT)) return;
    if (cube_World* w = side_world(KY_SIDE_CLIENT)) raise_applied(w, hit);
}

void set_combat_apply_next_for_test(ApplyHitFn next) { g_next = next; }
void set_combat_defense_hooked_for_test(bool hooked) { g_forced_hooked = hooked; }

void install_combat_event_hooks() {
    if (g_defense_hook || g_list_hook) return;
    const bool server = L().host.host == KY_HOST_SERVER;
    const KyubuSide side = server ? KY_SIDE_SERVER : KY_SIDE_CLIENT;
    std::string why;
    auto off = [&](const char* event, const char* prim, const std::string& reason) {
        KINFO("combat events: %s is off: %s", event, reason.c_str());
        Events::get().set_unavailable(event, std::string(prim) + " is unavailable: " + reason);
    };

    if (!available(Prim::hit_defense, &why)) off("combat.hit_defense", "hit_defense", why);
    else {
        const uintptr_t site = verified_symbol(CW_SYM_cube_World_hitDefenseSite, &why);
        if (!site || Hooks::get().hook_mid("kyubu", site, side, combat_on_defense_site, &g_defense_hook, &why) != KY_OK) {
            g_defense_hook = 0;
            off("combat.hit_defense", "hit_defense", why);
        } else
            KINFO("combat events: combat.hit_defense installed at %s", CW_SYM_cube_World_hitDefenseSite);
    }

    if (!available(Prim::hit_events, &why)) {
        off("combat.hit", "hit_events", why);
        off("combat.hit_applied", "hit_events", why);
        return;
    }
    const uintptr_t list = verified_symbol(CW_SYM_cube_World_hitListSite, &why);
    const uintptr_t apply = list ? verified_symbol(CW_SYM_cube_World_applyHit, &why) : 0;
    // Priority above server_hits' detour, which drops Server.exe's second push of a hit on a player: that hit is still reported.
    if (!list || !apply || Hooks::get().hook_mid("kyubu", list, side, combat_on_list_site, &g_list_hook, &why) != KY_OK ||
        Hooks::get().hook_function("kyubu", apply, (void*)&combat_apply_detour, kLoaderPriority + 1, (void**)&g_next, &g_apply_hook,
                                   &why) != KY_OK) {
        KERROR("combat events: combat.hit and combat.hit_applied are off: %s", why.c_str());
        if (g_list_hook) Hooks::get().remove("kyubu", g_list_hook);
        g_list_hook = g_apply_hook = 0;
        off("combat.hit", "hit_events", why);
        off("combat.hit_applied", "hit_events", why);
        return;
    }
    KINFO("combat events: combat.hit and combat.hit_applied installed at %s and %s", CW_SYM_cube_World_hitListSite,
          CW_SYM_cube_World_applyHit);

    if (server) return;   // Server.exe applies every hit through applyHit
    if (!available(Prim::hit_received, &why)) {
        KINFO("combat events: a joined client's received hits raise no combat.hit_applied: %s", why.c_str());
        return;
    }
    const uintptr_t received = verified_symbol(CW_SYM_cube_GameController_receivedHitSite, &why);
    if (!received || Hooks::get().hook_mid("kyubu", received, KY_SIDE_CLIENT, combat_on_received_site, &g_received_hook, &why) != KY_OK) {
        g_received_hook = 0;
        KERROR("combat events: a joined client's received hits raise no combat.hit_applied: %s", why.c_str());
        return;
    }
    KINFO("combat events: received hits installed at %s", CW_SYM_cube_GameController_receivedHitSite);
}

void remove_combat_event_hooks() {
    for (KyubuId* id : {&g_defense_hook, &g_list_hook, &g_apply_hook, &g_received_hook}) {
        if (*id) Hooks::get().remove("kyubu", *id);
        *id = 0;
    }
    for (const char* event : {"combat.hit_defense", "combat.hit", "combat.hit_applied"}) Events::get().set_unavailable(event, "");
    g_next = nullptr;
}

}  // namespace kyubu::game
