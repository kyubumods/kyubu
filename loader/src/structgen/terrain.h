// Structure generation, the terrain rules.
//
// The ground is a function of a block column: `ground(x, y)` is the z of the column's highest solid block. In the game it is the
// pure terrain height of the world seed (usable before the column's zone exists); in kyubu-structures it is a stand-in
// (flat, slope, hills). Nothing here reads the game.
//
// The anchor's z, by the structure's `[terrain]` rule:
// - surface: ground(anchor column). The start piece's floor (its lowest layer) takes the place of the ground's top block.
// - buried:  ground(anchor column) - terrain.depth.
// - fixed:   terrain.z.
//
// apply_terrain() then adds fill operations to the front of the layout's fills, in this order:
// 1. Carves: one air box per placed piece, the piece's whole box, in piece order. Under every rule a piece stands in air: the
//    ground, rock or trees inside its box are taken out, and its own voxels (air ones included) are what the box holds after
//    stamping. Under ground this is "inside to air, shell to its own blocks".
// 1b. The clearing (rule "surface", terrain.clear above 0): one air box round the start piece (pieces[0]), its box widened by
//    `clear` columns on each side, from its floor + 1 (the ground's top layer, level with the floor, stays) to `clear` above its
//    top. Trees, rocks and a rise of the ground next to it are taken out, so its doors open onto level ground.
// 2. Foundations (rule "surface" only): under each piece with `foundation = true`, each column of its footprint is filled from
//    the ground up to the piece's floor (cells ground + 1 to pos.z - 1), with the colour of the piece's lowest voxel in that column
//    and the solid block type; a column whose lowest voxel is empty, or whose ground reaches the floor, gets nothing. Neighbouring
//    columns of one row with the same block and the same span are one box.
// Then the generator's own fills, as they were.
//
// Stamping order (the loader follows it): the fills in order, then the pieces in order, then the props. So a carve never removes a
// piece's block, and a foundation never covers one.
//
// Not done here: the entrance of a buried structure (an entrance piece placed where a connector reaches the
// surface") is not decided; placement's terrain conditions (under water, height, slope, rise) are in placement.h.
#pragma once
#include <cstdint>
#include <functional>

#include "structgen/build.h"
#include "structgen/grow.h"
#include "structgen/layout.h"
#include "structgen/structure.h"

namespace kyubu::structgen {

// The z of the highest solid block of column (x, y).
using GroundFn = std::function<int32_t(int32_t x, int32_t y)>;

// The type byte of a foundation's blocks (the game's solid block).
inline constexpr uint8_t kFoundationType = 1;

// The anchor of an instance at column (x, y), its z by the structure's rule.
Vec3i terrain_anchor(const Structure& s, const GroundFn& ground, int32_t x, int32_t y);

// The carves and foundations of the rules above, as a list in the order they go first in Layout::fills.
std::vector<Fill> terrain_fills(const Structure& s, const Layout& l, const GroundFn& ground);

// Puts terrain_fills() at the front of l.fills and recomputes the bounds. A failed layout is left alone.
void apply_terrain(const Structure& s, Layout& l, const GroundFn& ground);

// The whole instance at column (x, y): the anchor by the rule, the layout by the grower (or by `gen` when given, with build()'s
// retries), then apply_terrain.
Layout generate(const Structure& s, uint64_t world_seed, int32_t x, int32_t y, const GroundFn& ground,
                const Generator* gen = nullptr, GrowLog* log = nullptr, uint32_t* attempts_used = nullptr);

}  // namespace kyubu::structgen
