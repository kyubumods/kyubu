// Zone captures: the file's round trip, its refusals, and the block rules
// the preview serves worldgen_block_get and worldgen_ground_height with (those of the loader's zone_block).
#include "doctest.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "structgen/zonecap.h"

using namespace kyubu::structgen;

namespace {

// A made-up zone: columns with ground at a slope, a tree trunk and leaves in one, an empty column, terrain heights with one unknown.
ZoneCapture sample() {
    ZoneCapture c;
    c.seed = -12345;
    c.zone_x = 130;
    c.zone_y = 131;
    c.side = 2;
    c.site = {0x2u, 3, 1, 2, 4, 17};
    c.columns.resize(kCaptureColumns);
    c.terrain.resize(kCaptureColumns);
    for (int32_t ly = 0; ly < kCaptureSide; ++ly)
        for (int32_t lx = 0; lx < kCaptureSide; ++lx) {
            const size_t i = size_t(ly * kCaptureSide + lx);
            CapturedColumn& col = c.columns[i];
            col.base_z = -4 + (lx + ly) / 64;
            const int32_t n = 6 + lx % 7;
            for (int32_t k = 0; k < n; ++k)
                col.blocks.push_back(CapturedBlock{uint8_t(lx), uint8_t(ly), uint8_t(k), uint8_t(k == n - 1 ? 1 : (k % 3 == 0 ? 0 : 1))});
            c.terrain[i] = float(col.base_z + n) + 0.25f * float(lx % 4);
        }
    c.columns[5].blocks.clear();                                  // an empty column
    c.columns[7].blocks.push_back({10, 80, 10, 7});              // a trunk over the ground
    c.columns[7].blocks.push_back({20, 160, 20, 8});             // leaves
    c.terrain[9] = std::numeric_limits<float>::quiet_NaN();      // unknown
    c.plants.push_back({2, {int64_t(130) * 256 * 65536 + 5 * 65536, int64_t(131) * 256 * 65536 + 9 * 65536, 3 * 65536}, 0.15f, 90.0f,
                        {0.5f, 0.75f, 1.0f}, 0x6u});
    c.plants.push_back({51, {-1, -2, -3}, 0.0625f, 270.0f, {1, 0, 0}, 0x3u});
    return c;
}

}  // namespace

TEST_CASE("zonecap: a capture survives the file") {
    const ZoneCapture c = sample();
    const std::vector<uint8_t> bytes = capture_encode(c);
    REQUIRE(!bytes.empty());
    CHECK(bytes.size() < 2u * 1024 * 1024);
    ZoneCapture back;
    std::string err;
    REQUIRE(capture_decode(bytes.data(), bytes.size(), &back, &err));
    CHECK(back == c);
    CHECK(std::isnan(back.terrain[9]));
    CHECK(capture_file_name(c.seed, c.zone_x, c.zone_y) == "-12345_130_131.kzone");
}

TEST_CASE("zonecap: malformed captures and foreign or damaged files are refused") {
    ZoneCapture c = sample();
    c.terrain.pop_back();
    CHECK(capture_encode(c).empty());

    const std::vector<uint8_t> good = capture_encode(sample());
    ZoneCapture out;
    std::string err;
    CHECK(!capture_decode(good.data(), 10, &out, &err));
    std::vector<uint8_t> b = good;
    b[0] = 'X';
    CHECK(!capture_decode(b.data(), b.size(), &out, &err));
    CHECK(err == "not a zone capture");
    b = good;
    b[4] = 2;   // version 2
    CHECK(!capture_decode(b.data(), b.size(), &out, &err));
    CHECK(err == "a newer capture version");
    b = good;
    b[b.size() / 2] ^= 0x5A;
    CHECK(!capture_decode(b.data(), b.size(), &out, &err));
    b = good;
    b.push_back(0);
    CHECK(!capture_decode(b.data(), b.size(), &out, &err));
}

TEST_CASE("zonecap: blocks and tops follow zone_block's rules") {
    const ZoneCapture c = sample();
    const int32_t x0 = c.zone_x * kCaptureSide, y0 = c.zone_y * kCaptureSide;
    CapturedBlock b;
    // under the column: solid grey 200
    REQUIRE(capture_block(c, x0 + 3, y0, c.columns[3].base_z - 1, &b));
    CHECK(b == CapturedBlock{200, 200, 200, 1});
    // a stored block
    REQUIRE(capture_block(c, x0 + 3, y0, c.columns[3].base_z + 1, &b));
    CHECK(b == c.columns[3].blocks[1]);
    // an empty stored block at z 0 or below is water; above the column, air (water at z 0 and below)
    const int32_t bz = c.columns[0].base_z;   // -4: blocks[0] (type 0) is at z -4
    REQUIRE(capture_block(c, x0, y0, bz, &b));
    CHECK(b == CapturedBlock{255, 255, 255, 2});
    REQUIRE(capture_block(c, x0 + 5, y0, 0, &b));
    CHECK(b.type == 2);
    REQUIRE(capture_block(c, x0 + 5, y0, 1, &b));
    CHECK(b.type == 0);
    // outside the zone
    CHECK(!capture_block(c, x0 - 1, y0, 0, &b));
    CHECK(!capture_block(c, x0, y0 + kCaptureSide, 0, &b));

    int32_t z = 0;
    REQUIRE(capture_top(c, x0 + 3, y0, &z));
    CHECK(z == c.columns[3].base_z + int32_t(c.columns[3].blocks.size()) - 1);
    REQUIRE(capture_top(c, x0 + 7, y0, &z));   // the leaves count (worldgen_ground_height skips nothing but air and water)
    CHECK(z == c.columns[7].base_z + int32_t(c.columns[7].blocks.size()) - 1);
    REQUIRE(capture_top(c, x0 + 5, y0, &z));   // empty column: under it
    CHECK(z == c.columns[5].base_z - 1);
}
