// Structure generation, placement in the world. The rules are written in placement.h.
#include "structgen/placement.h"

#include <algorithm>

#include "structgen/rng.h"

namespace kyubu::structgen {

const char* reject_name(Reject r) {
    switch (r) {
    case Reject::None: return "none";
    case Reject::Chance: return "chance";
    case Reject::Site: return "site";
    case Reject::Water: return "water";
    case Reject::Height: return "height";
    case Reject::Slope: return "slope";
    case Reject::Rise: return "rise";
    }
    return "?";
}

int64_t floor_div(int64_t a, int64_t b) {
    const int64_t q = a / b;
    return (a % b != 0 && a < 0) ? q - 1 : q;
}

int64_t square_columns(const Structure& s) { return int64_t(s.def.placement.spacing) * kZoneBlocks; }

int32_t structure_extent(const Structure& s) { return s.def.growth.reach; }

int32_t rise_margin(const Structure& s) { return std::max<int32_t>(s.def.terrain.clear, 2); }

Area instance_area(const Structure& s, int32_t x, int32_t y) {
    const int64_t r = structure_extent(s);
    return {x - r, y - r, x + r + 1, y + r + 1};
}

Area zone_area(int32_t zx, int32_t zy) {
    return {int64_t(zx) * kZoneBlocks, int64_t(zy) * kZoneBlocks, (int64_t(zx) + 1) * kZoneBlocks, (int64_t(zy) + 1) * kZoneBlocks};
}

namespace {

// The lowest and highest ground over the square of side m columns from (x0, y0), sampled on a grid of at most 9 by 9 columns,
// its edges included.
void ground_range(const GroundFn& ground, int32_t x0, int32_t y0, int32_t m, int32_t* lo, int32_t* hi) {
    const int32_t step = std::max(1, (m + 7) / 8);
    bool first = true;
    for (int32_t j = 0;; j = std::min(j + step, m - 1)) {
        for (int32_t i = 0;; i = std::min(i + step, m - 1)) {
            const int32_t g = ground(x0 + i, y0 + j);
            if (first) *lo = *hi = g, first = false;
            *lo = std::min(*lo, g), *hi = std::max(*hi, g);
            if (i >= m - 1) break;
        }
        if (j >= m - 1) break;
    }
}

// The side of the start piece's footprint, both turns: max(size x, size y).
int32_t start_side(const Structure& s) {
    const Vec3i size = s.pieces[s.start].size;
    return std::max(size.x, size.y);
}

// Highest minus lowest ground under the start piece's footprint, as placement.h says.
int32_t ground_spread(const Structure& s, const GroundFn& ground, int32_t x, int32_t y) {
    const int32_t m = start_side(s);
    int32_t lo = 0, hi = 0;
    ground_range(ground, x - m / 2, y - m / 2, m, &lo, &hi);
    return hi - lo;
}

// The highest ground round the start piece: its footprint widened by rise_margin() on each side, as placement.h says.
int32_t ground_round_top(const Structure& s, const GroundFn& ground, int32_t x, int32_t y) {
    const int32_t m = start_side(s), w = rise_margin(s);
    int32_t lo = 0, hi = 0;
    ground_range(ground, x - m / 2 - w, y - m / 2 - w, m + 2 * w, &lo, &hi);
    return hi;
}

}  // namespace

Anchor square_anchor(const Structure& s, uint64_t world_seed, int32_t sx, int32_t sy, const GroundFn& ground, const SiteFn& site) {
    const Placement& p = s.def.placement;
    Rng rng = Rng(instance_seed(world_seed, s.def.id, sx, sy, 0)).fork(hash_name("placement"));
    Anchor a;
    a.sx = sx, a.sy = sy;
    const bool drawn = rng.chance(p.chance_ppm, 1000000);
    const int64_t side = square_columns(s), r = structure_extent(s);
    const int64_t inset = side > 2 * r ? r : 0;
    const int64_t bx = int64_t(sx) * side, by = int64_t(sy) * side;
    a.x = rng.range(int32_t(bx + inset), int32_t(bx + side - 1 - inset));
    a.y = rng.range(int32_t(by + inset), int32_t(by + side - 1 - inset));
    if (!drawn) {
        a.reject = Reject::Chance;
        return a;
    }
    if (site && site(int32_t(floor_div(a.x, kZoneBlocks)), int32_t(floor_div(a.y, kZoneBlocks)))) {
        a.reject = Reject::Site;
        return a;
    }
    if (!ground) return a;
    const int32_t g = ground(a.x, a.y);
    if (!p.under_water && g < kSeaLevel) a.reject = Reject::Water;
    else if (p.has_height && (g < p.height_min || g > p.height_max)) a.reject = Reject::Height;
    else if (p.slope >= 0 && ground_spread(s, ground, a.x, a.y) > p.slope) a.reject = Reject::Slope;
    else if (p.rise >= 0 && ground_round_top(s, ground, a.x, a.y) > g + p.rise) a.reject = Reject::Rise;
    return a;
}

std::vector<Anchor> instances_in_zone(const Structure& s, uint64_t world_seed, int32_t zx, int32_t zy, const GroundFn& ground,
                                      const SiteFn& site) {
    if (s.def.placement.mode != PlacementMode::Grid) return {};
    const Area zone = zone_area(zx, zy);
    const int64_t side = square_columns(s), r = structure_extent(s);
    // An anchor at most r columns outside the zone can reach into it.
    const int64_t sx0 = floor_div(zone.x0 - r, side), sx1 = floor_div(zone.x1 - 1 + r, side);
    const int64_t sy0 = floor_div(zone.y0 - r, side), sy1 = floor_div(zone.y1 - 1 + r, side);
    std::vector<Anchor> out;
    for (int64_t sy = sy0; sy <= sy1; ++sy)
        for (int64_t sx = sx0; sx <= sx1; ++sx) {
            const Anchor a = square_anchor(s, world_seed, int32_t(sx), int32_t(sy), ground, site);
            if (a.reject == Reject::None && instance_area(s, a.x, a.y).overlaps(zone)) out.push_back(a);
        }
    return out;
}

bool layout_within_extent(const Structure& s, const Layout& l, int32_t x, int32_t y) {
    const Area area = instance_area(s, x, y);
    for (const PlacedPiece& p : l.pieces) {
        const Box b = placed_box(p);
        if (b.min.x < area.x0 || b.min.y < area.y0 || b.max.x > area.x1 || b.max.y > area.y1) return false;
    }
    return true;
}

}  // namespace kyubu::structgen
