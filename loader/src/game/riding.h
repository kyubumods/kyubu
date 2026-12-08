// Riding (docs/game-api.md, pet_ride_rule): a mod's answer to "may the local player ride this pet?", added to the
// game's is_pet_race test, which the "[R] Ride" prompt, the riding step and the pet tooltip's "Ridable" line all call. The function itself is
// detoured (a mid hook cannot sit on its call sites: a displaced call is a relative transfer, which the hook framework refuses).
#pragma once
#include <cstdint>
#include <string>

#include "common.h"
#include "cubeworld/functions.h"

struct cube_World;

namespace kyubu::game {

// The game's is_pet_race test, detoured: true when the game says so, else when a mod's rule for the race says yes (the body, public for the
// tests). The rule is told the local player's companion of that race, found by its owner: the test is also called for the tooltip's
// "Ridable" line, which has no creature of its own.
bool ride_allows(int32_t race);

// The detour's body, public for the tests; `next` is the game's function (null before the detour is in). A creature kind rides as
// the race it is `like`.
bool ride_test(cw_is_pet_race_fn next, int32_t race);

// The state the detour reads, for the tests and the report.
bool ride_rule_exists(int32_t race);

// A mod's rules end with it (its Lua side was reloaded).
void riding_drop_mod(const std::string& mod_id);

void install_riding_hooks();   // boot: the sites of each primitive that is available; says why in the log when not
// The is_pet_race detour alone, when the build maps it and it is not in yet: Server.exe needs it for the creature kinds' `like`.
void riding_ensure_detour();
void remove_riding_hooks();    // tests

void fill_riding(KyubuApi& a);   // pet_ride_rule

}  // namespace kyubu::game
