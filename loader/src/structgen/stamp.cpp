// Structure generation, the part of a layout that one zone builds. See stamp.h.
#include "structgen/stamp.h"

#include <algorithm>

namespace kyubu::structgen {

namespace {

// The cells of `b` whose columns lie in the area; empty when none do.
Box clip(const Box& b, const Area& a) {
    Box c = b;
    c.min.x = int32_t(std::max<int64_t>(b.min.x, a.x0));
    c.min.y = int32_t(std::max<int64_t>(b.min.y, a.y0));
    c.max.x = int32_t(std::min<int64_t>(b.max.x, a.x1));
    c.max.y = int32_t(std::min<int64_t>(b.max.y, a.y1));
    if (c.empty()) return Box{};
    return c;
}

bool column_in(const Area& a, int64_t x, int64_t y) { return x >= a.x0 && x < a.x1 && y >= a.y0 && y < a.y1; }

}  // namespace

bool layout_touches(const Layout& l, const Area& area) {
    for (const PlacedPiece& p : l.pieces)
        if (!clip(placed_box(p), area).empty()) return true;
    for (const Fill& f : l.fills)
        if (!clip(f.box, area).empty()) return true;
    for (const Prop& p : l.props)
        if (!clip(Box{p.pos, p.pos + p.size}, area).empty()) return true;
    return false;
}

StampCount stamp_area(const Structure& s, const Layout& l, const Area& area, const BlockSink& sink, std::vector<uint32_t>* props,
                      const RunSink* runs) {
    StampCount n;
    if (l.failed) return n;
    for (const Fill& f : l.fills) {
        const Box c = clip(f.box, area);
        if (c.empty()) continue;
        ++n.fills;
        if (runs) {
            for (int32_t y = c.min.y; y < c.max.y; ++y)
                for (int32_t x = c.min.x; x < c.max.x; ++x) {
                    (*runs)(x, y, c.min.z, c.max.z, f.block);
                    n.blocks += uint64_t(int64_t(c.max.z) - c.min.z);
                }
            continue;
        }
        for (int32_t z = c.min.z; z < c.max.z; ++z)
            for (int32_t y = c.min.y; y < c.max.y; ++y)
                for (int32_t x = c.min.x; x < c.max.x; ++x) {
                    sink(x, y, z, f.block);
                    ++n.blocks;
                }
    }
    for (const PlacedPiece& p : l.pieces) {
        const Box c = clip(placed_box(p), area);
        if (c.empty() || p.piece >= s.pieces.size()) continue;
        ++n.pieces;
        const Piece& pc = s.pieces[p.piece];
        for (int32_t z = c.min.z; z < c.max.z; ++z)
            for (int32_t y = c.min.y; y < c.max.y; ++y)
                for (int32_t x = c.min.x; x < c.max.x; ++x) {
                    const Rgb v = pc.voxel(world_to_placed(p, {x, y, z}));
                    if (v.empty()) continue;
                    sink(x, y, z, Block{v.r, v.g, v.b, kPieceType});
                    ++n.blocks;
                }
    }
    for (uint32_t i = 0; i < l.props.size(); ++i)
        if (column_in(area, l.props[i].pos.x, l.props[i].pos.y)) {
            ++n.props;
            if (props) props->push_back(i);
        }
    return n;
}

}  // namespace kyubu::structgen
