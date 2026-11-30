#include "structgen/layout.h"

#include <algorithm>

#include "structgen/rng.h"

namespace kyubu::structgen {

bool overlaps(const Box& a, const Box& b) {
    if (a.empty() || b.empty()) return false;
    return a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y && a.min.z < b.max.z && b.min.z < a.max.z;
}

Box intersection(const Box& a, const Box& b) {
    if (!overlaps(a, b)) return {};
    return {{std::max(a.min.x, b.min.x), std::max(a.min.y, b.min.y), std::max(a.min.z, b.min.z)},
            {std::min(a.max.x, b.max.x), std::min(a.max.y, b.max.y), std::min(a.max.z, b.max.z)}};
}

Box unite(const Box& a, const Box& b) {
    if (a.empty()) return b.empty() ? Box{} : b;
    if (b.empty()) return a;
    return {{std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)}};
}

Vec3i dir_vec(Dir d) {
    switch (d) {
        case Dir::XPos: return {1, 0, 0};
        case Dir::YPos: return {0, 1, 0};
        case Dir::XNeg: return {-1, 0, 0};
        case Dir::YNeg: return {0, -1, 0};
        case Dir::ZPos: return {0, 0, 1};
        case Dir::ZNeg: return {0, 0, -1};
    }
    return {};
}

Dir opposite(Dir d) {
    switch (d) {
        case Dir::XPos: return Dir::XNeg;
        case Dir::YPos: return Dir::YNeg;
        case Dir::XNeg: return Dir::XPos;
        case Dir::YNeg: return Dir::YPos;
        case Dir::ZPos: return Dir::ZNeg;
        case Dir::ZNeg: return Dir::ZPos;
    }
    return d;
}

namespace {
const char* const kDirNames[6] = {"+x", "+y", "-x", "-y", "+z", "-z"};
}

const char* dir_name(Dir d) {
    const unsigned i = static_cast<unsigned>(d);
    return i < 6 ? kDirNames[i] : "?";
}

bool dir_from_name(std::string_view name, Dir* out) {
    for (unsigned i = 0; i < 6; ++i) {
        if (name == kDirNames[i]) {
            *out = static_cast<Dir>(i);
            return true;
        }
    }
    return false;
}

Dir rotate_dir(Dir d, int rot) {
    const unsigned i = static_cast<unsigned>(d);
    if (i >= 4) return d;
    return static_cast<Dir>((i + static_cast<unsigned>(rot)) & 3u);
}

Vec3i rotate_vec(Vec3i v, int rot) {
    switch (rot & 3) {
        case 1: return {-v.y, v.x, v.z};
        case 2: return {-v.x, -v.y, v.z};
        case 3: return {v.y, -v.x, v.z};
        default: return v;
    }
}

Vec3i rotate_size(Vec3i size, int rot) {
    return (rot & 1) ? Vec3i{size.y, size.x, size.z} : size;
}

Vec3i rotate_cell(Vec3i c, Vec3i size, int rot) {
    switch (rot & 3) {
        case 1: return {size.y - 1 - c.y, c.x, c.z};
        case 2: return {size.x - 1 - c.x, size.y - 1 - c.y, c.z};
        case 3: return {c.y, size.x - 1 - c.x, c.z};
        default: return c;
    }
}

Vec3i unrotate_cell(Vec3i c, Vec3i size, int rot) {
    switch (rot & 3) {
        case 1: return {c.y, size.y - 1 - c.x, c.z};
        case 2: return {size.x - 1 - c.x, size.y - 1 - c.y, c.z};
        case 3: return {size.x - 1 - c.y, c.x, c.z};
        default: return c;
    }
}

Box rotate_box(const Box& b, Vec3i size, int rot) {
    switch (rot & 3) {
        case 1: return {{size.y - b.max.y, b.min.x, b.min.z}, {size.y - b.min.y, b.max.x, b.max.z}};
        case 2: return {{size.x - b.max.x, size.y - b.max.y, b.min.z}, {size.x - b.min.x, size.y - b.min.y, b.max.z}};
        case 3: return {{b.min.y, size.x - b.max.x, b.min.z}, {b.max.y, size.x - b.min.x, b.max.z}};
        default: return b;
    }
}

Box placed_box(const PlacedPiece& p) {
    return {p.pos, p.pos + rotate_size(p.size, p.rot)};
}

Vec3i placed_to_world(const PlacedPiece& p, Vec3i cell) {
    return p.pos + rotate_cell(cell, p.size, p.rot);
}

Vec3i world_to_placed(const PlacedPiece& p, Vec3i world) {
    return unrotate_cell(world - p.pos, p.size, p.rot);
}

Box placed_box_to_world(const PlacedPiece& p, const Box& cells) {
    return translate(rotate_box(cells, p.size, p.rot), p.pos);
}

Box layout_bounds(const Layout& l) {
    Box b;
    for (const PlacedPiece& p : l.pieces) b = unite(b, placed_box(p));
    for (const Fill& f : l.fills) b = unite(b, f.box);
    for (const Prop& p : l.props) b = unite(b, Box{p.pos, p.pos + p.size});
    return b;
}

namespace {

struct Digest {
    uint64_t h = 0;
    void u64(uint64_t v) { h = mix64((h ^ v) + 0x9E3779B97F4A7C15ull); }
    void i32(int32_t v) { u64(static_cast<uint32_t>(v)); }
    void vec(Vec3i v) {
        i32(v.x);
        i32(v.y);
        i32(v.z);
    }
    void box(const Box& b) {
        vec(b.min);
        vec(b.max);
    }
    void text(const std::string& s) {
        u64(s.size());
        u64(hash_name(s));
    }
};

}  // namespace

uint64_t layout_hash(const Layout& l) {
    Digest d;
    d.u64(l.pieces.size());
    for (const PlacedPiece& p : l.pieces) {
        d.u64(p.piece);
        d.vec(p.pos);
        d.u64(p.rot);
        d.vec(p.size);
    }
    d.u64(l.props.size());
    for (const Prop& p : l.props) {
        d.text(p.kind);
        d.vec(p.pos);
        d.vec(p.size);
        d.u64(static_cast<uint64_t>(p.facing));
        d.i32(p.piece);
        d.u64(p.params.size());
        for (const auto& kv : p.params) {
            d.text(kv.first);
            d.text(kv.second);
        }
    }
    d.u64(l.fills.size());
    for (const Fill& f : l.fills) {
        d.box(f.box);
        d.u64(static_cast<uint64_t>(f.block.r) | static_cast<uint64_t>(f.block.g) << 8 | static_cast<uint64_t>(f.block.b) << 16 |
              static_cast<uint64_t>(f.block.type) << 24);
    }
    d.box(l.bounds);
    d.u64(l.failed ? 1 : 0);
    return d.h;
}

}  // namespace kyubu::structgen
