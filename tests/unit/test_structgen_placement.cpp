// Structure generation, placement in the world. On the grower's fixture
// tests/fixtures/structgen/grow_set.structure.toml (reach 48) with its placement changed per case: stable anchors (values from an
// independent Python reference of rng.h), every instance found from each zone it overlaps (against a brute force over the squares),
// and the rejections.
#include "doctest.h"

#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "structgen/grow.h"
#include "structgen/placement.h"

using namespace kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";
constexpr uint64_t kSeed = 26879;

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

Structure with_placement(uint32_t spacing, uint32_t chance_ppm, int32_t reach = 48) {
    Structure s = grow_set();
    s.def.placement = Placement{};
    s.def.placement.spacing = spacing;
    s.def.placement.chance_ppm = chance_ppm;
    s.def.growth.reach = reach;
    return s;
}

int32_t flat(int32_t, int32_t) { return 70; }

using Key = std::tuple<int32_t, int32_t, int32_t, int32_t>;   // sy, sx, x, y
Key key(const Anchor& a) { return {a.sy, a.sx, a.x, a.y}; }

// Every zone of [zx0, zx1] by [zy0, zy1] finds exactly the accepted anchors (from a wide brute force over squares) whose area
// overlaps it, in square order. Returns the number of (zone, instance) pairs and counts the instances found in more than one zone.
int check_zones(const Structure& s, int32_t zx0, int32_t zx1, int32_t zy0, int32_t zy1, const GroundFn& ground, const SiteFn& site,
                int* spanning) {
    const int64_t side = square_columns(s);
    std::vector<Anchor> all;
    const int64_t m = 2 + structure_extent(s) / side;
    for (int64_t sy = floor_div(int64_t(zy0) * kZoneBlocks, side) - m; sy <= floor_div(int64_t(zy1 + 1) * kZoneBlocks, side) + m; ++sy)
        for (int64_t sx = floor_div(int64_t(zx0) * kZoneBlocks, side) - m; sx <= floor_div(int64_t(zx1 + 1) * kZoneBlocks, side) + m;
             ++sx) {
            const Anchor a = square_anchor(s, kSeed, int32_t(sx), int32_t(sy), ground, site);
            if (a.reject == Reject::None) all.push_back(a);
        }
    int pairs = 0;
    std::set<Key> seen, twice;
    for (int32_t zy = zy0; zy <= zy1; ++zy)
        for (int32_t zx = zx0; zx <= zx1; ++zx) {
            std::vector<Anchor> expected;
            for (const Anchor& a : all)
                if (instance_area(s, a.x, a.y).overlaps(zone_area(zx, zy))) expected.push_back(a);
            const std::vector<Anchor> got = instances_in_zone(s, kSeed, zx, zy, ground, site);
            CHECK(got == expected);
            for (const Anchor& a : got) {
                if (!seen.insert(key(a)).second) twice.insert(key(a));
            }
            pairs += int(got.size());
        }
    if (spanning) *spanning = int(twice.size());
    return pairs;
}

}  // namespace

TEST_CASE("structgen placement: floor division and areas") {
    CHECK(floor_div(-1, 256) == -1);
    CHECK(floor_div(-256, 256) == -1);
    CHECK(floor_div(-257, 256) == -2);
    CHECK(floor_div(255, 256) == 0);
    CHECK(zone_area(-1, 2) == Area{-256, 512, 0, 768});
    const Structure s = with_placement(2, 1000000);
    CHECK(square_columns(s) == 512);
    CHECK(structure_extent(s) == 48);
    CHECK(instance_area(s, 10, -10) == Area{-38, -58, 59, 39});
}

TEST_CASE("structgen placement: stable anchors") {
    const Structure s = with_placement(2, 1000000);
    // Expected from the Python reference (Rng(instance_seed(seed, "grow_set", sx, sy, 0)).fork(fnv("placement")): chance, x, y).
    CHECK(square_anchor(s, kSeed, 0, 0, {}, {}) == Anchor{0, 0, 243, 433, Reject::None});
    CHECK(square_anchor(s, kSeed, -1, 3, {}, {}) == Anchor{-1, 3, -376, 1750, Reject::None});
    CHECK(square_anchor(s, kSeed, 16400, 16400, {}, {}) == Anchor{16400, 16400, 8396898, 8397060, Reject::None});
    // The same from any zone, in any order, and again.
    // Its area, columns 195 to 291 by 385 to 481, covers zones (0, 1) and (1, 1); the other squares' stay in their own squares.
    const std::vector<Anchor> b = instances_in_zone(s, kSeed, 1, 1, flat, {});
    const std::vector<Anchor> a = instances_in_zone(s, kSeed, 0, 1, flat, {});
    CHECK(a == instances_in_zone(s, kSeed, 0, 1, flat, {}));
    REQUIRE(a.size() == 1);
    CHECK(a == b);
    CHECK(instances_in_zone(s, kSeed, 0, 0, flat, {}).empty());
    // Inside its square, inset by the extent, over many squares; and another seed moves them.
    int moved = 0;
    for (int32_t sy = -20; sy < 20; ++sy)
        for (int32_t sx = -20; sx < 20; ++sx) {
            const Anchor x = square_anchor(s, kSeed, sx, sy, {}, {});
            CHECK(x.x >= sx * 512 + 48);
            CHECK(x.x <= sx * 512 + 511 - 48);
            CHECK(x.y >= sy * 512 + 48);
            CHECK(x.y <= sy * 512 + 511 - 48);
            const Anchor y = square_anchor(s, kSeed + 1, sx, sy, {}, {});
            if (x.x != y.x || x.y != y.y) ++moved;
        }
    CHECK(moved > 1500);
    // Another structure id moves them too.
    Structure t = s;
    t.def.id = "other";
    CHECK(!(square_anchor(t, kSeed, 0, 0, {}, {}) == square_anchor(s, kSeed, 0, 0, {}, {})));
}

TEST_CASE("structgen placement: every instance found from each zone it overlaps") {
    int spanning = 0;
    SUBCASE("spacing 2, reach 48: inset, no two instances overlap") {
        const Structure s = with_placement(2, 600000);
        CHECK(check_zones(s, -6, 5, -6, 5, flat, {}, &spanning) > 0);
        CHECK(spanning > 0);   // some instances cross a zone border
    }
    SUBCASE("spacing 1, reach 300: squares narrower than the instance, each spans up to 4 zones a side") {
        const Structure s = with_placement(1, 500000, 300);
        CHECK(check_zones(s, -5, 4, -5, 4, flat, {}, &spanning) > 0);
        CHECK(spanning > 0);
    }
    SUBCASE("spacing 3, reach 64, at the game's coordinates") {
        const Structure s = with_placement(3, 1000000, 64);
        CHECK(check_zones(s, 32795, 32805, 32795, 32805, flat, {}, &spanning) > 0);
    }
    SUBCASE("with sites") {
        const Structure s = with_placement(1, 1000000);
        const SiteFn site = [](int32_t zx, int32_t zy) { return (zx + zy) % 3 == 0; };
        CHECK(check_zones(s, -4, 4, -4, 4, flat, site, &spanning) > 0);
    }
}

TEST_CASE("structgen placement: no two instances of one structure overlap when the square is wider than twice the extent") {
    const Structure s = with_placement(1, 1000000, 127);   // 256 > 254
    for (int32_t sy = -8; sy < 8; ++sy)
        for (int32_t sx = -8; sx < 8; ++sx) {
            const Area a = [&] {
                const Anchor x = square_anchor(s, kSeed, sx, sy, {}, {});
                return instance_area(s, x.x, x.y);
            }();
            const Anchor r = square_anchor(s, kSeed, sx + 1, sy, {}, {});
            const Anchor u = square_anchor(s, kSeed, sx, sy + 1, {}, {});
            CHECK(!a.overlaps(instance_area(s, r.x, r.y)));
            CHECK(!a.overlaps(instance_area(s, u.x, u.y)));
        }
}

TEST_CASE("structgen placement: rejections") {
    SUBCASE("chance 0 and 1") {
        const Structure none = with_placement(1, 0), all = with_placement(1, 1000000);
        for (int32_t i = -10; i < 10; ++i) {
            CHECK(square_anchor(none, kSeed, i, -i, {}, {}).reject == Reject::Chance);
            CHECK(square_anchor(all, kSeed, i, -i, {}, {}).reject == Reject::None);
            // The anchor does not depend on the chance (it is drawn after it either way).
            CHECK(square_anchor(none, kSeed, i, -i, {}, {}).x == square_anchor(all, kSeed, i, -i, {}, {}).x);
        }
        CHECK(instances_in_zone(none, kSeed, 0, 0, flat, {}).empty());
    }
    SUBCASE("a chance of a half") {
        const Structure s = with_placement(1, 500000);
        int drawn = 0;
        for (int32_t sy = 0; sy < 40; ++sy)
            for (int32_t sx = 0; sx < 40; ++sx) drawn += square_anchor(s, kSeed, sx, sy, {}, {}).reject == Reject::None;
        CHECK(drawn > 700);
        CHECK(drawn < 900);
    }
    SUBCASE("a game site in the anchor's zone") {
        const Structure s = with_placement(1, 1000000);
        const Anchor a = square_anchor(s, kSeed, 4, -3, {}, {});
        const int32_t zx = int32_t(floor_div(a.x, kZoneBlocks)), zy = int32_t(floor_div(a.y, kZoneBlocks));
        const SiteFn site = [=](int32_t x, int32_t y) { return x == zx && y == zy; };
        CHECK(square_anchor(s, kSeed, 4, -3, flat, site).reject == Reject::Site);
        CHECK(square_anchor(s, kSeed, 5, -3, flat, site).reject == Reject::None);
        CHECK(instances_in_zone(s, kSeed, zx, zy, flat, site).empty());
    }
    SUBCASE("under water") {
        Structure s = with_placement(1, 1000000);
        const GroundFn sea = [](int32_t, int32_t) { return -1; };
        const GroundFn shore = [](int32_t, int32_t) { return kSeaLevel; };
        CHECK(square_anchor(s, kSeed, 0, 0, sea, {}).reject == Reject::Water);
        CHECK(square_anchor(s, kSeed, 0, 0, shore, {}).reject == Reject::None);
        s.def.placement.under_water = true;
        CHECK(square_anchor(s, kSeed, 0, 0, sea, {}).reject == Reject::None);
    }
    SUBCASE("height range, both ends included") {
        Structure s = with_placement(1, 1000000);
        s.def.placement.has_height = true;
        s.def.placement.height_min = 70, s.def.placement.height_max = 80;
        CHECK(square_anchor(s, kSeed, 0, 0, flat, {}).reject == Reject::None);
        s.def.placement.height_min = 71;
        CHECK(square_anchor(s, kSeed, 0, 0, flat, {}).reject == Reject::Height);
        s.def.placement.height_min = 60, s.def.placement.height_max = 70;
        CHECK(square_anchor(s, kSeed, 0, 0, flat, {}).reject == Reject::None);
        s.def.placement.height_max = 69;
        CHECK(square_anchor(s, kSeed, 0, 0, flat, {}).reject == Reject::Height);
    }
    SUBCASE("slope under the start piece") {
        Structure s = with_placement(1, 1000000);
        const Anchor a = square_anchor(s, kSeed, 0, 0, {}, {});
        const Vec3i size = s.pieces[s.start].size;
        const int32_t m = size.x > size.y ? size.x : size.y;
        // One block a column towards +x: the footprint's m columns vary by m - 1.
        const GroundFn ramp = [](int32_t x, int32_t) { return 70 + x; };
        s.def.placement.slope = m - 1;
        CHECK(square_anchor(s, kSeed, 0, 0, ramp, {}).reject == Reject::None);
        s.def.placement.slope = m - 2;
        CHECK(square_anchor(s, kSeed, 0, 0, ramp, {}).reject == Reject::Slope);
        // A single spike one column outside the footprint does not count; one on its last column does.
        const int32_t last = a.x - m / 2 + m - 1;
        s.def.placement.slope = 0;
        const GroundFn out = [=](int32_t x, int32_t y) { return x == last + 1 && y == a.y ? 90 : 70; };
        const GroundFn edge = [=](int32_t x, int32_t y) { return x == last && y == a.y - m / 2 ? 90 : 70; };
        CHECK(square_anchor(s, kSeed, 0, 0, out, {}).reject == Reject::None);
        CHECK(square_anchor(s, kSeed, 0, 0, edge, {}).reject == Reject::Slope);
        CHECK(square_anchor(s, kSeed, 0, 0, flat, {}).reject == Reject::None);
    }
    SUBCASE("rise of the ground round the start piece") {
        Structure s = with_placement(1, 1000000);
        const Anchor a = square_anchor(s, kSeed, 0, 0, {}, {});
        const Vec3i size = s.pieces[s.start].size;
        const int32_t m = size.x > size.y ? size.x : size.y;
        const int32_t last = a.x - m / 2 + m - 1, top = a.y - m / 2;
        // A spike 5 above the anchor's ground on the margin's last column (2 out, terrain.clear 0), on its first row.
        const GroundFn near = [=](int32_t x, int32_t y) { return x == last + 2 && y == top - 2 ? 75 : 70; };
        const GroundFn far = [=](int32_t x, int32_t y) { return x == last + 3 && y == top - 3 ? 75 : 70; };
        CHECK(rise_margin(s) == 2);
        s.def.placement.rise = 5;
        CHECK(square_anchor(s, kSeed, 0, 0, near, {}).reject == Reject::None);
        s.def.placement.rise = 4;
        CHECK(square_anchor(s, kSeed, 0, 0, near, {}).reject == Reject::Rise);
        CHECK(square_anchor(s, kSeed, 0, 0, far, {}).reject == Reject::None);
        // terrain.clear 3 widens the margin to 3 columns.
        s.def.terrain.clear = 3;
        CHECK(rise_margin(s) == 3);
        CHECK(square_anchor(s, kSeed, 0, 0, far, {}).reject == Reject::Rise);
        // Lower ground round it is no rise (the slope check is separate).
        const GroundFn pit = [=](int32_t x, int32_t y) { return x == last + 2 && y == top - 2 ? 40 : 70; };
        CHECK(square_anchor(s, kSeed, 0, 0, pit, {}).reject == Reject::None);
        CHECK(std::string(reject_name(Reject::Rise)) == "rise");
    }
}

TEST_CASE("structgen placement: a grown layout stays within the extent") {
    const Structure s = with_placement(2, 1000000);
    int checked = 0;
    for (int32_t sy = -3; sy < 3; ++sy)
        for (int32_t sx = -3; sx < 3; ++sx) {
            const Anchor a = square_anchor(s, kSeed, sx, sy, {}, {});
            const Layout l = generate(s, kSeed, a.x, a.y, flat);
            CHECK(layout_within_extent(s, l, a.x, a.y));
            ++checked;
        }
    CHECK(checked == 36);
    Layout moved = generate(s, kSeed, 0, 0, flat);
    REQUIRE(!moved.pieces.empty());
    moved.pieces[0].pos.x += 200;
    CHECK(!layout_within_extent(s, moved, 0, 0));
}
