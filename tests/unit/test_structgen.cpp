// Structure generation, the pure library: the random generator's fixed sequences and
// the layout types with their quarter-turn rotations. The expected numbers come from a separate reference written from the
// published SplitMix64 and FNV-1a definitions; this file is built with the loader's flags (kyubu_tests) and with SSE.
#include "doctest.h"

#include <cstdint>
#include <string>
#include <vector>

#include "structgen/layout.h"
#include "structgen/rng.h"

using namespace kyubu::structgen;

TEST_CASE("structgen rng: the SplitMix64 sequence") {
    Rng a(0);
    CHECK(a.next() == 0xE220A8397B1DCDAFull);
    CHECK(a.next() == 0x6E789E6AA1B965F4ull);
    CHECK(a.next() == 0x06C45D188009454Full);

    Rng b(1234567);
    const uint64_t want[5] = {6457827717110365317ull, 3203168211198807973ull, 9817491932198370423ull, 4593380528125082431ull,
                              16408922859458223821ull};
    for (uint64_t w : want) CHECK(b.next() == w);

    CHECK(mix64(0) == 0);
}

TEST_CASE("structgen rng: below, range, chance and pick_weighted give fixed sequences") {
    Rng r(2013);
    const int below10[12] = {1, 5, 8, 1, 8, 3, 6, 2, 1, 3, 7, 2};
    for (int w : below10) CHECK(r.below(10) == static_cast<uint64_t>(w));
    const int range[12] = {1, 1, 2, -1, -3, -2, -1, 0, 1, -1, -3, 3};
    for (int w : range) CHECK(r.range(-3, 3) == w);
    const int chance[12] = {1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};
    for (int w : chance) CHECK(r.chance(1, 3) == (w != 0));
    const uint32_t weights[4] = {1, 0, 5, 2};
    const int pick[12] = {2, 2, 2, 2, 2, 2, 2, 2, 0, 2, 2, 0};
    for (int w : pick) CHECK(r.pick_weighted(weights, 4) == w);
    CHECK(r.state() == 0xAA66D2C7DDF74BCDull);

    // a bound above 2^63 rejects about half of the draws
    Rng big(7);
    const uint64_t n = (1ull << 63) + 12345;
    CHECK(big.below(n) == 0x66984080BAB0F9C9ull);
    CHECK(big.below(n) == 0x153AEB70673DF992ull);
    CHECK(big.below(n) == 0x75BA4EB728DD32F3ull);
}

TEST_CASE("structgen rng: edge cases draw nothing or stay in range") {
    Rng r(5);
    const uint64_t s0 = r.state();
    CHECK(r.below(0) == 0);
    CHECK(r.range(4, 4) == 4);
    CHECK(r.range(9, 2) == 9);
    CHECK_FALSE(r.chance(1, 0));
    const uint32_t zero[3] = {0, 0, 0};
    CHECK(r.pick_weighted(zero, 3) == -1);
    CHECK(r.pick_weighted(nullptr, 0) == -1);
    CHECK(r.state() == s0);

    CHECK(r.below(1) == 0);
    CHECK(r.chance(3, 3));
    CHECK(r.chance(7, 3));
    CHECK_FALSE(r.chance(0, 3));
    const uint32_t one[3] = {0, 4, 0};
    for (int i = 0; i < 50; ++i) CHECK(r.pick_weighted(one, 3) == 1);

    // the whole int32 range does not overflow
    bool neg = false, pos = false;
    for (int i = 0; i < 64; ++i) {
        const int32_t v = r.range(INT32_MIN, INT32_MAX);
        (v < 0 ? neg : pos) = true;
    }
    CHECK(neg);
    CHECK(pos);
    for (int i = 0; i < 1000; ++i) {
        const int32_t v = r.range(-5, 2);
        CHECK(v >= -5);
        CHECK(v <= 2);
    }
}

TEST_CASE("structgen rng: weights set the shares") {
    Rng r(31337);
    const uint32_t weights[4] = {1, 0, 5, 2};
    int count[4] = {0, 0, 0, 0};
    for (int i = 0; i < 8000; ++i) {
        const int k = r.pick_weighted(weights, 4);
        REQUIRE(k >= 0);
        REQUIRE(k < 4);
        ++count[k];
    }
    CHECK(count[1] == 0);
    CHECK(count[0] > 850);    // 1000 expected
    CHECK(count[0] < 1150);
    CHECK(count[2] > 4800);   // 5000 expected
    CHECK(count[2] < 5200);
    CHECK(count[3] > 1800);   // 2000 expected
    CHECK(count[3] < 2200);
}

TEST_CASE("structgen rng: names, instance seeds and forks") {
    CHECK(hash_name("") == 0xCBF29CE484222325ull);
    CHECK(hash_name("stone_cellar") == 0xA676C0E1F4334E9Cull);

    CHECK(instance_seed(0, "", 0, 0, 0) == 0xD5784DC90FF56603ull);
    CHECK(instance_seed(26879, "stone_cellar", 1024, -768, 0) == 0xEBB74AFCED873CC1ull);
    CHECK(instance_seed(26879, "stone_cellar", 1024, -768, 1) == 0x4FA40BA33A395BCDull);
    CHECK(instance_seed(26879, "stone_cellar", -768, 1024, 0) == 0x5A210EF0841944A6ull);   // x and y are not interchangeable

    Rng r(99);
    Rng f = r.fork(1), g = r.fork(2);
    CHECK(f.next() == 0x3633B364FF1E51C8ull);
    CHECK(g.next() == 0x5F5AAD790F034A7Dull);
    CHECK(r.next() == 0x42F3A9364C476BE3ull);   // the parent did not advance: this is Rng(99)'s first value
    CHECK(Rng(99).next() == 0x42F3A9364C476BE3ull);
}

TEST_CASE("structgen layout: boxes") {
    const Box a{{0, 0, 0}, {4, 3, 2}};
    CHECK_FALSE(a.empty());
    CHECK(a.size() == Vec3i{4, 3, 2});
    CHECK(a.contains({0, 0, 0}));
    CHECK(a.contains({3, 2, 1}));
    CHECK_FALSE(a.contains({4, 2, 1}));
    CHECK_FALSE(a.contains({-1, 0, 0}));
    CHECK(Box{}.empty());
    CHECK((Box{{2, 0, 0}, {2, 5, 5}}).empty());

    CHECK(overlaps(a, Box{{3, 2, 1}, {9, 9, 9}}));
    CHECK_FALSE(overlaps(a, Box{{4, 0, 0}, {8, 3, 2}}));   // touching faces share no cell
    CHECK_FALSE(overlaps(a, Box{{0, 0, 2}, {4, 3, 5}}));
    CHECK_FALSE(overlaps(a, Box{}));
    CHECK(intersection(a, Box{{3, 2, 1}, {9, 9, 9}}) == Box{{3, 2, 1}, {4, 3, 2}});
    CHECK(intersection(a, Box{{4, 0, 0}, {8, 3, 2}}) == Box{});
    CHECK(unite(a, Box{{-2, 1, 1}, {1, 7, 2}}) == Box{{-2, 0, 0}, {4, 7, 2}});
    CHECK(unite(a, Box{}) == a);
    CHECK(unite(Box{}, a) == a);
    CHECK(unite(Box{{5, 5, 5}, {5, 5, 5}}, Box{}) == Box{});
    CHECK(translate(a, {10, -1, 2}) == Box{{10, -1, 2}, {14, 2, 4}});
}

TEST_CASE("structgen layout: directions") {
    const Dir all[6] = {Dir::XPos, Dir::YPos, Dir::XNeg, Dir::YNeg, Dir::ZPos, Dir::ZNeg};
    for (Dir d : all) {
        CHECK(opposite(opposite(d)) == d);
        CHECK(dir_vec(opposite(d)) == Vec3i{} - dir_vec(d));
        Dir back = Dir::ZNeg;
        CHECK(dir_from_name(dir_name(d), &back));
        CHECK(back == d);
        for (int rot = -4; rot <= 8; ++rot) {
            CHECK(dir_vec(rotate_dir(d, rot)) == rotate_vec(dir_vec(d), rot));   // a facing turns as its vector does
            CHECK(rotate_dir(d, rot) == rotate_dir(d, rot & 3));
        }
        CHECK(rotate_dir(rotate_dir(d, 1), 3) == d);
    }
    CHECK(rotate_dir(Dir::XPos, 1) == Dir::YPos);
    CHECK(rotate_dir(Dir::YPos, 1) == Dir::XNeg);
    CHECK(rotate_dir(Dir::YNeg, 1) == Dir::XPos);
    CHECK(rotate_dir(Dir::XPos, 2) == Dir::XNeg);
    CHECK(rotate_dir(Dir::ZPos, 3) == Dir::ZPos);
    CHECK(rotate_dir(Dir::ZNeg, 1) == Dir::ZNeg);
    CHECK(std::string(dir_name(Dir::XNeg)) == "-x");
    Dir d = Dir::XPos;
    CHECK_FALSE(dir_from_name("x", &d));
    CHECK_FALSE(dir_from_name("", &d));
    CHECK(dir_from_name("+z", &d));
    CHECK(d == Dir::ZPos);

    CHECK(rotate_vec({3, 1, 7}, 0) == Vec3i{3, 1, 7});
    CHECK(rotate_vec({3, 1, 7}, 1) == Vec3i{-1, 3, 7});
    CHECK(rotate_vec({3, 1, 7}, 2) == Vec3i{-3, -1, 7});
    CHECK(rotate_vec({3, 1, 7}, 3) == Vec3i{1, -3, 7});
    CHECK(rotate_vec({3, 1, 7}, -1) == Vec3i{1, -3, 7});
}

TEST_CASE("structgen layout: a model's cells under quarter turns") {
    const Vec3i size{4, 2, 3};
    CHECK(rotate_size(size, 0) == Vec3i{4, 2, 3});
    CHECK(rotate_size(size, 1) == Vec3i{2, 4, 3});
    CHECK(rotate_size(size, 2) == Vec3i{4, 2, 3});
    CHECK(rotate_size(size, 3) == Vec3i{2, 4, 3});

    // the corner cell at the far end of x, by hand
    CHECK(rotate_cell({3, 0, 1}, size, 0) == Vec3i{3, 0, 1});
    CHECK(rotate_cell({3, 0, 1}, size, 1) == Vec3i{1, 3, 1});
    CHECK(rotate_cell({3, 0, 1}, size, 2) == Vec3i{0, 1, 1});
    CHECK(rotate_cell({3, 0, 1}, size, 3) == Vec3i{0, 0, 1});

    for (int rot = 0; rot < 4; ++rot) {
        const Vec3i rs = rotate_size(size, rot);
        const Box whole{{0, 0, 0}, rs};
        std::vector<int> seen(static_cast<size_t>(rs.x * rs.y * rs.z), 0);
        for (int z = 0; z < size.z; ++z)
            for (int y = 0; y < size.y; ++y)
                for (int x = 0; x < size.x; ++x) {
                    const Vec3i c{x, y, z};
                    const Vec3i t = rotate_cell(c, size, rot);
                    REQUIRE(whole.contains(t));
                    ++seen[static_cast<size_t>((t.z * rs.y + t.y) * rs.x + t.x)];
                    CHECK(unrotate_cell(t, size, rot) == c);
                    // one more quarter turn of the turned model is the next rotation of the first
                    CHECK(rotate_cell(t, rs, 1) == rotate_cell(c, size, rot + 1));
                    // neighbours stay neighbours, in the turned direction
                    if (x + 1 < size.x) CHECK(rotate_cell({x + 1, y, z}, size, rot) - t == rotate_vec({1, 0, 0}, rot));
                    if (y + 1 < size.y) CHECK(rotate_cell({x, y + 1, z}, size, rot) - t == rotate_vec({0, 1, 0}, rot));
                }
        for (int n : seen) CHECK(n == 1);   // every cell of the turned model is hit once

        // a box turns to the box of its turned cells
        const Box part{{1, 0, 1}, {4, 1, 3}};
        const Box tb = rotate_box(part, size, rot);
        CHECK(tb.size() == rotate_size(part.size(), rot));
        int inside = 0;
        for (int z = 0; z < size.z; ++z)
            for (int y = 0; y < size.y; ++y)
                for (int x = 0; x < size.x; ++x) {
                    const bool in = part.contains({x, y, z});
                    CHECK(tb.contains(rotate_cell({x, y, z}, size, rot)) == in);
                    inside += in ? 1 : 0;
                }
        CHECK(inside == 6);
        CHECK(rotate_box(Box{{0, 0, 0}, size}, size, rot) == whole);
    }
    CHECK(rotate_box(Box{{1, 0, 1}, {4, 1, 3}}, size, 1) == Box{{1, 1, 1}, {2, 4, 3}});
}

TEST_CASE("structgen layout: placed pieces") {
    const PlacedPiece p{2, {100, -40, 8}, 1, {4, 2, 3}};
    CHECK(placed_box(p) == Box{{100, -40, 8}, {102, -36, 11}});
    CHECK(placed_to_world(p, {3, 0, 1}) == Vec3i{101, -37, 9});
    CHECK(world_to_placed(p, {101, -37, 9}) == Vec3i{3, 0, 1});
    CHECK(placed_box_to_world(p, Box{{1, 0, 1}, {4, 1, 3}}) == Box{{101, -39, 9}, {102, -36, 11}});
    CHECK(placed_dir_to_world(p, Dir::XPos) == Dir::YPos);
    CHECK(placed_dir_to_world(p, Dir::ZPos) == Dir::ZPos);

    for (uint8_t rot = 0; rot < 4; ++rot) {
        const PlacedPiece q{0, {-7, 300, -2}, rot, {5, 3, 2}};
        const Box box = placed_box(q);
        const Box model{{0, 0, 0}, q.size};
        int hits = 0;
        for (int z = box.min.z - 1; z <= box.max.z; ++z)
            for (int y = box.min.y - 1; y <= box.max.y; ++y)
                for (int x = box.min.x - 1; x <= box.max.x; ++x) {
                    const Vec3i c = world_to_placed(q, {x, y, z});
                    CHECK(model.contains(c) == box.contains({x, y, z}));   // a block is in the piece exactly when its cell is in the model
                    if (model.contains(c)) {
                        CHECK(placed_to_world(q, c) == Vec3i{x, y, z});
                        ++hits;
                    }
                }
        CHECK(hits == 30);
    }

    // two connectors meet face to face: a door on the +x wall of one piece, and a piece turned so that its -y door faces it
    const PlacedPiece room{0, {0, 0, 0}, 0, {8, 8, 5}};
    const Box door_a{{7, 3, 1}, {8, 5, 4}};   // 2 wide, 3 high, in the wall x = 7
    const Box wa = placed_box_to_world(room, door_a);
    const Dir fa = placed_dir_to_world(room, Dir::XPos);
    const Vec3i csize{2, 6, 5};
    const Box door_b{{0, 0, 1}, {2, 1, 4}};   // the whole -y end of a corridor
    const int rot = 3;                        // takes -y to -x
    CHECK(rotate_dir(Dir::YNeg, rot) == opposite(fa));
    const Box tb = rotate_box(door_b, csize, rot);
    const Vec3i pos = translate(wa, dir_vec(fa)).min - tb.min;
    const PlacedPiece corridor{1, pos, static_cast<uint8_t>(rot), csize};
    CHECK(placed_box_to_world(corridor, door_b) == translate(wa, dir_vec(fa)));
    CHECK_FALSE(overlaps(placed_box(room), placed_box(corridor)));
    CHECK(placed_box(corridor) == Box{{8, 3, 0}, {14, 5, 5}});
}

namespace {

// A layout drawn from a seed through every type, for the digest that the two builds must share.
Layout scrambled_layout(uint64_t seed) {
    Rng r(seed);
    Layout l;
    for (int i = 0; i < 8; ++i) {
        PlacedPiece p;
        p.piece = static_cast<uint32_t>(r.below(5));
        p.pos.x = r.range(-1000, 1000);
        p.pos.y = r.range(-1000, 1000);
        p.pos.z = r.range(0, 200);
        p.rot = static_cast<uint8_t>(r.below(4));
        p.size.x = r.range(1, 16);
        p.size.y = r.range(1, 16);
        p.size.z = r.range(1, 12);
        l.pieces.push_back(p);
    }
    const char* const kinds[3] = {"chest", "torch", "spawn"};
    for (int i = 0; i < 3; ++i) {
        const PlacedPiece& p = l.pieces[static_cast<size_t>(i)];
        Prop prop;
        prop.kind = kinds[i];
        prop.pos = placed_to_world(p, {p.size.x - 1, 0, p.size.z - 1});
        prop.facing = placed_dir_to_world(p, Dir::XPos);
        prop.piece = i;
        prop.params.emplace_back("n", std::to_string(i));
        l.props.push_back(prop);
    }
    for (int i = 0; i < 2; ++i) {
        const Box b = placed_box(l.pieces[static_cast<size_t>(4 + i)]);
        Fill f;
        f.box = Box{{b.min.x, b.min.y, b.min.z - 3}, {b.max.x, b.max.y, b.min.z}};   // a foundation under the piece
        f.block.r = static_cast<uint8_t>(r.below(256));
        f.block.g = static_cast<uint8_t>(r.below(256));
        f.block.b = static_cast<uint8_t>(r.below(256));
        f.block.type = i == 0 ? 1 : 0;
        l.fills.push_back(f);
    }
    l.bounds = layout_bounds(l);
    return l;
}

}  // namespace

TEST_CASE("structgen layout: bounds, equality and the digest") {
    CHECK(layout_bounds(Layout{}) == Box{});
    CHECK(layout_hash(Layout{}) == layout_hash(Layout{}));

    const Layout l = scrambled_layout(42);
    CHECK(l.pieces[0] == PlacedPiece{3, {888, -832, 66}, 2, {7, 14, 9}});
    CHECK(l.props[0].pos == Vec3i{888, -819, 74});
    CHECK(l.bounds == Box{{-482, -832, 28}, {1001, 902, 195}});
    CHECK(layout_hash(l) == 0xFF1B56E304C311B2ull);

    CHECK(scrambled_layout(42) == l);
    CHECK_FALSE(scrambled_layout(43) == l);
    CHECK(layout_hash(scrambled_layout(43)) != layout_hash(l));

    // every field counts
    Layout m = l;
    m.pieces[7].rot = static_cast<uint8_t>((m.pieces[7].rot + 1) & 3);
    CHECK(layout_hash(m) != layout_hash(l));
    m = l;
    m.props[2].params[0].second = "x";
    CHECK_FALSE(m == l);
    CHECK(layout_hash(m) != layout_hash(l));
    m = l;
    m.props[1].facing = opposite(m.props[1].facing);
    CHECK(layout_hash(m) != layout_hash(l));
    m = l;
    m.fills[1].block.type = 1;
    CHECK(layout_hash(m) != layout_hash(l));
    m = l;
    m.failed = true;
    CHECK_FALSE(m == l);
    CHECK(layout_hash(m) != layout_hash(l));
    m = l;
    m.props[0].size = {2, 1, 3};
    CHECK_FALSE(m == l);
    CHECK(layout_hash(m) != layout_hash(l));
    // moving a string's bytes between two fields changes the digest
    Layout a, b;
    a.props.push_back(Prop{"ab", {}, {1, 1, 1}, Dir::XPos, -1, {{"c", ""}}});
    b.props.push_back(Prop{"a", {}, {1, 1, 1}, Dir::XPos, -1, {{"bc", ""}}});
    CHECK(layout_hash(a) != layout_hash(b));
}
