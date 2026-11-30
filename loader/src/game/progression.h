// Progression, items and the server (docs/events.md; docs/game-api.md): the character events (primitive character_events),
// sim.xp_reward (xp_rewards, xp_payout), item.generate (item_generate_events), worldgen.creature_level and worldgen.area_level
// (worldgen_levels), item.use and the item rules (item_rules), the known formulas (recipes) and net.player_update
// (player_update).
#pragma once
#include "common.h"

struct cube_Creature;
struct cube_ItemData;

namespace kyubu::game {

void install_progression_hooks();   // boot; says why in the log when something is off
void remove_progression_hooks();    // tests
void progression_drop_mod(const std::string& mod_id);   // a mod's rules and plus levels end with it
void fill_progression(KyubuApi& a);

// The mid hooks. Registers and stack slots as the mapping's notes of each site give them.
void progression_on_kill_xp(KyubuCpuContext* ctx);          // cube::World::killXpSite
void progression_on_reward_item(KyubuCpuContext* ctx);      // cube::World::questQuantitySite
void progression_on_reward_paid(KyubuCpuContext* ctx);      // cube::GameController::itemXpSite
void progression_on_area_level(KyubuCpuContext* ctx);       // cube::World::regionAreaLevelSite
void progression_on_player_update(KyubuCpuContext* ctx);    // creature_update_level_site
void progression_on_use_level(KyubuCpuContext* ctx);        // quickUseLevelSite, ringUseLevelSite (EAX the stack, ESI the player)
void progression_on_list_level(KyubuCpuContext* ctx);       // usableListLevelSite (EAX+EDX the stack, EBX the player)

// The raising halves of the detours, for the tests.
void progression_creature_levels(uint32_t entity_type, int32_t* min_level, int32_t* max_level);
void progression_item_generate(uint32_t source, int16_t* level, uint8_t* rarity, int32_t category);
int32_t progression_equip_answer(cube_Creature* creature, cube_ItemData* item);

}  // namespace kyubu::game
