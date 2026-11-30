// The combat events (docs/events.md, Combat): combat.hit_defense (primitive hit_defense), combat.hit and combat.hit_applied
// (hit_events; a joined client's received hits need hit_received too).
#pragma once
#include "common.h"

#include "server_hits.h"

struct cube_World;
struct cube_Hit;

namespace kyubu::game {

// The mid hook on cube::World::hitDefenseSite: XMM0 the damage, XMM1 what is about to be taken off it, [EBP+8] the target,
// [EBP+0xC] the attacker, [EBP+0x30] the magic flag, [ESP+0x34] the World.
void combat_on_defense_site(KyubuCpuContext* ctx);
// The mid hook on cube::World::hitListSite: the cube::Hit at ESP+0xC4, before it is copied into the hit list and applied. Runs
// after world_step has written creature_hit's stun and direction there.
void combat_on_list_site(KyubuCpuContext* ctx);
// The detour of cube::World::applyHit.
void __fastcall combat_apply_detour(cube_World* self, void* edx, const cube_Hit* hit, void* out, void* zones);
// The mid hook on cube::GameController::receivedHitSite (a joined client, a hit on its own player; ESI the cube::Hit).
void combat_on_received_site(KyubuCpuContext* ctx);

// True while a handler of one of the combat events runs on this thread (creature_hit is refused then).
bool in_combat_event();
// Whether the defense site is hooked (creature_hit's KY_HIT_IGNORE_DEFENSE needs it).
bool combat_defense_hooked();

void install_combat_event_hooks();   // boot, after install_world_step_hooks; says why in the log when off
void remove_combat_event_hooks();    // tests

void set_combat_apply_next_for_test(ApplyHitFn next);
void set_combat_defense_hooked_for_test(bool hooked);

}  // namespace kyubu::game
