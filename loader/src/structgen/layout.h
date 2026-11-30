// Structure generation, the layout types.
//
// A layout is one structure instance, whole: placed pieces, props and fill operations in world block coordinates, with a bounding
// box. The loader stamps the part of it that lies in a zone; kyubu-structures draws it. Pure: no game, no files, integers only.
//
// Coordinates: x and y horizontal, z up, one unit a block. A box holds the cells min <= c < max. A rotation is a count of quarter
// turns about z, 0 to 3, that takes +x to +y (counter-clockwise seen from above); any int is accepted and reduced.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kyubu::structgen {

struct Vec3i {
    int32_t x = 0, y = 0, z = 0;
    bool operator==(const Vec3i&) const = default;
};
inline Vec3i operator+(Vec3i a, Vec3i b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3i operator-(Vec3i a, Vec3i b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

struct Box {
    Vec3i min, max;   // max is one past the last cell
    bool operator==(const Box&) const = default;
    bool empty() const { return max.x <= min.x || max.y <= min.y || max.z <= min.z; }
    Vec3i size() const { return max - min; }
    bool contains(Vec3i c) const {
        return c.x >= min.x && c.x < max.x && c.y >= min.y && c.y < max.y && c.z >= min.z && c.z < max.z;
    }
};
// True when the two boxes share a cell. An empty box overlaps nothing.
bool overlaps(const Box& a, const Box& b);
// The cells in both boxes; an empty box (min == max == {0,0,0}) when there are none.
Box intersection(const Box& a, const Box& b);
// The smallest box that holds both. An empty box adds nothing.
Box unite(const Box& a, const Box& b);
inline Box translate(const Box& b, Vec3i d) { return {b.min + d, b.max + d}; }

// The six facings. The four horizontal ones are in turning order, so a quarter turn is +1.
enum class Dir : uint8_t { XPos = 0, YPos = 1, XNeg = 2, YNeg = 3, ZPos = 4, ZNeg = 5 };
Vec3i dir_vec(Dir d);
Dir opposite(Dir d);
// "+x", "+y", "-x", "-y", "+z", "-z".
const char* dir_name(Dir d);
bool dir_from_name(std::string_view name, Dir* out);

// Rotation of a direction and of an offset (a difference of two positions).
Dir rotate_dir(Dir d, int rot);
Vec3i rotate_vec(Vec3i v, int rot);

// Rotation of a model. A model of `size` cells has its cells at 0 <= c < size; turned, it is put back with its lowest corner at
// the origin, so its cells are again at 0 <= c < rotate_size(size, rot).
Vec3i rotate_size(Vec3i size, int rot);
Vec3i rotate_cell(Vec3i cell, Vec3i size, int rot);
Vec3i unrotate_cell(Vec3i cell, Vec3i size, int rot);   // the inverse: `size` is the unturned model's size
Box rotate_box(const Box& box, Vec3i size, int rot);     // a box of the model's cells

// A piece put into the world. `piece` indexes the structure's piece list.
struct PlacedPiece {
    uint32_t piece = 0;
    Vec3i pos;          // world position of the lowest corner of the turned piece
    uint8_t rot = 0;    // 0 to 3
    Vec3i size;         // the piece's size, not turned
    bool operator==(const PlacedPiece&) const = default;
};
Box placed_box(const PlacedPiece& p);
Vec3i placed_to_world(const PlacedPiece& p, Vec3i cell);    // a cell of the piece's model
Vec3i world_to_placed(const PlacedPiece& p, Vec3i world);   // the inverse; outside 0 <= c < size when the block is not in the piece
Box placed_box_to_world(const PlacedPiece& p, const Box& cells);
inline Dir placed_dir_to_world(const PlacedPiece& p, Dir d) { return rotate_dir(d, p.rot); }

// A thing that becomes a game object, a light or a spawn when the layout is stamped.
struct Prop {
    std::string kind;
    Vec3i pos;            // the lowest corner of its cells
    Vec3i size{1, 1, 1};  // its cells, turned with the piece: a 2x3 door marker is a 2x1x3 prop
    Dir facing = Dir::XPos;
    int32_t piece = -1;   // index into Layout::pieces of the piece whose marker made it, -1 for none
    std::vector<std::pair<std::string, std::string>> params;
    bool operator==(const Prop&) const = default;
};

// One block as the game stores it: a colour and a type byte. Type 0 is air.
struct Block {
    uint8_t r = 0, g = 0, b = 0, type = 0;
    bool operator==(const Block&) const = default;
};

// A box of one block: an air box carves, any other fills.
struct Fill {
    Box box;
    Block block;
    bool operator==(const Fill&) const = default;
};

struct Layout {
    std::vector<PlacedPiece> pieces;
    std::vector<Prop> props;
    std::vector<Fill> fills;
    Box bounds;
    bool failed = false;   // a failed layout is logged and not built
    bool operator==(const Layout&) const = default;
};

// The box of all pieces, fills and props (a prop counts as its cells). Empty for an empty layout.
Box layout_bounds(const Layout& l);
// A 64-bit digest of every field, in order: two builds agree on a layout when they print the same digest.
uint64_t layout_hash(const Layout& l);

}  // namespace kyubu::structgen
