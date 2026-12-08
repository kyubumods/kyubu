// Creature kinds (docs/game-api.md, "Creature kinds"): creature types of the mods' own, declared by [[creature_kind]] in mod.toml.
//
// Each kind has a type number from 156 to 255, kept in the "kyubu:creature_kinds" registry: numbered by mod id then kind id, saved in
// the world's id map, and sent by a server to each client that connects. The game replicates a creature's type with the creature, so
// the number says what it is on both ends. The game reads a number above 155 as its default; the traits a kind takes from a vanilla
// race (`like`) are answered here by detours of the functions that key them on the type.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "common.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"

namespace kyubu::game {

inline constexpr uint32_t kKindFirst = 156, kKindLast = 255;
inline constexpr const char* kKindRegistry = "kyubu:creature_kinds";
inline constexpr const char* kKindChannel = "kyubu:creature_kinds";   // the loader's own: the server's numbers

struct CreatureKind {
    std::string id;     // "<mod id>:<kind id>"
    std::string mod;
    std::string name;   // 1 to 15 characters
    std::string body;
    int32_t like = -1;
    float size[3] = {0, 0, 0};
    uint32_t number = 0;   // in this world; 0 for none
    float scale = 1;       // the body's blocks a voxel
    std::string clip;      // its clip before the mod plays one; empty for "idle", or the first
};

// Boot, before the registries freeze: the kinds of every loaded mod.
void creature_kinds_declare();
// Boot, after post_register: a mod whose kind cannot load (no number, no body of that name, a model id of the body that is not
// registered) is refused, as is a mod that depends on it. True when a mod was refused: the caller sets the join gate again.
bool creature_kinds_resolve();

// The registry's numbers changed (the freeze, a world's id map, a server's table): reads them again.
void creature_kinds_renumbered();
// The numbers of a world that has no id map. A world is entered or a server joined: call before its own numbers are applied.
void creature_kinds_reset_numbers();

bool creature_kind_find(const std::string& id, CreatureKind* out);
bool creature_kind_by_number(uint32_t number, CreatureKind* out);
std::vector<CreatureKind> creature_kind_all();   // by id
// The vanilla race whose traits type `race` takes; -1 when it is not a kind or the kind names none.
int32_t creature_kind_like(int32_t race);

// The server's numbers as a channel payload ("id=number" lines); empty when no kind is registered. creature_kinds_apply_table is the
// client's side of it; a line that is not understood is ignored.
std::vector<uint8_t> creature_kinds_table();
void creature_kinds_apply_table(const std::vector<uint8_t>& table);

// Writes into a creature of a kind what its look gives: the kind's box, its name when it has none, and with `like` the combat flags
// of that type. For a spawn, and for a companion the game rebuilt from its item (its appearance is the game's again). `look` is the
// game's creature_appearance_for_type; any other creature is left alone.
void creature_kind_fit(cw_creature_appearance_for_type_fn look, cube_Creature* c);

// The detour bodies, public for the tests; `next` is the game's function.
bool creature_kind_is_giant(cw_is_giant_creature_fn next, cube_Creature* c);
cube_FloatVector3* creature_kind_rider_offset(cw_rider_offset_fn next, cube_FloatVector3* out, int32_t race);
// std::wstring creatureKey(race): writes the kind's name into `out` (the game's allocator for a name longer than 7) and returns it;
// null when `race` is not a kind, with `out` untouched.
std_wstring* creature_kind_key(cw_operator_new_fn alloc, std_wstring* out, int32_t race);

void install_creature_kind_hooks();   // when a kind is registered and the primitive is available; says why in the log when not
void remove_creature_kind_hooks();    // tests
void creature_kinds_clear();          // tests
void creature_kind_add_for_test(const CreatureKind& k);   // tests: a kind with its number, with no mod or registry behind it

void fill_creature_kinds(KyubuApi& a);   // creature_kind_of, creature_kind_list

}  // namespace kyubu::game
