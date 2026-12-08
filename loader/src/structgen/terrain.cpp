// Structure generation, the terrain rules. The rules are written in terrain.h.
#include "structgen/terrain.h"

#include <utility>

namespace kyubu::structgen {

Vec3i terrain_anchor(const Structure& s, const GroundFn& ground, int32_t x, int32_t y) {
    const Terrain& t = s.def.terrain;
    switch (t.rule) {
    case TerrainRule::Surface: return {x, y, ground(x, y)};
    case TerrainRule::Buried: return {x, y, ground(x, y) - t.depth};
    case TerrainRule::Fixed: break;
    }
    return {x, y, t.z};
}

namespace {

// The foundation of one placed piece: per row of its footprint, runs of columns with the same block and the same span.
void add_foundation(const Structure& s, const PlacedPiece& p, const GroundFn& ground, std::vector<Fill>& out) {
    const Piece& piece = s.pieces[p.piece];
    const Box box = placed_box(p);
    const int32_t floor = box.min.z;
    for (int32_t y = box.min.y; y < box.max.y; ++y) {
        bool open = false;
        Fill run;
        for (int32_t x = box.min.x; x < box.max.x; ++x) {
            const Rgb c = piece.voxel(world_to_placed(p, {x, y, floor}));
            const int32_t g = ground(x, y);
            const bool some = !c.empty() && g + 1 < floor;
            const Block block{c.r, c.g, c.b, kFoundationType};
            if (open && some && block == run.block && run.box.min.z == g + 1 && run.box.max.x == x) {
                run.box.max.x = x + 1;
                continue;
            }
            if (open) out.push_back(run);
            open = some;
            if (some) run = Fill{{{x, y, g + 1}, {x + 1, y + 1, floor}}, block};
        }
        if (open) out.push_back(run);
    }
}

}  // namespace

std::vector<Fill> terrain_fills(const Structure& s, const Layout& l, const GroundFn& ground) {
    std::vector<Fill> out;
    for (const PlacedPiece& p : l.pieces) out.push_back(Fill{placed_box(p), Block{}});
    if (const int32_t c = s.def.terrain.clear; c > 0 && s.def.terrain.rule == TerrainRule::Surface && !l.pieces.empty()) {
        const Box b = placed_box(l.pieces[0]);
        out.push_back(Fill{{{b.min.x - c, b.min.y - c, b.min.z + 1}, {b.max.x + c, b.max.y + c, b.max.z + c}}, Block{}});
    }
    if (s.def.terrain.rule == TerrainRule::Surface)
        for (const PlacedPiece& p : l.pieces)
            if (s.pieces[p.piece].foundation) add_foundation(s, p, ground, out);
    return out;
}

void apply_terrain(const Structure& s, Layout& l, const GroundFn& ground) {
    if (l.failed) return;
    std::vector<Fill> fills = terrain_fills(s, l, ground);
    fills.insert(fills.end(), l.fills.begin(), l.fills.end());
    l.fills = std::move(fills);
    l.bounds = layout_bounds(l);
}

Layout generate(const Structure& s, uint64_t world_seed, int32_t x, int32_t y, const GroundFn& ground, const Generator* gen,
                GrowLog* log, uint32_t* attempts_used) {
    const Vec3i anchor = terrain_anchor(s, ground, x, y);
    Layout l = gen ? build(s, *gen, world_seed, anchor, log, attempts_used, &ground) : grow(s, world_seed, anchor, log, attempts_used);
    apply_terrain(s, l, ground);
    return l;
}

}  // namespace kyubu::structgen
