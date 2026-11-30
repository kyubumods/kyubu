// Structure generation, placement in the world, mode "grid". The mode
// "vanilla_dungeon" is in claim.h.
//
// The world is cut into squares of `placement.spacing` zones (a zone is 256 by 256 block columns). Each square holds at most one
// instance of a structure. Its anchor column is drawn from a generator seeded by the world seed, the structure id and the square,
// so every zone that asks finds the same anchor, in any order, on every build. The draws, always all three in this order:
// 1. the chance (placement.chance): failed, the square is empty;
// 2. the anchor x, then 3. the anchor y, uniform over the square's columns, inset by the structure's extent on each side when the
//    square is wider than twice the extent (then two instances of one structure never overlap); otherwise over the whole square.
// The anchor is then rejected, in this order, when:
// - its zone holds a game site (a dungeon or a settlement; `SiteFn`, the loader gives the game's);
// - under water is not allowed and the ground at the anchor is below sea level (water fills air at z <= kSeaLevel, so a column
//   whose top solid block is under 0 is covered by it);
// - `placement.height` is given and the ground at the anchor lies outside it (both ends included);
// - `placement.slope` is given and the ground under the start piece varies by more than it. The start piece's turn is drawn
//   later, so the footprint is the square of side max(size x, size y) placed as the grower places the start (it holds both turns);
//   it is sampled on a grid of at most 9 by 9 columns, its edges included;
// - `placement.rise` is given and the ground round the start piece rises more than `rise` above the ground at the anchor (the
//   start piece's floor under rule surface): the same footprint widened by rise_margin() columns on each side (terrain.clear, at
//   least 2), sampled the same way. Then a clearing (terrain.h) cuts at most `rise` blocks into a slope, and a door does not open
//   onto a wall of ground.
//
// The extent is growth.reach: the grower keeps every piece within reach columns of the anchor, so an instance covers at most the
// columns [anchor - reach, anchor + reach] on each axis. A custom generator is not held to it (build.h); a layout that leaves it
// could be missed by a zone it reaches into, so the loader refuses such a layout (layout_within_extent).
// Terrain carves and foundations stay inside their pieces' columns; the clearing (terrain.clear) reaches half the start piece's
// longer side plus `clear` from the anchor, at most growth.reach (checked at load).
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "structgen/layout.h"
#include "structgen/structure.h"
#include "structgen/terrain.h"

namespace kyubu::structgen {

inline constexpr int32_t kZoneBlocks = 256;
// The highest z that holds water where nothing is stored (the game's setBlock and getBlock).
inline constexpr int32_t kSeaLevel = 0;

// Whether zone (zx, zy) holds a game site. An empty function: no zone does.
using SiteFn = std::function<bool(int32_t zx, int32_t zy)>;

enum class Reject : uint8_t { None, Chance, Site, Water, Height, Slope, Rise };
const char* reject_name(Reject r);

// Columns [x0, x1) by [y0, y1).
struct Area {
    int64_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool operator==(const Area&) const = default;
    bool overlaps(const Area& o) const { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
};

// A square's draw: the square, the anchor column (also when rejected after the chance), and why it was rejected.
struct Anchor {
    int32_t sx = 0, sy = 0;
    int32_t x = 0, y = 0;
    Reject reject = Reject::None;
    bool operator==(const Anchor&) const = default;
};

// Rounds towards minus infinity; b > 0.
int64_t floor_div(int64_t a, int64_t b);

// The side of a square in columns, spacing * 256.
int64_t square_columns(const Structure& s);
// How far an instance reaches from its anchor column on each axis, growth.reach.
int32_t structure_extent(const Structure& s);
// How far round the start piece's footprint placement.rise looks: terrain.clear, at least 2.
int32_t rise_margin(const Structure& s);
// The columns an instance anchored at (x, y) may cover.
Area instance_area(const Structure& s, int32_t x, int32_t y);
// The columns of zone (zx, zy).
Area zone_area(int32_t zx, int32_t zy);

// Square (sx, sy)'s anchor, with its rejection. `ground` empty: the terrain conditions are not checked.
Anchor square_anchor(const Structure& s, uint64_t world_seed, int32_t sx, int32_t sy, const GroundFn& ground, const SiteFn& site);

// The accepted instances whose area overlaps zone (zx, zy), by square, y then x. None for a vanilla_dungeon structure (claim.h).
std::vector<Anchor> instances_in_zone(const Structure& s, uint64_t world_seed, int32_t zx, int32_t zy, const GroundFn& ground,
                                      const SiteFn& site);

// Whether every piece of the layout lies within instance_area of anchor column (x, y). True for a failed layout's pieces as well.
bool layout_within_extent(const Structure& s, const Layout& l, int32_t x, int32_t y);

}  // namespace kyubu::structgen
