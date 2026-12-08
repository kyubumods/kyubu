// The worldgen primitive: the worldgen.zone event, once per generated zone on both
// exes, raised from a mid hook at cube::World::zoneGeneratedSite on the zone thread, and the phase rule of the worldgen calls.
#pragma once
#include "common.h"

#include <map>
#include <string>

struct cube_World;
struct cube_Zone;
struct cube_ZoneObject;
struct cube_Plant;
struct cube_Spawn;
struct cube_AppearanceData;
struct std_vector;
struct std_list;

namespace kyubu::structgen {
struct SiteClimate;
}

struct cube_ItemData;

namespace kyubu::game {

// The zone being generated on this thread while worldgen.zone runs, or null (any other thread, or outside the event).
struct WorldgenZone {
    cube_World* world = nullptr;
    cube_Zone* zone = nullptr;
    int32_t zone_x = 0, zone_y = 0;
    int32_t seed = 0;
    KyubuSide side = KY_SIDE_NONE;
    // Per mod id: the writes its worldgen calls left out (outside the zone or the z range). Logged once after the handlers.
    mutable std::map<std::string, uint32_t> clipped;
    // How many spawns worldgen_spawn_add put into this zone (their ids count down from the top of the zone's 256).
    mutable uint32_t mod_spawns = 0;
};
const WorldgenZone* worldgen_zone();
// Whether this thread is inside worldgen.zone: the worldgen calls need it (KY_E_PHASE without), every other game call is refused
// with KY_E_PHASE inside it (WorldAccess).
bool in_worldgen();

// The side worldgen.zone is raised on: the server side when it is active (Server.exe, single-player Cube.exe), else the client side
// (a joined Cube.exe, which generates its zones itself). One side only, so a mod's handler runs once per zone.
KyubuSide worldgen_side();

// The mid hook's body, and a test's way in: raises worldgen.zone for `zone` of `world` with this thread marked as inside it.
void worldgen_raise(cube_World* world, cube_Zone* zone);
// Tests: runs fn as if inside worldgen.zone for `zone` (what a worldgen call sees), without raising the event.
void worldgen_scope_for_test(cube_World* world, cube_Zone* zone, const std::function<void()>& fn);

// Tests: the block write the worldgen calls make instead of the game's cube::World::setBlock (null: the game's again).
using WorldgenSetBlockFn = void (*)(cube_World* world, int32_t x, int32_t y, int32_t z, const struct cube_Block* block, cube_Zone* zone);
void worldgen_set_block_for_test(WorldgenSetBlockFn fn);

// Tests: the game functions worldgen_object_add, worldgen_light_add and worldgen_spawn_add call instead of the build's (each null:
// the game's). The push_backs append a copy to the zone's vector or list, as the game's do.
struct WorldgenListFns {
    cube_ZoneObject* (*object_ctor)(cube_ZoneObject* o) = nullptr;
    void (*object_push)(std_vector* v, const cube_ZoneObject* o) = nullptr;
    void (*plant_push)(std_list* l, const cube_Plant* p) = nullptr;
    void* (*alloc)(uint32_t size) = nullptr;
    void (*release)(void* p) = nullptr;   // frees a plant node worldgen_plants_remove unlinked (the game's operator delete)
    cube_Spawn* (*spawn_ctor)(cube_Spawn* s) = nullptr;
    void (*pointer_push)(std_vector* v, const void* value) = nullptr;
    void (*look)(uint32_t* entity_type, cube_AppearanceData* appearance, const void* style) = nullptr;
    void (*equip)(cube_World* world, cube_Spawn* s, int32_t flag) = nullptr;
    void (*generate)(cube_World* world, cube_ItemData* out, int16_t level, uint8_t rarity) = nullptr;
    void (*stock)(void* inventory, cube_ItemData* item) = nullptr;
};
void worldgen_list_fns_for_test(const WorldgenListFns* fns);   // null: the game's again

// Tests: the terrain height worldgen_ground_height reads with KY_GROUND_TERRAIN instead of cube::World::terrainHeight (null: the
// game's again).
using WorldgenTerrainFn = float (*)(cube_World* world, int32_t x, int32_t y);
void worldgen_terrain_fn_for_test(WorldgenTerrainFn fn);

// The terrain ground of column x, y (floor(cube::World::terrainHeight) + 1, as worldgen_ground_height with KY_GROUND_TERRAIN), for
// any column of a loaded region, on a thread that may walk the regions (the zone thread, or one that holds the World's lock).
// KY_E_NOT_FOUND when the region is not loaded or out of range; KY_E_UNAVAILABLE, with `why`, when the game's function is not there.
KyubuResult worldgen_terrain_z(cube_World* w, int32_t x, int32_t y, int32_t* z, std::string* why = nullptr);
// The same column's cube::World::terrainHeight as the game returns it (blocks, a float), with the same rules.
KyubuResult worldgen_terrain_height(cube_World* w, int32_t x, int32_t y, float* h, std::string* why = nullptr);

// With the dev option zone_capture set, writes the zone of this thread's worldgen.zone, as the game
// made it, to a capture file (structgen/zonecap.h). worldgen_raise calls it before the mods' structures. Nothing when off.
void zone_capture_zone(bool built);   // built: after the structures, <seed>_<x>_<y>.built.kzone
// The map cell and scenery record of zone (zone_x, zone_y), as worldgen_site gives them (out->size kept), for any zone of a loaded
// region. False when the region is not loaded.
bool worldgen_zone_site(const cube_World* w, int32_t zone_x, int32_t zone_y, KyubuWorldgenSite* out);

// The climate at the centre column of zone (zone_x, zone_y) (structgen::site_biome), from the game's own functions. False when
// the climate records round it are not all made (the game would answer with defaults) or a function is not there. Records last
// as long as the World, so a region that was loaded once still answers.
bool worldgen_zone_climate(cube_World* w, int32_t zone_x, int32_t zone_y, structgen::SiteClimate* out);
// Tests: the climate instead of the game's (null: the game's again).
using WorldgenClimateFn = bool (*)(cube_World* world, int32_t zone_x, int32_t zone_y, structgen::SiteClimate* out);
void worldgen_climate_fn_for_test(WorldgenClimateFn fn);

// The loader's own block writes into the zone of this thread's worldgen.zone (structures): the game's setBlock with the zone, not
// clipped (the caller keeps to the zone's columns and the z range). worldgen_write_ready says why it cannot write.
bool worldgen_write_ready(std::string* why);
void worldgen_write_block(int32_t x, int32_t y, int32_t z, const KyubuBlock& b);
// Cells z0 to z1 - 1 of column (x, y), all of block b: the same result as worldgen_write_block on each in order of z.
void worldgen_write_run(int32_t x, int32_t y, int32_t z0, int32_t z1, const KyubuBlock& b);

void install_worldgen_hook();   // boot, when worldgen is available; says why in the log when not
void remove_worldgen_hook();    // tests

}  // namespace kyubu::game
