// The terrain queries of worldgen.zone (docs/game-api.md, worldgen):
// worldgen_ground_height and worldgen_site. Atlas world.md, World generation, has the terrain function and the site kinds.
//
// Same rules as the block calls (worldgen_blocks.cpp): the event's zone, the event's side, no lock.
//
// The ground. Without flags it is read from the zone's own columns as the game left them at the site: the highest block whose kind is
// neither air nor water, or the one under the column's first stored block (the game's static rock) when none is. With
// KY_GROUND_TERRAIN it is cube::World::terrainHeight with no zone, floor(height) + 1: probe worldgen-site-0720 found a plain column's
// top (base_z + size) at floor(height) + 2 on 100 columns, and the same height with the zone and without. That function reads the
// seed's noise and the records of the regions around the column, and the region's slot is what tells a loaded region; a column whose
// region slot is empty is refused, since the answer would change once the region is made. The zone thread is the one that fills and
// clears region slots, so the walk needs no lock here (as world_block's notes say for the other threads, which take it).
//
// The site. The zone's map cell is cube::Region.cells[(zone_x % 64) * 64 + zone_y % 64], the one generateZone copies into the zone
// and tests for its dungeon generators (kind 3, and 5 for the palace); the scenery record is cube::Region.records[(zone_x / 8 % 8)
// * 8 + zone_y / 8 % 8], whose kind 1 or 5 makes generateZone call generateHouse. A dungeon cell a mod structure claimed
// (structures.h, vanilla_dungeon) is reported by worldgen_site as KY_SITE_STRUCTURE with the structure's name, not KY_SITE_DUNGEON.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <string>

#include "call.h"
#include "cubeworld/functions.h"
#include "cubeworld/types.h"
#include "game.h"
#include "structgen/claim.h"
#include "structures.h"
#include "symbols.h"
#include "worldgen.h"

namespace kyubu::game {

namespace {

constexpr int32_t kZoneSide = 256;
constexpr int32_t kRegions = 1024;           // region slots per axis
constexpr int32_t kZonesPerRegion = 64;      // zone slots per axis in a region
constexpr int32_t kZonesPerRecord = 8;       // zones per axis of a scenery record
constexpr int32_t kRecordsPerRegion = kZonesPerRegion / kZonesPerRecord;
constexpr int32_t kLimit = kRegions * kZonesPerRegion * kZoneSide;   // block columns per axis
constexpr uint8_t kKindMask = KY_BLOCK_KIND_MASK;
constexpr uint8_t kKindTrunk = 7, kKindLeaves = 8;   // the game's tree blocks
constexpr uint8_t kCellDungeon = 3, kCellPalace = 5;
constexpr uint32_t kRecordSettlement = 1, kRecordRuins = 5;
constexpr size_t kClimateHeight = 0x18;   // int32 in a climate record (cube::World::generateRegionRecord)

WorldgenTerrainFn g_test_height = nullptr;
WorldgenClimateFn g_test_climate = nullptr;

bool solid(const cube_Block& b) {
    const uint8_t kind = b.type & kKindMask;
    return kind != KY_BLOCK_AIR && kind != KY_BLOCK_WATER;
}

const cube_Region* region_of_zone(const cube_World* w, int32_t zx, int32_t zy) {
    if (!w || zx < 0 || zy < 0 || zx >= kRegions * kZonesPerRegion || zy >= kRegions * kZonesPerRegion) return nullptr;
    return w->regions[(zx / kZonesPerRegion) * kRegions + zy / kZonesPerRegion];
}

KyubuResult KYUBU_CALL k_worldgen_ground_height(KyubuModHandle self, int32_t x, int32_t y, uint32_t flags, int32_t* z) {
    GameCall g(self, Prim::worldgen_terrain, "worldgen_ground_height");
    if (!g) return g.result();
    if (!z) return g.refuse(KY_E_INVALID_ARG, "z is NULL");
    if (flags & ~(KY_GROUND_TERRAIN | KY_GROUND_BELOW | KY_GROUND_NO_TREES)) return g.refuse(KY_E_INVALID_ARG, "unknown flag");
    if ((flags & KY_GROUND_TERRAIN) && flags != KY_GROUND_TERRAIN)
        return g.refuse(KY_E_INVALID_ARG, "KY_GROUND_TERRAIN takes no other flag");
    const WorldgenZone* zn = worldgen_zone();
    if (flags & KY_GROUND_TERRAIN) {
        std::string why;
        const KyubuResult r = worldgen_terrain_z(zn->world, x, y, z, &why);
        if (r == KY_E_UNAVAILABLE) return g.refuse(r, why);
        return r;
    }
    const int64_t x0 = int64_t(zn->zone_x) * kZoneSide, y0 = int64_t(zn->zone_y) * kZoneSide;
    if (x < x0 || x >= x0 + kZoneSide || y < y0 || y >= y0 + kZoneSide || !zn->zone->fields) return KY_E_NOT_FOUND;
    const cube_Field& f = zn->zone->fields[(y % kZoneSide) * kZoneSide + x % kZoneSide];
    const bool below = flags & KY_GROUND_BELOW, no_trees = flags & KY_GROUND_NO_TREES;
    const int64_t from = below ? *z : int64_t(INT32_MAX);
    int64_t top = int64_t(f.base_z) - 1;   // under the column the game answers solid rock
    if (f.blocks)
        for (int64_t i = std::min<int64_t>(f.size - 1, from - f.base_z); i >= 0; --i) {
            const cube_Block& b = f.blocks[i];
            const uint8_t kind = b.type & kKindMask;
            if (solid(b) && !(no_trees && (kind == kKindTrunk || kind == kKindLeaves))) {
                top = f.base_z + i;
                break;
            }
        }
    *z = int32_t(std::min(top, from));   // a search starting under the column answers where it started
    return KY_OK;
}

KyubuResult KYUBU_CALL k_worldgen_site(KyubuModHandle self, KyubuWorldgenSite* out) {
    GameCall g(self, Prim::worldgen_site, "worldgen_site");
    if (!g) return g.result();
    if (!out || out->size < sizeof(KyubuWorldgenSite)) return g.refuse(KY_E_INVALID_ARG, "out is NULL or short");
    const WorldgenZone* zn = worldgen_zone();
    // generateZone has read this zone's region; the refusal is kept for a test's world
    if (!worldgen_zone_site(zn->world, zn->zone_x, zn->zone_y, out)) return KY_E_NOT_FOUND;
    // a dungeon a mod structure claimed (placement vanilla_dungeon) is reported as that structure: the game did not build it
    if (out->flags & KY_SITE_DUNGEON)
        if (const StructureEntry* e = structures_claimed(zn->world, zn->zone_x, zn->zone_y)) {
            out->flags = (out->flags & ~KY_SITE_DUNGEON) | KY_SITE_STRUCTURE;
            out->structure = e->id.c_str();
        }
    return KY_OK;
}

}  // namespace

KyubuResult worldgen_terrain_height(cube_World* w, int32_t x, int32_t y, float* h, std::string* why) {
    if (x < 0 || y < 0 || x >= kLimit || y >= kLimit) return KY_E_NOT_FOUND;
    if (!region_of_zone(w, x / kZoneSide, y / kZoneSide)) return KY_E_NOT_FOUND;
    if (g_test_height) {
        *h = g_test_height(w, x, y);
    } else {
        std::string err;
        auto fn = (cw_cube_World_terrainHeight_fn)verified_symbol(CW_SYM_cube_World_terrainHeight, &err);
        if (!fn) {
            if (why) *why = std::string(CW_SYM_cube_World_terrainHeight) + ": " + err;
            return KY_E_UNAVAILABLE;
        }
        *h = fn(w, nullptr, x, y, nullptr);
    }
    return std::isfinite(*h) ? KY_OK : KY_E_NOT_FOUND;
}

KyubuResult worldgen_terrain_z(cube_World* w, int32_t x, int32_t y, int32_t* z, std::string* why) {
    float h;
    const KyubuResult r = worldgen_terrain_height(w, x, y, &h, why);
    if (r != KY_OK) return r;
    *z = int32_t(std::floor(h)) + 1;
    return KY_OK;
}

void worldgen_climate_fn_for_test(WorldgenClimateFn fn) { g_test_climate = fn; }

bool worldgen_zone_climate(cube_World* w, int32_t zone_x, int32_t zone_y, structgen::SiteClimate* out) {
    if (!w || zone_x < 0 || zone_y < 0 || zone_x >= kRegions * kZonesPerRegion || zone_y >= kRegions * kZonesPerRegion) return false;
    if (g_test_climate) return g_test_climate(w, zone_x, zone_y, out);
    const auto nearest = (cw_cube_World_nearestRegionRecord_fn)verified_symbol(CW_SYM_cube_World_nearestRegionRecord, nullptr);
    const auto fire = (cw_cube_World_blendedFirelands_fn)verified_symbol(CW_SYM_cube_World_blendedFirelands, nullptr);
    const auto temperature =
        (cw_cube_World_blendedTemperature_fn)verified_symbol(CW_SYM_cube_World_blendedTemperature, nullptr);
    if (!nearest || !fire || !temperature) return false;
    const int32_t x = zone_x * kZoneSide + kZoneSide / 2, y = zone_y * kZoneSide + kZoneSide / 2;
    const int32_t rx = zone_x / kZonesPerRegion, ry = zone_y / kZonesPerRegion;
    // the functions read the 3 x 3 records round the column's region
    for (int32_t i = rx - 1; i <= rx + 1; ++i)
        for (int32_t j = ry - 1; j <= ry + 1; ++j)
            if (i < 0 || j < 0 || i >= kRegions || j >= kRegions || !w->climate_records[i * kRegions + j]) return false;
    const auto* record = static_cast<const uint8_t*>(nearest(w, nullptr, x, y));
    if (!record) return false;
    int32_t height;
    std::memcpy(&height, record + kClimateHeight, sizeof height);
    out->ocean = height < 0;
    out->firelands = fire(w, nullptr, x, y);
    out->temperature = temperature(w, nullptr, x, y);
    return std::isfinite(out->firelands) && std::isfinite(out->temperature);
}

bool worldgen_zone_site(const cube_World* w, int32_t zone_x, int32_t zone_y, KyubuWorldgenSite* out) {
    const cube_Region* r = region_of_zone(w, zone_x, zone_y);
    if (!r) return false;
    const cube_RegionCell& c = r->cells[(zone_x % kZonesPerRegion) * kZonesPerRegion + zone_y % kZonesPerRegion];
    const cube_MissionData& m =
        r->records[(zone_x / kZonesPerRecord % kRecordsPerRegion) * kRecordsPerRegion + zone_y / kZonesPerRecord % kRecordsPerRegion];
    const uint32_t size = out->size;
    *out = KyubuWorldgenSite{};
    out->size = size;
    out->cell_kind = c.kind;
    out->cell_style = c.style;
    out->cell_power = c.rarity;
    out->cell_level = c.level;
    out->record_kind = uint8_t(m.place_category_id > 0xFF ? 0xFF : m.place_category_id);
    if (c.kind == kCellDungeon) out->flags |= KY_SITE_DUNGEON;
    if (c.kind == kCellPalace) out->flags |= KY_SITE_PALACE;
    if (m.place_category_id == kRecordSettlement) out->flags |= KY_SITE_SETTLEMENT;
    if (m.place_category_id == kRecordRuins) out->flags |= KY_SITE_RUINS;
    return true;
}

void worldgen_terrain_fn_for_test(WorldgenTerrainFn fn) { g_test_height = fn; }

void fill_worldgen_terrain(KyubuApi& a) {
    a.worldgen_ground_height = k_worldgen_ground_height;
    a.worldgen_site = k_worldgen_site;
}

}  // namespace kyubu::game
