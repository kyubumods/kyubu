// Structure generation, the part of a layout that one zone builds.
//
// A zone stamps every block of the layout whose column lies in its 256 by 256 columns, in the stamping order of terrain.h: the
// fills in order, then the pieces in order, then the props. A block whose column is in another zone is that zone's, so two zones
// never write one block and a structure across a border has no gap. A prop belongs to the zone that holds the column of its
// lowest corner (Prop::pos), so it is added once even when its cells cross the border.
//
// A piece's voxel becomes a block of its colour and the solid type (kPieceType); an empty voxel (colour 0, 0, 0) writes nothing,
// since the carve before it already made the piece's box air. Pure: the blocks go to a function, nothing reads the game.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "structgen/layout.h"
#include "structgen/placement.h"
#include "structgen/structure.h"

namespace kyubu::structgen {

// The type byte of a piece's blocks (the game's solid block).
inline constexpr uint8_t kPieceType = 1;

using BlockSink = std::function<void(int32_t x, int32_t y, int32_t z, Block b)>;
// Cells z0 to z1 - 1 of column (x, y), all of block b, in order of z.
using RunSink = std::function<void(int32_t x, int32_t y, int32_t z0, int32_t z1, Block b)>;

struct StampCount {
    uint32_t fills = 0;    // fills with at least one cell in the area
    uint32_t pieces = 0;   // pieces with at least one cell in the area
    uint32_t props = 0;    // props whose lowest corner is in the area
    uint64_t blocks = 0;   // blocks given to the sink
    bool operator==(const StampCount&) const = default;
};

// Whether any piece, fill or prop cell of the layout lies in the area's columns.
bool layout_touches(const Layout& l, const Area& area);

// Gives the sink every block of the layout in the area's columns, in the stamping order, and appends the indices (into l.props)
// of the props that belong to the area to `props` (may be null). A failed layout gives nothing. With `runs`, a fill goes to it column
// by column instead of to the sink cell by cell: each column gets the same writes in the same order, and columns do not depend on
// each other, so the blocks that result are the same.
StampCount stamp_area(const Structure& s, const Layout& l, const Area& area, const BlockSink& sink, std::vector<uint32_t>* props,
                      const RunSink* runs = nullptr);

}  // namespace kyubu::structgen
