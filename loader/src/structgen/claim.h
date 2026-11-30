// Structure generation, placement mode "vanilla_dungeon".
//
// A vanilla_dungeon structure joins the dungeon pools of its biomes and takes over some of the game's own dungeon sites. The game
// marks them in the region's cells (cube::Region.cells, one cube::RegionCell per zone: kind, style, seed, level, rarity), before
// any of the region's zones is generated, so every zone can read its neighbours' cells. The loader leaves the cells as they are;
// this file only decides.
//
// The claim of the site in zone (zx, zy), from its cell, its biome and the registered vanilla_dungeon structures:
// 1. a cell of kind 3 only (an ordinary dungeon); kind 5, the large palace, is never claimed, nor any other kind;
// 2. the pool holds the game's own dungeon types there, one entry each (vanilla_weight), and every structure that lists the
//    cell's biome and whose level filter the cell passes, with its weight;
// 3. every unit of weight is a ticket: ticket i of an entry is a 64-bit value from (world seed, the entry's name, the zone, i), the
//    game's entries under the empty name. The highest ticket takes the site.
// So an entry's chance is its weight over the pool's; the order of registration does not matter; and a structure's tickets do not
// depend on the others, so adding one only moves sites to it. Integers only.
// The world seed, the zone, the cell and the biome are the same on both exes, so the answer is too.
//
// A claimed instance is anchored at the zone's centre column (zone * 256 + 128 on each axis), then the structure's terrain rule.
// growth.reach <= 383 (kClaimMaxReach, checked at load) keeps it within the dungeon zone and one zone on each side, so the claims
// that reach into a zone are found in the cells of that zone and its eight neighbours.
#pragma once
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

#include "structgen/placement.h"
#include "structgen/structure.h"

namespace kyubu::structgen {

inline constexpr uint8_t kCellDungeon = 3;   // cube::RegionCell.kind of an ordinary dungeon
inline constexpr uint8_t kCellPalace = 5;    // the large palace, never claimed

// A region cell, as cube::RegionCell holds it (and generateZone copies it into cube::Zone at +0x78).
struct DungeonCell {
    uint8_t kind = 0;
    uint8_t style = 0;
    int32_t seed = 0;
    int32_t level = 0;
    uint8_t rarity = 0;   // the dungeon's +N, 0 to 4
    uint8_t biome = kBiomeNormal;   // site_biome of the zone's centre column
    bool operator==(const DungeonCell&) const = default;
};

// The cell of zone (zx, zy). The loader reads the region's cells; the tests make them up.
using CellFn = std::function<DungeonCell(int32_t zx, int32_t zy)>;

// What the game says of a dungeon zone's centre column.
struct SiteClimate {
    bool ocean = false;        // cube::World::nearestRegionRecord's height is below 0: the game names the place "Ocean of ..."
    float firelands = 0.0f;    // cube::World::blendedFirelands
    float temperature = 0.5f;  // cube::World::blendedTemperature
};
inline constexpr float kLavaFirelands = 0.5f;    // above this the ground is fire lands
inline constexpr float kSnowTemperature = 0.3f;  // below this the ground takes snow
// The site's biome: ocean, then lava, then the hot biomes as the game's own style says them (temple jungle, pyramid desert: it
// chose them for a temperature above 0.8), then snow or normal.
uint8_t site_biome(uint8_t style, const SiteClimate& climate);

// The game's weight in a site's pool: the types it chooses between there. A temple or pyramid site had no choice (hot climates);
// elsewhere it draws one of castle, ruins, catacombs and palace.
uint32_t vanilla_weight(uint8_t style);
// Whether the structure is in the cell's pool: a vanilla_dungeon structure, a kind 3 cell, its biome and level allowed.
bool claim_filters_pass(const Structure& s, const DungeonCell& cell);
// Ticket i of the entry named `id` (empty: the game's) at zone (zx, zy).
uint64_t claim_ticket(uint64_t world_seed, std::string_view id, int32_t zx, int32_t zy, uint32_t i);
// The index in `structures` of the structure that takes the site in zone (zx, zy), or -1 when the game keeps it. Grid structures
// in the list are skipped.
int claim_site(const std::vector<const Structure*>& structures, uint64_t world_seed, int32_t zx, int32_t zy, const DungeonCell& cell);

// The site's area. The game keeps a dungeon's area as a round scenery record (kind 14) centred on the dungeon zone's centre column, the
// claim's anchor, radius 150 blocks. The area's quest belongs to it: the quest starts when a player comes inside the circle, and its
// tag shows while the record's influence (1 - d^2 / r^2)^2 at the player is above 0.1, so out to d = r * sqrt(1 - sqrt(0.1)), 0.827 r
// (cube::GameController::update). A claimed site's record is widened so that the structure's whole footprint, placement.area
// blocks from the anchor, is where the tag shows: r = area / 0.827. Never narrowed below the game's radius, and at most 640: the game
// keeps a record's centre at least 640 blocks inside its 8 x 8-zone square, the square whose record the tag reads.
inline constexpr double kClaimTagShown = 0.8269;      // sqrt(1 - sqrt(0.1)) = 0.82691, rounded down (a larger circle)
inline constexpr float kClaimAreaMaxRadius = 640.0f;

// The structure's footprint radius: placement.area, or else the corner of its reach square (reach x sqrt(2), rounded up).
int32_t claim_area(const Structure& s);
// The radius the claimed site's record takes, from the game's radius `vanilla`.
float claim_area_radius(const Structure& s, float vanilla);

// The anchor column of a claimed site in zone (zx, zy): its centre.
int32_t claim_anchor_x(int32_t zx);
int32_t claim_anchor_y(int32_t zy);

struct Claim {
    int32_t zx = 0, zy = 0;   // the dungeon zone
    int structure = -1;       // index in the list given
    int32_t x = 0, y = 0;     // the anchor column
    DungeonCell cell;         // its level and rarity go to the instance's spawns and loot
    bool operator==(const Claim&) const = default;
};

// The claimed instances whose area (instance_area of the anchor) overlaps zone (zx, zy), from the cells of the zone and its eight
// neighbours, by dungeon zone, y then x.
std::vector<Claim> claims_in_zone(const std::vector<const Structure*>& structures, uint64_t world_seed, int32_t zx, int32_t zy,
                                  const CellFn& cells);

}  // namespace kyubu::structgen
