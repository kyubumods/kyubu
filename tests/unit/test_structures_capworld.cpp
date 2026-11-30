// kyubu-structures, the ground of real terrain: the column writes of a
// capture (capture_set, the game's setBlock rules), the made-up world, building a structure zone by zone with a structure.built
// stand-in, plant states, the meshes, the digest and the comparison. On the structgen fixtures; no game data.
#include "doctest.h"

#include <cmath>
#include <string>
#include <vector>

#include "capworld.h"
#include "structgen/terrain.h"

using namespace kstructures;
namespace sg = kyubu::structgen;

namespace {

const std::string kDir = KYUBU_SOURCE_DIR "/tests/fixtures/structgen/";

sg::ZoneCapture flat_zone(int32_t zx, int32_t zy, int32_t top) {   // solid up to `top`, grey
    sg::ZoneCapture c;
    c.zone_x = zx;
    c.zone_y = zy;
    c.columns.resize(sg::kCaptureColumns);
    c.terrain.assign(sg::kCaptureColumns, float(top) + 0.5f);
    for (auto& col : c.columns) {
        col.base_z = top - 2;
        col.blocks.assign(3, sg::CapturedBlock{90, 90, 90, 1});
    }
    return c;
}

sg::CapturedBlock at(const sg::ZoneCapture& c, int32_t x, int32_t y, int32_t z) {
    sg::CapturedBlock b;
    REQUIRE(sg::capture_block(c, x, y, z, &b));
    return b;
}

}  // namespace

TEST_CASE("structures capworld: capture_set follows the game's column writes") {
    sg::ZoneCapture c = flat_zone(0, 0, 10);   // blocks 8..10
    const sg::CapturedBlock red{200, 0, 0, 1}, air{0, 0, 0, 0};
    // air over the column is not stored
    CHECK(sg::capture_set(c, 5, 5, 20, air));
    CHECK(c.columns[5 * 256 + 5].blocks.size() == 3);
    // a block over the column grows it, with air between
    CHECK(sg::capture_set(c, 5, 5, 14, red));
    CHECK(c.columns[5 * 256 + 5].blocks.size() == 7);
    CHECK(at(c, 5, 5, 14) == red);
    CHECK((at(c, 5, 5, 12).type & 0x1F) == 0);
    // under the column: it grows down, the cells up to the old bottom are rock
    CHECK(sg::capture_set(c, 6, 5, 4, red));
    CHECK(c.columns[5 * 256 + 6].base_z == 4);
    CHECK(at(c, 6, 5, 4) == red);
    CHECK((at(c, 6, 5, 6).type & 0x1F) == 6);
    CHECK(at(c, 6, 5, 8) == (sg::CapturedBlock{90, 90, 90, 1}));
    // an empty block at z 0 or below is water
    sg::ZoneCapture low = flat_zone(0, 0, -5);
    CHECK(sg::capture_set(low, 1, 1, -5, air));
    CHECK((at(low, 1, 1, -5).type & 0x1F) == 2);
    // a cell under water takes only a block that is not air, and keeps the flag
    low.columns[1 * 256 + 2].blocks[2].type = 0x80 | 2;
    CHECK(sg::capture_set(low, 2, 1, -5, sg::CapturedBlock{1, 2, 3, 0x40}));   // interior air: refused, still water
    CHECK(low.columns[1 * 256 + 2].blocks[2].type == (0x80 | 2));
    CHECK(sg::capture_set(low, 2, 1, -5, red));
    CHECK(low.columns[1 * 256 + 2].blocks[2].type == (0x80 | 1));
    // outside the zone
    CHECK_FALSE(sg::capture_set(c, 256, 0, 5, red));
    CHECK_FALSE(sg::capture_set(c, -1, 0, 5, red));
}

TEST_CASE("structures capworld: a made-up world stands where the stand-in says, and its ground is the loader's") {
    const sg::Area area{-40, -40, 300, 40};
    const World w = made_up_world(Ground::Hills, area);
    CHECK(w.zones.size() == 6);   // zones -1..1 by -1..0
    const sg::GroundFn stand = ground_fn(Ground::Hills);
    bool unsure = false;
    const sg::GroundFn g = w.ground(&unsure);
    for (int32_t x = -40; x < 300; x += 17)
        for (int32_t y = -40; y < 40; y += 13) {
            CHECK(g(x, y) == stand(x, y));   // worldgen_terrain_z: the first block over the terrain
            int32_t top = 0;
            REQUIRE(w.top(x, y, &top));
            CHECK(top == stand(x, y) - 1);   // the grass
        }
    CHECK_FALSE(unsure);
    (void)g(5000, 5000);
    CHECK(unsure);
}

TEST_CASE("structures capworld: built zone by zone, each zone gets its blocks and one structure.built") {
    sg::Structure s;
    std::string err;
    REQUIRE_MESSAGE(sg::load_structure(kDir + "test_set.structure.toml", &s, &err), err);
    World w;
    w.made_up = true;
    for (int32_t zy = -1; zy <= 0; ++zy)
        for (int32_t zx = -1; zx <= 0; ++zx) w.zones[{zx, zy}] = flat_zone(zx, zy, 30);
    w.raw = w.zones;
    std::vector<std::pair<int32_t, int32_t>> calls;
    const BuiltFn built = [&](World& in, const KyubuStructureBuiltData& d) {
        CHECK(in.zones.count({d.zone_x, d.zone_y}) == 1);
        calls.push_back({d.zone_x, d.zone_y});
        // a handler writes into its zone, as den_shape does
        sg::capture_set(*in.zone_of(d.zone_x * 256, d.zone_y * 256), d.zone_x * 256, d.zone_y * 256, 60, sg::CapturedBlock{1, 2, 3, 1});
    };
    const std::vector<Instance> in = build_on_world(w, s, find_instances(w, s), nullptr, built);
    REQUIRE(in.size() == 1);
    REQUIRE_FALSE(in[0].layout.failed);
    CHECK(in[0].zones.size() == calls.size());
    CHECK_FALSE(calls.empty());
    uint32_t stamped = 0;
    for (const BuiltZone& z : in[0].zones) stamped += z.blocks;
    CHECK(stamped > 0);
    for (const auto& [zx, zy] : calls) {
        int32_t top = 0;
        REQUIRE(w.top(zx * 256, zy * 256, &top));
        CHECK(top == 60);
    }
    const WorldCounts n = count_world(w, w.area());
    CHECK(n.changed >= stamped / 2);   // some of the layout's blocks may equal the ground's
    // the same build gives the same world; the raw one is untouched
    const uint64_t d1 = world_digest(w);
    World again = w;
    again.reset();
    build_on_world(again, s, find_instances(again, s), nullptr, built);
    CHECK(world_digest(again) == d1);
    CHECK(compare_zones(w.zones, again.zones, nullptr, 0) == 0);
    std::vector<std::string> lines;
    CHECK(compare_zones(w.zones, w.raw, &lines, 3) == n.changed);
    CHECK(lines.size() == std::min<size_t>(3, n.changed));
}

TEST_CASE("structures capworld: plants stand, float or are buried") {
    World w;
    w.zones[{0, 0}] = flat_zone(0, 0, 10);   // the top block is z 10
    w.raw = w.zones;
    sg::CapturedPlant p;
    p.pos[0] = 4 * 65536 + 100;
    p.pos[1] = 4 * 65536 + 100;
    p.pos[2] = 11 * 65536;   // on the top block
    CHECK(plant_state(w, p) == PlantState::Ok);
    p.pos[2] = 13 * 65536;
    CHECK(plant_state(w, p) == PlantState::Floating);
    p.pos[2] = 10 * 65536;
    CHECK(plant_state(w, p) == PlantState::Buried);
    // the ground carved from under a plant: floating on the shaped world, fine on the raw one
    p.pos[2] = 11 * 65536;
    w.zones[{0, 0}].plants.push_back(p);
    w.raw[{0, 0}].plants.push_back(p);
    sg::capture_set(w.zones[{0, 0}], 4, 4, 10, sg::CapturedBlock{0, 0, 0, 0});
    CHECK(plant_state(w, p) == PlantState::Floating);
    CHECK(plant_state(w, p, true) == PlantState::Ok);
    const WorldCounts n = count_world(w, w.area());
    CHECK(n.plants == 1);
    CHECK(n.floating == 1);
    CHECK(n.made_bad == 1);
    WorldView v;
    v.area = w.area();
    const Mesh m = mesh_plants(w, v);
    CHECK(m.tris.size() == 30);   // one box of five faces
    CHECK((m.tris[0].color & 0xFFFFFF) != 0);
}

TEST_CASE("structures capworld: the mesh shows exposed faces only, and the slice opens it") {
    World w;
    w.zones[{0, 0}] = flat_zone(0, 0, 10);
    w.raw = w.zones;
    WorldView v;
    v.area = {10, 10, 12, 12};   // four columns
    const Mesh flat = mesh_world(w, v);
    CHECK(flat.tris.size() == 4 * 6);   // their tops; the sides face held, solid columns
    // a pit one block deep in one column: its floor and the four walls round it show
    sg::capture_set(w.zones[{0, 0}], 10, 10, 10, sg::CapturedBlock{0, 0, 0, 0});
    v.area = {9, 9, 12, 12};
    const Mesh pit = mesh_world(w, v);
    CHECK(pit.tris.size() == (9 + 4) * 6);   // nine tops (the pit's floor one lower) and four walls
    // the slice: nothing over it
    v.slice_z = 5;
    for (const auto& t : mesh_world(w, v).tris) CHECK(t.z <= 6.0f);
    // tinted where changed
    v.slice_z = INT32_MAX;
    v.mark_changed = true;
    v.area = {10, 11, 11, 12};   // the column north of the pit: its side facing the pit is new
    bool tinted = false;
    for (const auto& t : mesh_world(w, v).tris) tinted |= ((t.color >> 16) & 0xFF) > 120;
    CHECK_FALSE(tinted);   // its own blocks did not change
}
