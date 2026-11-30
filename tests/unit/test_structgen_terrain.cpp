// Structure generation, the terrain rules. On the grower's fixture
// tests/fixtures/structgen/grow_set.structure.toml (its start, the hall, has `foundation = true`), against flat and sloped
// stand-ins of the ground: the anchor's z under each rule, the carves, and the foundations.
#include "doctest.h"

#include <cstdint>
#include <string>
#include <vector>

#include "structgen/terrain.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";
constexpr int32_t kX = -300, kY = 450;

const Structure& grow_set() {
    static Structure s;
    static bool loaded = false;
    if (!loaded) {
        std::string err;
        REQUIRE_MESSAGE(load_structure(kDir + "grow_set.structure.toml", &s, &err), err);
        loaded = true;
    }
    return s;
}

Structure with_rule(TerrainRule rule, int32_t depth = 0, int32_t z = 0) {
    Structure s = grow_set();
    s.def.terrain = Terrain{rule, depth, z};
    return s;
}

int32_t flat(int32_t, int32_t) { return 70; }
// Falls two blocks a column towards +x from the anchor column, and one a column towards +y.
int32_t slope(int32_t x, int32_t y) { return 70 - 2 * (x - kX) - (y - kY); }

int64_t cells(const Box& b) {
    const Vec3i s = b.size();
    return b.empty() ? 0 : int64_t(s.x) * s.y * s.z;
}

// Every carve is the box of the piece of its rank, in air, at the front of the fills.
void check_carves(const Layout& l) {
    REQUIRE(l.fills.size() >= l.pieces.size());
    for (size_t i = 0; i < l.pieces.size(); ++i) {
        CHECK(l.fills[i].box == placed_box(l.pieces[i]));
        CHECK(l.fills[i].block == Block{});
    }
}

// The foundation fills (after the carves) hold exactly, for each column of each foundation piece whose lowest voxel is not
// empty, the cells from the ground up to the piece's floor, in that voxel's colour. Returns the number of cells.
int64_t check_foundations(const Structure& s, const Layout& l, const GroundFn& ground) {
    std::vector<Fill> found(l.fills.begin() + std::ptrdiff_t(l.pieces.size()), l.fills.end());
    int64_t expected = 0, got = 0;
    for (const Fill& f : found) {
        CHECK(f.block.type == kFoundationType);
        CHECK_FALSE(f.box.empty());
        CHECK(f.box.size().y == 1);
        got += cells(f.box);
    }
    for (const PlacedPiece& p : l.pieces) {
        if (!s.pieces[p.piece].foundation) continue;
        const Box b = placed_box(p);
        for (int32_t y = b.min.y; y < b.max.y; ++y)
            for (int32_t x = b.min.x; x < b.max.x; ++x) {
                const Rgb c = s.pieces[p.piece].voxel(world_to_placed(p, {x, y, b.min.z}));
                const int32_t g = ground(x, y);
                if (c.empty() || g + 1 >= b.min.z) continue;
                expected += b.min.z - g - 1;
                int holders = 0;
                for (const Fill& f : found)
                    if (f.box.contains({x, y, g + 1})) {
                        ++holders;
                        CHECK(f.box.min.z == g + 1);
                        CHECK(f.box.max.z == b.min.z);
                        CHECK(f.block == Block{c.r, c.g, c.b, kFoundationType});
                    }
                CHECK(holders == 1);
            }
    }
    CHECK(got == expected);
    return got;
}

}  // namespace

TEST_CASE("structgen terrain: the anchor's z under each rule") {
    CHECK(terrain_anchor(with_rule(TerrainRule::Surface), flat, kX, kY) == Vec3i{kX, kY, 70});
    CHECK(terrain_anchor(with_rule(TerrainRule::Surface), slope, kX + 3, kY) == Vec3i{kX + 3, kY, 64});
    CHECK(terrain_anchor(with_rule(TerrainRule::Buried, 12), flat, kX, kY) == Vec3i{kX, kY, 58});
    CHECK(terrain_anchor(with_rule(TerrainRule::Buried, 12), slope, kX, kY - 4) == Vec3i{kX, kY - 4, 62});
    CHECK(terrain_anchor(with_rule(TerrainRule::Fixed, 0, 60), flat, kX, kY) == Vec3i{kX, kY, 60});
    CHECK(terrain_anchor(with_rule(TerrainRule::Fixed, 0, -5), slope, kX + 9, kY) == Vec3i{kX + 9, kY, -5});
}

TEST_CASE("structgen terrain: surface on flat ground carves every piece and needs no foundation") {
    const Structure& s = grow_set();
    for (uint64_t seed = 0; seed < 100; ++seed) {
        const Layout l = generate(s, seed, kX, kY, flat);
        REQUIRE_FALSE(l.failed);
        CHECK(l.pieces[0].pos.z == 70);   // the hall's floor in place of the ground's top block
        CHECK(l.pieces == grow(s, seed, {kX, kY, 70}).pieces);
        check_carves(l);
        CHECK(l.fills.size() == l.pieces.size());
        CHECK(check_foundations(s, l, flat) == 0);
        CHECK(l.bounds == layout_bounds(l));
    }
}

TEST_CASE("structgen terrain: surface on a slope fills under the hall down to the ground") {
    const Structure& s = grow_set();
    for (uint64_t seed = 0; seed < 100; ++seed) {
        const Layout l = generate(s, seed, kX, kY, slope);
        REQUIRE_FALSE(l.failed);
        CHECK(l.pieces[0].pos.z == 70);
        check_carves(l);
        CHECK(check_foundations(s, l, slope) > 0);
        CHECK(validate_layout(s, l).empty());
        // The foundation reaches the ground on the downhill side, so the bounds go below the floor.
        CHECK(l.bounds.min.z < 70);
        CHECK(l.bounds == layout_bounds(l));
    }
    // One seed in figures: the hall is 6 x 6 at x -3 to 2 and y -3 to 2 around the anchor (any turn), floor z 70. A column is
    // filled where ground + 1 < 70, i.e. where 2 dx + dy > 1, from the ground up to z 69.
    const Layout l = generate(s, 7, kX, kY, slope);
    const Box hall = placed_box(l.pieces[0]);
    REQUIRE(hall == Box{{kX - 3, kY - 3, 70}, {kX + 3, kY + 3, 75}});
    int64_t want = 0;
    for (int32_t dy = -3; dy < 3; ++dy)
        for (int32_t dx = -3; dx < 3; ++dx)
            if (2 * dx + dy > 1) want += 2 * dx + dy - 1;
    CHECK(check_foundations(s, l, slope) == want);
}

TEST_CASE("structgen terrain: buried and fixed carve every piece and lay no foundation") {
    const Structure buried = with_rule(TerrainRule::Buried, 12);
    const Structure fixed = with_rule(TerrainRule::Fixed, 0, 40);
    for (uint64_t seed = 0; seed < 100; ++seed) {
        const Layout b = generate(buried, seed, kX, kY, slope);
        REQUIRE_FALSE(b.failed);
        CHECK(b.pieces[0].pos.z == 58);
        CHECK(b.pieces == grow(buried, seed, {kX, kY, 58}).pieces);
        check_carves(b);
        CHECK(b.fills.size() == b.pieces.size());   // the hall's foundation flag is for "surface" only

        const Layout f = generate(fixed, seed, kX, kY, slope);
        REQUIRE_FALSE(f.failed);
        CHECK(f.pieces[0].pos.z == 40);
        check_carves(f);
        CHECK(f.fills.size() == f.pieces.size());
    }
}

TEST_CASE("structgen terrain: surface with terrain.clear carves round the start piece, above its floor") {
    Structure s = grow_set();
    s.def.terrain.clear = 3;
    for (uint64_t seed = 0; seed < 20; ++seed) {
        const Layout l = generate(s, seed, kX, kY, flat);
        REQUIRE_FALSE(l.failed);
        const Box hall = placed_box(l.pieces[0]);
        REQUIRE(l.fills.size() == l.pieces.size() + 1);   // the carves, then the clearing; no foundation on flat ground
        check_carves(l);
        const Fill& c = l.fills[l.pieces.size()];
        CHECK(c.block == Block{});
        CHECK(c.box == Box{{hall.min.x - 3, hall.min.y - 3, 71}, {hall.max.x + 3, hall.max.y + 3, hall.max.z + 3}});
        CHECK(l.bounds == layout_bounds(l));
    }
    // The clearing comes before the foundations; under buried there is none (the loader refuses the key there).
    const Layout sloped = generate(s, 7, kX, kY, slope);
    REQUIRE(sloped.fills.size() > sloped.pieces.size() + 1);
    CHECK(sloped.fills[sloped.pieces.size()].block == Block{});
    CHECK(sloped.fills[sloped.pieces.size() + 1].block.type == kFoundationType);
    Structure buried = with_rule(TerrainRule::Buried, 12);
    buried.def.terrain.clear = 3;
    const Layout under = generate(buried, 7, kX, kY, flat);
    CHECK(under.fills.size() == under.pieces.size());
}

TEST_CASE("structgen terrain: a generator's fills stay after the terrain's; a failed layout is left alone") {
    const Structure& s = grow_set();
    Layout l = grow(s, 3, terrain_anchor(s, slope, kX, kY));
    REQUIRE_FALSE(l.failed);
    const Fill own{{{kX, kY, 90}, {kX + 2, kY + 1, 91}}, Block{9, 8, 7, 1}};
    l.fills.push_back(own);
    apply_terrain(s, l, slope);
    REQUIRE(l.fills.size() > l.pieces.size() + 1);
    CHECK(l.fills.back() == own);
    CHECK(l.bounds.max.z >= 91);

    Layout bad = l;
    bad.failed = true;
    const Layout before = bad;
    apply_terrain(s, bad, slope);
    CHECK(bad == before);
}
