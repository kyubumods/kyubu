// Structure generation, pieces.
//
// A piece is a voxel model (`<name>.cub`) and its sidecar (`<name>.piece.toml`): tags, weight, a limit per structure, connectors and
// a marker table. Loading checks what the spec asks: every connector lies on the piece's surface and has a known kind, and every
// marker colour in the model has an entry. Marker voxels are taken out of the model and become the piece's props.
//
// The sidecar:
//
//   tags = ["room"]           # optional
//   weight = 10               # optional, default 1; 0 keeps the piece out of random picks
//   max = 2                   # optional, at most this many per structure; 0 (default) is no limit
//   foundation = false        # optional, fill down to the ground under the piece (terrain rule "surface")
//
//   [[connector]]
//   name = "north door"       # optional; errors name the connector by it, else by its number from 1
//   kind = "door2x3"
//   facing = "+y"             # one of +x +y -x -y +z -z: the side of the piece it opens to
//   at = [3, 7, 1]            # the lowest cell of the opening, in the model's cells
//   size = [2, 1, 3]          # optional, default [1, 1, 1]; 1 along the facing axis
//   tags = []                 # optional
//
//   [[marker]]
//   color = [255, 0, 0]
//   prop = "chest"            # the voxels become a prop of this kind (one prop per connected box of them) ...
//   block = [200, 200, 200]   # ... or a plain block of this colour (exactly one of prop and block)
//   facing = "-x"             # optional, a prop's facing, default +x
//   leaves = [90, 90, 90]     # optional, what a prop's voxels become; air when absent
//   params = { loot = "x" }   # optional, a prop's parameters, text values
//
// "On the surface": the connector's cells lie in the model's outermost layer on its facing side (x = size.x - 1 for +x, x = 0 for
// -x...). Two connectors meet face to face when one's cells, moved one step along its facing, are the other's.
//
// Marker colours: a voxel is a marker when each of its channels is 0, 127 or 255 (not all 0, which is empty). That is the style of
// the game's own building markers (255,0,0 a door, 0,255,0 a window); every such colour in a model needs an entry, so a stray one
// is an error, not a block. A colour outside that palette may have an entry too.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "structgen/layout.h"

namespace kyubu::structgen {

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Rgb&) const = default;
    bool empty() const { return r == 0 && g == 0 && b == 0; }
};
bool is_marker_colour(Rgb c);

struct Connector {
    std::string name;   // may be empty
    std::string kind;
    Dir facing = Dir::XPos;
    Box cells;          // in the model's cells
    std::vector<std::string> tags;
    bool operator==(const Connector&) const = default;
};

// One entry of a marker table.
struct MarkerRule {
    Rgb color;
    std::string prop;   // empty for a plain block
    Rgb block;          // a plain block's colour
    Rgb leaves;         // a prop's voxels become this; empty is air
    Dir facing = Dir::XPos;
    std::vector<std::pair<std::string, std::string>> params;
    bool operator==(const MarkerRule&) const = default;
};

// A prop of the piece, from a connected box of marker voxels of one colour.
struct PieceProp {
    std::string kind;
    Box cells;   // in the model's cells
    Dir facing = Dir::XPos;
    std::vector<std::pair<std::string, std::string>> params;
    bool operator==(const PieceProp&) const = default;
};

struct Piece {
    std::string name;
    Vec3i size;
    std::vector<uint8_t> rgb;   // size.x * size.y * size.z * 3, x fastest, then y, then z; markers already replaced
    std::vector<std::string> tags;
    uint32_t weight = 1;
    uint32_t max_count = 0;     // 0: no limit
    bool foundation = false;
    std::vector<Connector> connectors;
    std::vector<MarkerRule> markers;   // the piece's table, the set's entries merged in
    std::vector<PieceProp> props;

    Rgb voxel(Vec3i c) const;   // empty outside the model
    bool has_tag(std::string_view t) const;
};

// What loading checks against. Null `kinds` accepts any connector kind (the piece view of the tool opens a piece alone).
// `set_markers` is the piece set's table; an entry of the piece's own sidecar replaces the set's entry of the same colour.
struct PieceContext {
    const std::vector<std::string>* kinds = nullptr;
    const std::vector<MarkerRule>* set_markers = nullptr;
};

// The connector as errors name it: `'north door'`, or `#2` when it has no name.
std::string connector_label(const Connector& c, size_t index);

// From the bytes of the `.cub` and the text of the sidecar. False with the reason in `err`, which starts with the piece's name.
bool parse_piece(std::string_view name, const std::vector<uint8_t>& cub, std::string_view sidecar, const PieceContext& ctx,
                 Piece* out, std::string* err);

// From `<dir>/<name>.cub` and `<dir>/<name>.piece.toml`; `cub_path` is the first. The piece's name is the file's stem.
bool load_piece(const std::string& cub_path, const PieceContext& ctx, Piece* out, std::string* err);

}  // namespace kyubu::structgen
