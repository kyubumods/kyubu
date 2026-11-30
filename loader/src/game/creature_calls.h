// Creature calls: creature_stats_get, creature_is_enemy, creature_xp_add,
// creature_max_hp_rule and creature_name_tag_rule (docs/game-api.md).
#pragma once
#include <string>

#include "common.h"

#include "cubeworld/functions.h"
#include "cubeworld/types.h"

namespace kyubu::game {

// The bodies of the two hooks, public for the tests.
float max_hp_apply(cube_Creature* c, float hp);             // the mods' rules over the game's maximum health
void name_tag_on_site(KyubuCpuContext* ctx);                // cube::GameController::lookAtNameSite
void set_max_hp_next_for_test(cw_cube_Creature_maxHp_fn next);
float CW_FASTCALL max_hp_detour(cube_Creature* self, void* edx);

void creature_calls_drop_mod(const std::string& mod_id);     // a mod's rules end with it
void install_creature_call_hooks();                          // boot: each primitive that is available
void remove_creature_call_hooks();                           // tests

void fill_creature_calls(KyubuApi& a);

}  // namespace kyubu::game
