// The pet primitives: creature_combat_target and the creature.pet_built event.
#pragma once
#include <cstdint>
#include <vector>

#include "common.h"

struct cube_World;
struct cube_Creature;
struct std_map;

namespace kyubu::game {

// One entry of the game's std::map<uint64_t, float> (a creature's threat and hit_counts): key at the node's +0x10, value at +0x18.
struct PetMapEntry {
    uint64_t key;
    float value;
};
// The entries of such a map in key order; false when the walk is not a tree.
bool pet_map_read(const std_map& m, std::vector<PetMapEntry>* out);
// The id the game's combat AI targets for `c` in `w`, 0 for none.
uint64_t pet_combat_target(cube_World* w, const cube_Creature* c);
// Raises creature.pet_built for a companion the game built or rebuilt for `owner_id` (the mid hook's body, and a test's way in).
void pet_raise_built(cube_World* w, cube_Creature* pet, uint64_t owner_id);
// The mid hook on cube::World::initCompanionEndSite.
void pet_on_end_site(KyubuCpuContext* ctx);

// The mid hook on Server.exe's connection_visibility_range_site: a player's own companion is sent at any distance.
void pet_on_range_site(KyubuCpuContext* ctx);

void install_pet_hooks();        // boot, when pet_combat is available; says why in the log when not
void install_pet_range_hook();   // boot, Server.exe only; off with a log line when its site is not found
void remove_pet_hooks();         // tests

void fill_pet(KyubuApi& a);  // creature_combat_target

}  // namespace kyubu::game
